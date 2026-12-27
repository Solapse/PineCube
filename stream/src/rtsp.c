// SPDX-License-Identifier: GPL-2.0
/*
 * A small RTSP server for one H.264 stream (RFC 2326, RFC 6184) with G.711 sound
 * (RFC 3551).
 *
 * All clients get the same RTP streams. A client that can't keep up loses whole
 * pictures until the next key frame, and never holds up the camera.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "rtsp.h"

#define MTU 1400		/* RTP packet, without the IP and UDP headers */
#define TIMEOUT 60		/* seconds without a sign of life */
#define REQUEST_MAX 4096
#define PARAM_MAX 128
#define AUDIO_MAX 1000		/* bytes of sound in a packet */
#define BACKLOG (256 << 10)	/* a client this far behind gets no more sound */
#define REPORT 5		/* seconds between sender reports */

enum { VIDEO, AUDIO, TRACKS };

enum transport { NONE, TCP, UDP };

/* How a client gets one of the tracks */
struct delivery {
	enum transport transport;
	uint8_t channel;		/* RTP channel for TCP, RTCP is the next */
	uint16_t rtp_port, rtcp_port;	/* for UDP */
	double reported;
};

struct client {
	int fd;
	struct sockaddr_in addr;
	struct delivery track[TRACKS];
	int playing, wait_key;
	int started;			/* has a picture; sound starts after it */
	uint32_t session;
	double alive;
	char in[REQUEST_MAX + 1];
	size_t in_len;
	uint8_t *pending;		/* what the socket didn't take yet */
	size_t pending_len, pending_pos;
};

static struct client clients[RTSP_MAX_CLIENTS];
static int listen_fd = -1;
static unsigned int stream_fps;
static char *auth64;
static int want_key;

static uint8_t sps[PARAM_MAX], pps[PARAM_MAX];
static size_t sps_len, pps_len;

/* One RTP stream for each track */
static struct stream {
	int rtp_fd, rtcp_fd;
	uint8_t type;
	unsigned int clock;
	uint16_t seq;
	uint32_t ssrc, base, packets, bytes;
} streams[TRACKS] = {
	[VIDEO] = { .rtp_fd = -1, .rtcp_fd = -1, .type = 96, .clock = 90000 },
	[AUDIO] = { .rtp_fd = -1, .rtcp_fd = -1, .type = 8, .clock = RTSP_AUDIO_RATE },
};
static int has_audio;
static int64_t audio_pos = -1;	/* samples since the clock's zero */

static uint8_t *packets;	/* '$', channel, length, RTP packet; repeated */
static size_t packets_len, packets_size;

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = v >> 8;
	p[1] = v;
}

static void put32(uint8_t *p, uint32_t v)
{
	put16(p, v >> 16);
	put16(p + 2, v);
}

static void base64(char *out, const uint8_t *in, size_t len)
{
	static const char digits[] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i;

	for (i = 0; i < len; i += 3) {
		uint32_t v = in[i] << 16 | (i + 1 < len ? in[i + 1] << 8 : 0) |
			     (i + 2 < len ? in[i + 2] : 0);

		*out++ = digits[v >> 18];
		*out++ = digits[v >> 12 & 63];
		*out++ = i + 1 < len ? digits[v >> 6 & 63] : '=';
		*out++ = i + 2 < len ? digits[v & 63] : '=';
	}
	*out = 0;
}

static int listener(int type, unsigned int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	int fd, on = 1;

	fd = socket(AF_INET, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) ||
	    (type == SOCK_STREAM && listen(fd, 4))) {
		close(fd);
		return -1;
	}
	return fd;
}

int rtsp_open(unsigned int port, const char *auth, unsigned int fps)
{
	uint32_t r[3];
	int i, size = 1 << 20;
	unsigned int rtp_port = (port + 2) & ~1u;

	for (i = 0; i < RTSP_MAX_CLIENTS; i++)
		clients[i].fd = -1;
	/* RTP wants an even port, with RTCP on the one after it. */
	for (i = 0; i < TRACKS; i++) {
		if (getrandom(r, sizeof(r), 0) != sizeof(r))
			return -1;
		streams[i].ssrc = r[0];
		streams[i].base = r[1];
		streams[i].seq = r[2];
		streams[i].rtp_fd = listener(SOCK_DGRAM, rtp_port + 2 * i);
		streams[i].rtcp_fd = listener(SOCK_DGRAM, rtp_port + 2 * i + 1);
		if (streams[i].rtp_fd < 0 || streams[i].rtcp_fd < 0)
			return -1;
	}
	stream_fps = fps;
	if (auth) {
		auth64 = malloc(strlen(auth) * 4 / 3 + 8);
		if (!auth64)
			return -1;
		base64(auth64, (const uint8_t *)auth, strlen(auth));
	}
	listen_fd = listener(SOCK_STREAM, port);
	if (listen_fd < 0)
		return -1;
	i = streams[VIDEO].rtp_fd;
	if (setsockopt(i, SOL_SOCKET, SO_SNDBUFFORCE, &size, sizeof(size)))
		setsockopt(i, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
	return 0;
}

void rtsp_has_audio(int on)
{
	has_audio = on;
}

static void drop(struct client *c, const char *why)
{
	char name[INET_ADDRSTRLEN] = "?";

	inet_ntop(AF_INET, &c->addr.sin_addr, name, sizeof(name));
	printf("viewer %s left: %s\n", name, why);
	close(c->fd);
	free(c->pending);
	memset(c, 0, sizeof(*c));
	c->fd = -1;
}

/* Sends what fits, and keeps the rest for later. */
static int client_write(struct client *c, const void *data, size_t len)
{
	ssize_t n = 0;
	uint8_t *p;

	if (!c->pending_len) {
		n = send(c->fd, data, len, MSG_NOSIGNAL | MSG_DONTWAIT);
		if (n < 0) {
			if (errno != EAGAIN && errno != EINTR)
				return -1;
			n = 0;
		}
	}
	if ((size_t)n == len)
		return 0;
	if (c->pending_len + len - n > 4 << 20)
		return -1;
	p = realloc(c->pending, c->pending_len + len - n);
	if (!p)
		return -1;
	memcpy(p + c->pending_len, (const uint8_t *)data + n, len - n);
	c->pending = p;
	c->pending_len += len - n;
	return 0;
}

static int client_flush(struct client *c)
{
	ssize_t n;

	if (!c->pending_len)
		return 0;
	n = send(c->fd, c->pending + c->pending_pos, c->pending_len - c->pending_pos,
		 MSG_NOSIGNAL | MSG_DONTWAIT);
	if (n < 0)
		return errno == EAGAIN || errno == EINTR ? 0 : -1;
	if (n)
		c->alive = now();
	c->pending_pos += n;
	if (c->pending_pos == c->pending_len) {
		free(c->pending);
		c->pending = NULL;
		c->pending_len = c->pending_pos = 0;
	}
	return 0;
}

static const char *header(const char *req, const char *name)
{
	size_t len = strlen(name);
	const char *p = req;

	while ((p = strstr(p, "\r\n"))) {
		p += 2;
		if (!strncasecmp(p, name, len) && p[len] == ':') {
			p += len + 1;
			return p + strspn(p, " \t");
		}
	}
	return NULL;
}

static int authorised(const char *req)
{
	const char *h = header(req, "Authorization");
	unsigned int diff = 0;
	size_t i, len;

	if (!auth64)
		return 1;
	if (!h || strncasecmp(h, "Basic ", 6))
		return 0;
	h += 6;
	h += strspn(h, " ");
	len = strcspn(h, " \t\r\n");
	if (len != strlen(auth64))
		return 0;
	for (i = 0; i < len; i++)
		diff |= h[i] ^ auth64[i];
	return !diff;
}

static int reply(struct client *c, const char *req, const char *status,
		 const char *headers, const char *body)
{
	const char *h = header(req, "CSeq");
	char out[2048];
	int n;

	n = snprintf(out, sizeof(out), "RTSP/1.0 %s\r\nCSeq: %lu\r\nServer: cam264\r\n%s",
		     status, h ? strtoul(h, NULL, 10) : 0, headers);
	if (body)
		n += snprintf(out + n, sizeof(out) - n, "Content-Length: %zu\r\n\r\n%s",
			      strlen(body), body);
	else
		n += snprintf(out + n, sizeof(out) - n, "\r\n");
	return client_write(c, out, n);
}

static int describe(struct client *c, const char *req, const char *url)
{
	char s[PARAM_MAX * 2], p[PARAM_MAX * 2], params[PARAM_MAX * 4 + 64] = "";
	char sdp[1200], headers[700];

	if (sps_len > 3 && pps_len) {
		base64(s, sps, sps_len);
		base64(p, pps, pps_len);
		snprintf(params, sizeof(params),
			 ";profile-level-id=%02X%02X%02X;sprop-parameter-sets=%s,%s",
			 sps[1], sps[2], sps[3], s, p);
	}
	snprintf(sdp, sizeof(sdp),
		 "v=0\r\no=- %u 1 IN IP4 0.0.0.0\r\ns=PineCube\r\nc=IN IP4 0.0.0.0\r\n"
		 "t=0 0\r\na=control:*\r\na=range:npt=now-\r\nm=video 0 RTP/AVP 96\r\n"
		 "a=rtpmap:96 H264/90000\r\na=fmtp:96 packetization-mode=1%s\r\n"
		 "a=framerate:%u\r\na=control:trackID=0\r\n%s", streams[VIDEO].ssrc, params,
		 stream_fps, has_audio ?
		 "m=audio 0 RTP/AVP 8\r\na=rtpmap:8 PCMA/8000\r\na=control:trackID=1\r\n" : "");
	snprintf(headers, sizeof(headers), "Content-Base: %.500s%s\r\nContent-Type: application/sdp\r\n",
		 url, url[0] && url[strlen(url) - 1] == '/' ? "" : "/");
	return reply(c, req, "200 OK", headers, sdp);
}

static int setup(struct client *c, const char *req, const char *url)
{
	const char *t = header(req, "Transport"), *p;
	int track = strstr(url, "trackID=1") ? AUDIO : VIDEO;
	struct delivery *d = &c->track[track];
	uint32_t ssrc = streams[track].ssrc;
	char line[256], headers[400];
	unsigned int a, b;

	if (c->playing)
		return reply(c, req, "455 Method Not Valid in This State", "", NULL);
	if (track == AUDIO && !has_audio)
		return reply(c, req, "404 Not Found", "", NULL);
	line[0] = 0;
	if (t)
		snprintf(line, sizeof(line), "%.*s", (int)strcspn(t, "\r\n"), t);
	if (strcasestr(line, "RTP/AVP/TCP")) {
		p = strcasestr(line, "interleaved=");
		if (!p || sscanf(p + 12, "%u", &a) != 1 || a > 254)
			a = track * 2;
		d->transport = TCP;
		d->channel = a;
		snprintf(line, sizeof(line), "RTP/AVP/TCP;unicast;interleaved=%u-%u;ssrc=%08X",
			 a, a + 1, ssrc);
	} else if (strcasestr(line, "RTP/AVP") && !strcasestr(line, "multicast") &&
		   (p = strcasestr(line, "client_port="))) {
		int n = sscanf(p + 12, "%u-%u", &a, &b);
		struct sockaddr_in own;
		socklen_t len = sizeof(own);

		if (n < 2)
			b = a + 1;
		if (n < 1 || !a || a > 65535 || b > 65535)
			return reply(c, req, "400 Bad Request", "", NULL);
		d->transport = UDP;
		d->rtp_port = a;
		d->rtcp_port = b;
		getsockname(streams[track].rtp_fd, (struct sockaddr *)&own, &len);
		snprintf(line, sizeof(line),
			 "RTP/AVP;unicast;client_port=%u-%u;server_port=%u-%u;ssrc=%08X",
			 a, b, ntohs(own.sin_port), ntohs(own.sin_port) + 1, ssrc);
	} else {
		return reply(c, req, "461 Unsupported Transport", "", NULL);
	}
	if (!c->session && getrandom(&c->session, sizeof(c->session), 0) < 0)
		return -1;
	snprintf(headers, sizeof(headers), "Transport: %s\r\nSession: %08X;timeout=%d\r\n",
		 line, c->session, TIMEOUT);
	return reply(c, req, "200 OK", headers, NULL);
}

/* One complete request, without its body. Returns -1 to hang up. */
static int request(struct client *c, const char *req)
{
	char method[24], url[600], headers[100] = "";

	if (sscanf(req, "%23s %599s RTSP/1.", method, url) != 2)
		return -1;
	if (c->session)
		snprintf(headers, sizeof(headers), "Session: %08X\r\n", c->session);

	if (!strcmp(method, "OPTIONS"))
		return reply(c, req, "200 OK",
			     "Public: OPTIONS, DESCRIBE, SETUP, PLAY, GET_PARAMETER, TEARDOWN\r\n",
			     NULL);
	if (!authorised(req))
		return reply(c, req, "401 Unauthorized",
			     "WWW-Authenticate: Basic realm=\"PineCube\"\r\n", NULL);
	if (!strcmp(method, "DESCRIBE"))
		return describe(c, req, url);
	if (!strcmp(method, "SETUP"))
		return setup(c, req, url);
	if (!strcmp(method, "PLAY")) {
		if (c->track[VIDEO].transport == NONE && c->track[AUDIO].transport == NONE)
			return reply(c, req, "455 Method Not Valid in This State", "", NULL);
		if (!c->playing) {
			c->playing = c->wait_key = want_key = 1;
			c->started = c->track[VIDEO].transport == NONE;
			printf("viewer started, over %s, %s\n",
			       c->track[VIDEO].transport == UDP || c->track[AUDIO].transport == UDP ?
			       "UDP" : "TCP",
			       c->track[AUDIO].transport == NONE ? "without sound" : "with sound");
		}
		return reply(c, req, "200 OK", headers, NULL);
	}
	if (!strcmp(method, "GET_PARAMETER") || !strcmp(method, "SET_PARAMETER"))
		return reply(c, req, "200 OK", headers, NULL);
	if (!strcmp(method, "TEARDOWN")) {
		reply(c, req, "200 OK", headers, NULL);
		return -1;
	}
	return reply(c, req, "501 Not Implemented", "", NULL);
}

static void consume(struct client *c, size_t n)
{
	memmove(c->in, c->in + n, c->in_len - n);
	c->in_len -= n;
	c->in[c->in_len] = 0;
}

/* Returns why to hang up, or NULL. */
static const char *client_read(struct client *c)
{
	ssize_t n = recv(c->fd, c->in + c->in_len, REQUEST_MAX - c->in_len, MSG_DONTWAIT);

	if (!n)
		return "closed the connection";
	if (n < 0)
		return errno == EAGAIN || errno == EINTR ? NULL : strerror(errno);
	c->alive = now();
	c->in_len += n;
	c->in[c->in_len] = 0;

	while (c->in_len) {
		const char *h;
		char *end;
		size_t body = 0, len;

		/* RTCP from the client, over the same connection */
		if (c->in[0] == '$') {
			if (c->in_len < 4)
				break;
			len = 4 + ((uint8_t)c->in[2] << 8 | (uint8_t)c->in[3]);
			if (len > REQUEST_MAX)
				return "sent too much";
			if (c->in_len < len)
				break;
			consume(c, len);
			continue;
		}
		if (c->in[0] == '\r' || c->in[0] == '\n') {
			consume(c, 1);
			continue;
		}
		end = strstr(c->in, "\r\n\r\n");
		if (!end) {
			if (c->in_len == REQUEST_MAX || strlen(c->in) != c->in_len)
				return "sent a bad request";
			break;
		}
		end[2] = 0;
		h = header(c->in, "Content-Length");
		if (h)
			body = strtoul(h, NULL, 10);
		len = end + 4 - c->in;
		if (body > REQUEST_MAX - len)
			return "sent too much";
		if (c->in_len < len + body) {
			end[2] = '\r';
			break;
		}
		if (request(c, c->in))
			return "finished";
		consume(c, len + body);
	}
	return NULL;
}

static void accept_client(void)
{
	struct sockaddr_in a;
	socklen_t len = sizeof(a);
	int fd, i, on = 1;

	fd = accept4(listen_fd, (struct sockaddr *)&a, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (fd < 0)
		return;
	for (i = 0; i < RTSP_MAX_CLIENTS; i++)
		if (clients[i].fd < 0)
			break;
	if (i == RTSP_MAX_CLIENTS) {
		close(fd);
		return;
	}
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
	clients[i].fd = fd;
	clients[i].addr = a;
	clients[i].alive = now();
}

unsigned int rtsp_poll(struct pollfd *p)
{
	unsigned int i, n = 0;

	p[n++] = (struct pollfd){ .fd = listen_fd, .events = POLLIN };
	for (i = 0; i < TRACKS; i++)
		p[n++] = (struct pollfd){ .fd = streams[i].rtcp_fd, .events = POLLIN };
	for (i = 0; i < RTSP_MAX_CLIENTS; i++)
		if (clients[i].fd >= 0)
			p[n++] = (struct pollfd){ .fd = clients[i].fd,
				.events = POLLIN | (clients[i].pending_len ? POLLOUT : 0) };
	return n;
}

void rtsp_service(void)
{
	struct sockaddr_in from;
	socklen_t len = sizeof(from);
	double t = now();
	char buf[1500];
	int i, k;

	for (k = 0; k < TRACKS; k++) {
		/* An RTCP report from a UDP viewer shows that it is still there. */
		while (recvfrom(streams[k].rtcp_fd, buf, sizeof(buf), 0,
				(struct sockaddr *)&from, &len) >= 0) {
			for (i = 0; i < RTSP_MAX_CLIENTS; i++)
				if (clients[i].fd >= 0 && clients[i].track[k].transport == UDP &&
				    clients[i].track[k].rtcp_port == ntohs(from.sin_port) &&
				    !memcmp(&clients[i].addr.sin_addr, &from.sin_addr,
					    sizeof(from.sin_addr)))
					clients[i].alive = t;
			len = sizeof(from);
		}
		/* Holes that a router punched for RTP; nothing to read there. */
		while (recv(streams[k].rtp_fd, buf, sizeof(buf), 0) >= 0)
			;
	}

	for (i = 0; i < RTSP_MAX_CLIENTS; i++) {
		struct client *c = &clients[i];
		const char *why;

		if (c->fd < 0)
			continue;
		why = client_read(c);
		if (!why && client_flush(c))
			why = "connection lost";
		if (!why && t - c->alive > TIMEOUT)
			why = "no sign of life";
		if (why)
			drop(c, why);
	}
	accept_client();
}

int rtsp_wants_key(void)
{
	int w = want_key;

	want_key = 0;
	return w;
}

static uint8_t *add_packet(size_t len)
{
	uint8_t *p;

	if (packets_len + len + 4 > packets_size) {
		size_t size = (packets_len + len + 4) * 2;

		p = realloc(packets, size);
		if (!p)
			return NULL;
		packets = p;
		packets_size = size;
	}
	p = packets + packets_len;
	p[0] = '$';
	p[1] = 0;
	put16(p + 2, len);
	packets_len += len + 4;
	return p + 4;
}

/* Fills in the 12 bytes before the payload. */
static void rtp_header(uint8_t *p, struct stream *s, size_t payload, int marker, uint32_t ts)
{
	p[0] = 0x80;
	p[1] = s->type | (marker ? 0x80 : 0);
	put16(p + 2, s->seq++);
	put32(p + 4, ts);
	put32(p + 8, s->ssrc);
	s->packets++;
	s->bytes += payload;
}

static uint8_t *add_rtp(size_t payload, int marker, uint32_t ts)
{
	uint8_t *p = add_packet(12 + payload);

	if (!p)
		return NULL;
	rtp_header(p, &streams[VIDEO], payload, marker, ts);
	return p + 12;
}

static int add_nal(const uint8_t *nal, size_t len, int last, uint32_t ts)
{
	size_t pos = 1, n;
	uint8_t *p;

	if (len <= MTU - 12) {
		p = add_rtp(len, last, ts);
		if (!p)
			return -1;
		memcpy(p, nal, len);
		return 0;
	}
	while (pos < len) {
		n = len - pos < MTU - 14 ? len - pos : MTU - 14;
		p = add_rtp(n + 2, last && pos + n == len, ts);
		if (!p)
			return -1;
		p[0] = (nal[0] & 0xe0) | 28;	/* FU-A */
		p[1] = (nal[0] & 0x1f) | (pos == 1 ? 0x80 : 0) | (pos + n == len ? 0x40 : 0);
		memcpy(p + 2, nal + pos, n);
		pos += n;
	}
	return 0;
}

/* The next start code at or after pos, or len. */
static size_t start_code(const uint8_t *d, size_t len, size_t pos)
{
	const uint8_t *p = pos < len ? memmem(d + pos, len - pos, "\0\0\1", 3) : NULL;

	return p ? (size_t)(p - d) : len;
}

static void keep(uint8_t *to, size_t *to_len, const uint8_t *nal, size_t len)
{
	if (len <= PARAM_MAX) {
		memcpy(to, nal, len);
		*to_len = len;
	}
}

/*
 * The RTCP sender report ties RTP time to the wall clock. Players need it to put
 * sound and picture together. seconds is the time that belongs to ts.
 */
static size_t sender_report(uint8_t *p, const struct stream *s, uint32_t ts, double seconds)
{
	struct timespec t;
	double wall;

	clock_gettime(CLOCK_REALTIME, &t);
	wall = t.tv_sec + t.tv_nsec / 1e9 - (now() - seconds);
	p[0] = 0x80;
	p[1] = 200;
	put16(p + 2, 6);
	put32(p + 4, s->ssrc);
	put32(p + 8, (uint32_t)((uint64_t)wall + 2208988800u));
	put32(p + 12, (wall - (uint64_t)wall) * 4294967296.0);
	put32(p + 16, ts);
	put32(p + 20, s->packets);
	put32(p + 24, s->bytes);
	/* Source description with an empty name, which RTCP asks for */
	p[28] = 0x81;
	p[29] = 202;
	put16(p + 30, 2);
	put32(p + 32, s->ssrc);
	put32(p + 36, 0x01000000);
	return 40;
}

/*
 * Sends packets of one track to one client, after a sender report if one is due.
 * The packets are as in the packets buffer, and get the client's channel number.
 */
static int deliver(struct client *c, int track, uint8_t *data, size_t size, uint32_t ts,
		   double seconds)
{
	struct delivery *d = &c->track[track];
	const struct stream *s = &streams[track];
	struct sockaddr_in to = c->addr;
	uint8_t report[4 + 40];
	size_t pos, len;
	int due = !d->reported || now() - d->reported > REPORT;

	if (due) {
		d->reported = now();
		report[0] = '$';
		report[1] = d->channel + 1;
		put16(report + 2, sender_report(report + 4, s, ts, seconds));
	}
	if (d->transport == UDP) {
		to.sin_port = htons(d->rtcp_port);
		if (due)
			sendto(s->rtcp_fd, report + 4, 40, MSG_DONTWAIT,
			       (struct sockaddr *)&to, sizeof(to));
		to.sin_port = htons(d->rtp_port);
		for (pos = 0; pos < size; pos += 4 + len) {
			len = data[pos + 2] << 8 | data[pos + 3];
			sendto(s->rtp_fd, data + pos + 4, len, MSG_DONTWAIT,
			       (struct sockaddr *)&to, sizeof(to));
		}
		return 0;
	}
	if (data[1] != d->channel)
		for (pos = 0; pos < size; pos += 4 + (data[pos + 2] << 8 | data[pos + 3]))
			data[pos + 1] = d->channel;
	if (due && client_write(c, report, sizeof(report)))
		return -1;
	if (client_write(c, data, size))
		return -1;
	if (!c->pending_len)
		c->alive = now();
	return 0;
}

int rtsp_frame(const uint8_t *data, size_t len, double seconds)
{
	uint32_t ts = streams[VIDEO].base + (uint32_t)(uint64_t)(seconds * streams[VIDEO].clock);
	size_t pos, next, end;
	int i, key = 0;

	packets_len = 0;
	for (pos = start_code(data, len, 0); pos < len; pos = next) {
		pos += 3;
		next = start_code(data, len, pos);
		/* Zeros before a start code belong to it, not to the NAL unit. */
		for (end = next; end > pos && !data[end - 1]; end--)
			;
		if (end == pos)
			continue;
		if ((data[pos] & 31) == 5)
			key = 1;
		if ((data[pos] & 31) == 7)
			keep(sps, &sps_len, data + pos, end - pos);
		if ((data[pos] & 31) == 8)
			keep(pps, &pps_len, data + pos, end - pos);
		if (add_nal(data + pos, end - pos, next == len, ts))
			return key;
	}
	if (!packets_len)
		return key;

	for (i = 0; i < RTSP_MAX_CLIENTS; i++) {
		struct client *c = &clients[i];

		if (c->fd < 0 || !c->playing || c->track[VIDEO].transport == NONE)
			continue;
		/* Still busy with an earlier picture: skip to a key frame. */
		if (c->pending_len) {
			c->wait_key = 1;
			continue;
		}
		if (c->wait_key && !key)
			continue;
		c->wait_key = 0;
		c->started = 1;
		if (deliver(c, VIDEO, packets, packets_len, ts, seconds))
			drop(c, "connection lost");
	}
	return key;
}

void rtsp_audio(const uint8_t *data, size_t len, double seconds)
{
	uint8_t p[4 + 12 + AUDIO_MAX];
	int64_t ideal = seconds * RTSP_AUDIO_RATE;
	uint32_t ts;
	int i;

	if (len > AUDIO_MAX)
		return;
	/*
	 * Count samples, which gives players an even clock. After a gap, jump to the
	 * right time; follow a slow drift one sample at a time.
	 */
	if (audio_pos < 0 || llabs(ideal - audio_pos) > RTSP_AUDIO_RATE / 10)
		audio_pos = ideal;
	else if (llabs(ideal - audio_pos) > RTSP_AUDIO_RATE / 200)
		audio_pos += ideal > audio_pos ? 1 : -1;
	ts = streams[AUDIO].base + (uint32_t)audio_pos;
	seconds = (double)audio_pos / RTSP_AUDIO_RATE;
	audio_pos += len;

	p[0] = '$';
	p[1] = 0;
	put16(p + 2, 12 + len);
	rtp_header(p + 4, &streams[AUDIO], len, 0, ts);
	memcpy(p + 16, data, len);
	for (i = 0; i < RTSP_MAX_CLIENTS; i++) {
		struct client *c = &clients[i];

		if (c->fd < 0 || !c->started || c->track[AUDIO].transport == NONE ||
		    c->pending_len > BACKLOG)
			continue;
		if (deliver(c, AUDIO, p, 16 + len, ts, seconds))
			drop(c, "connection lost");
	}
}
