// SPDX-License-Identifier: GPL-2.0
/*
 * pinecam-talkd: plays what it receives over the network on the PineCube's
 * speaker.
 *
 *   pinecam-talkd [-c card] [-v volume] [-w wiring] [-d] port
 *
 * It is a small RTSP server (RFC 2326) that receives sound, as in the back
 * channel of the ONVIF streaming specification: the SDP has one sound track,
 * marked "sendonly", and after PLAY the client sends RTP with G.711 over the same
 * connection. go2rtc, which Frigate and Home Assistant use, can do that.
 * If the environment has CAM264_AUTH=user:password, talkers must give those.
 *
 * -c is the number of the sound card. Without it, the PineCube's own is used.
 * -v is the volume, 1 to 10.
 * -w is how the speaker is wired: 0 or 1. See measure.c.
 * -d turns the microphone down while somebody talks, against echo and howling.
 *
 *   pinecam-talkd -t [options]      plays a short chime
 *   pinecam-talkd -f file [options] plays a file of A-law samples
 *   pinecam-talkd -m [options]      measures the speaker, see measure.c
 *   pinecam-talkd -R                puts the microphone back after a crash
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "base64.h"
#include "measure.h"
#include "speaker.h"
#include "voice.h"

#define CLIENTS VOICE_TALKERS
#define BUFFER 8192
#define TIMEOUT 60		/* seconds without a sign of life */
#define AHEAD (VOICE_RATE / 10)	/* samples to keep ready for the speaker */
#define BLOCK (VOICE_RATE / 100)
#define UNDUCK 0.4		/* seconds after the last voice: AHEAD and the room's echo */
#define RETRY 10		/* seconds before trying a broken speaker again */

struct client {
	int fd;
	struct sockaddr_in addr;
	uint32_t session;
	int ready, playing, heard;
	uint8_t channel;
	double alive;
	char in[BUFFER + 1];
	size_t in_len;
};

static struct client clients[CLIENTS];
static char *auth64;
static volatile sig_atomic_t stopped;

static int card = -1, duck;
static unsigned int volume = 6;
static enum speaker_wiring wiring = SPEAKER_STEREO;

static void on_signal(int sig)
{
	(void)sig;
	stopped = 1;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void drop(struct client *c, const char *why)
{
	char name[INET_ADDRSTRLEN] = "?";

	inet_ntop(AF_INET, &c->addr.sin_addr, name, sizeof(name));
	if (c->playing)
		printf("%s left: %s\n", name, why);
	close(c->fd);
	voice_forget(c - clients);
	memset(c, 0, sizeof(*c));
	c->fd = -1;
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

static int reply(struct client *c, const char *req, const char *status, const char *headers,
		 const char *body)
{
	const char *h = header(req, "CSeq");
	char out[2048];
	int n;

	n = snprintf(out, sizeof(out), "RTSP/1.0 %s\r\nCSeq: %lu\r\nServer: pinecam-talk\r\n%s",
		     status, h ? strtoul(h, NULL, 10) : 0, headers);
	if (body)
		n += snprintf(out + n, sizeof(out) - n, "Content-Length: %zu\r\n\r\n%s",
			      strlen(body), body);
	else
		n += snprintf(out + n, sizeof(out) - n, "\r\n");
	/* Answers are short: a client that doesn't take one is gone. */
	return send(c->fd, out, n, MSG_NOSIGNAL | MSG_DONTWAIT) == n ? 0 : -1;
}

static int describe(struct client *c, const char *req, const char *url)
{
	char headers[700];

	snprintf(headers, sizeof(headers),
		 "Content-Base: %.500s%s\r\nContent-Type: application/sdp\r\n",
		 url, url[0] && url[strlen(url) - 1] == '/' ? "" : "/");
	return reply(c, req, "200 OK", headers,
		     "v=0\r\no=- 1 1 IN IP4 0.0.0.0\r\ns=PineCube speaker\r\nc=IN IP4 0.0.0.0\r\n"
		     "t=0 0\r\na=control:*\r\nm=audio 0 RTP/AVP 8 0\r\na=rtpmap:8 PCMA/8000\r\n"
		     "a=rtpmap:0 PCMU/8000\r\na=control:trackID=0\r\na=sendonly\r\n");
}

static int setup(struct client *c, const char *req)
{
	const char *t = header(req, "Transport"), *p;
	char line[256] = "", headers[200];
	unsigned int channel;

	if (c->playing)
		return reply(c, req, "455 Method Not Valid in This State", "", NULL);
	if (t)
		snprintf(line, sizeof(line), "%.*s", (int)strcspn(t, "\r\n"), t);
	if (!strcasestr(line, "RTP/AVP/TCP"))
		return reply(c, req, "461 Unsupported Transport", "", NULL);
	p = strcasestr(line, "interleaved=");
	if (!p || sscanf(p + 12, "%u", &channel) != 1 || channel > 254)
		channel = 0;
	if (!c->session && getrandom(&c->session, sizeof(c->session), 0) < 0)
		return -1;
	c->channel = channel;
	c->ready = 1;
	snprintf(headers, sizeof(headers),
		 "Transport: RTP/AVP/TCP;unicast;interleaved=%u-%u\r\nSession: %08X;timeout=%d\r\n",
		 channel, channel + 1, c->session, TIMEOUT);
	return reply(c, req, "200 OK", headers, NULL);
}

/* One complete request, without its body. Returns -1 to hang up. */
static int request(struct client *c, const char *req)
{
	char method[24], url[600], session[40] = "", name[INET_ADDRSTRLEN] = "?";

	if (sscanf(req, "%23s %599s RTSP/1.", method, url) != 2)
		return -1;
	if (c->session)
		snprintf(session, sizeof(session), "Session: %08X\r\n", c->session);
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
		return setup(c, req);
	if (!strcmp(method, "PLAY")) {
		if (!c->ready)
			return reply(c, req, "455 Method Not Valid in This State", "", NULL);
		if (!c->playing) {
			inet_ntop(AF_INET, &c->addr.sin_addr, name, sizeof(name));
			printf("%s can talk\n", name);
		}
		c->playing = 1;
		return reply(c, req, "200 OK", session, NULL);
	}
	if (!strcmp(method, "GET_PARAMETER") || !strcmp(method, "SET_PARAMETER"))
		return reply(c, req, "200 OK", session, NULL);
	if (!strcmp(method, "TEARDOWN")) {
		reply(c, req, "200 OK", session, NULL);
		return -1;
	}
	return reply(c, req, "501 Not Implemented", "", NULL);
}

static void rtp(struct client *c, const uint8_t *p, size_t len)
{
	size_t start = 12, padding = 0;
	char name[INET_ADDRSTRLEN] = "?";

	if (len < 12 || p[0] >> 6 != 2)
		return;
	start += (p[0] & 15) * 4;
	if (p[0] & 0x10) {		/* header extension */
		if (start + 4 > len)
			return;
		start += 4 + (p[start + 2] << 8 | p[start + 3]) * 4;
	}
	if (p[0] & 0x20)
		padding = p[len - 1];
	if (start + padding >= len)
		return;
	if (!c->heard) {
		inet_ntop(AF_INET, &c->addr.sin_addr, name, sizeof(name));
		printf("sound from %s, type %d, %zu bytes a packet\n", name, p[1] & 127,
		       len - padding - start);
		c->heard = 1;
	}
	voice_packet(c - clients, p[1] & 127, p + start, len - padding - start, now());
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
	ssize_t n = recv(c->fd, c->in + c->in_len, BUFFER - c->in_len, MSG_DONTWAIT);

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

		if (c->in[0] == '$') {
			if (c->in_len < 4)
				break;
			len = 4 + ((uint8_t)c->in[2] << 8 | (uint8_t)c->in[3]);
			if (len > BUFFER)
				return "sent too much";
			if (c->in_len < len)
				break;
			if (c->playing && (uint8_t)c->in[1] == c->channel)
				rtp(c, (uint8_t *)c->in + 4, len - 4);
			consume(c, len);
			continue;
		}
		if (c->in[0] == '\r' || c->in[0] == '\n') {
			consume(c, 1);
			continue;
		}
		end = strstr(c->in, "\r\n\r\n");
		if (!end) {
			if (c->in_len == BUFFER || strlen(c->in) != c->in_len)
				return "sent a bad request";
			break;
		}
		end[2] = 0;
		h = header(c->in, "Content-Length");
		if (h)
			body = strtoul(h, NULL, 10);
		len = end + 4 - c->in;
		if (body > BUFFER - len)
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

static void accept_client(int listen_fd)
{
	struct sockaddr_in a;
	socklen_t len = sizeof(a);
	int fd, i, on = 1;

	fd = accept4(listen_fd, (struct sockaddr *)&a, &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (fd < 0)
		return;
	for (i = 0; i < CLIENTS; i++)
		if (clients[i].fd < 0)
			break;
	if (i == CLIENTS) {
		close(fd);
		return;
	}
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
	clients[i].fd = fd;
	clients[i].addr = a;
	clients[i].alive = now();
}

/* Keeps the loudness of the last 10 seconds where "pinecam-talk status" finds it. */
static void write_level(double t)
{
	static double level[10], next;
	static int voice[10], pos;
	const char *dir = getenv("RUNTIME_DIRECTORY");
	double loudest = -100;
	char path[200];
	int i, heard = 0;
	FILE *f;

	if (!dir || t < next)
		return;
	next = t + 1;
	level[pos] = voice_level(&voice[pos]);
	pos = (pos + 1) % 10;
	for (i = 0; i < 10; i++) {
		if (level[i] && level[i] > loudest)
			loudest = level[i];
		heard |= voice[i];
	}
	snprintf(path, sizeof(path), "%s/level", dir);
	f = fopen(path, "w");
	if (!f)
		return;
	if (loudest <= -100)
		fprintf(f, "last 10 seconds: only silence arrived\n");
	else
		fprintf(f, "last 10 seconds: loudest sound %.0f dB, %s\n", loudest,
			heard ? "played on the speaker" : "too quiet to play");
	fclose(f);
}

static void forget_level(void)
{
	const char *dir = getenv("RUNTIME_DIRECTORY");
	char path[200];

	if (!dir)
		return;
	snprintf(path, sizeof(path), "%s/level", dir);
	unlink(path);
}

static int play_file(const char *name)
{
	FILE *f = fopen(name, "rb");
	int c;

	if (!f) {
		perror(name);
		return 1;
	}
	if (speaker_open(card, VOICE_RATE, volume, wiring))
		return 1;
	while ((c = getc(f)) != EOF)
		if (speaker_play_sample(voice_alaw(c)))
			return 1;
	fclose(f);
	return speaker_play_end();
}

static int serve(unsigned int port)
{
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	int i, on = 1, is_open = 0, ducking = 0;
	double retry = 0, last_voice = 0;

	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof(a)) || listen(fd, 4)) {
		perror("FAILED: start the network server");
		return 1;
	}
	for (i = 0; i < CLIENTS; i++)
		clients[i].fd = -1;
	printf("ready on port %u, volume %u, wiring %d, microphone %s while somebody talks\n",
	       port, volume, wiring, duck ? "down" : "unchanged");

	while (!stopped) {
		struct pollfd p[1 + CLIENTS] = { { .fd = fd, .events = POLLIN } };
		int talkers = 0;
		double t;

		for (i = 0; i < CLIENTS; i++)
			p[1 + i] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
		if (poll(p, 1 + CLIENTS, is_open ? 20 : 5000) < 0 && errno != EINTR) {
			perror("FAILED: poll");
			break;
		}
		if (p[0].revents)
			accept_client(fd);
		t = now();
		for (i = 0; i < CLIENTS; i++) {
			const char *why;

			if (clients[i].fd < 0)
				continue;
			why = client_read(&clients[i]);
			if (!why && t - clients[i].alive > TIMEOUT)
				why = "no sign of life";
			if (why)
				drop(&clients[i], why);
			else
				talkers += clients[i].playing;
		}

		if (talkers)
			write_level(t);

		/* The speaker is on while somebody could talk, so that the first word isn't lost. */
		if (talkers && !is_open && t >= retry) {
			if (speaker_open(card, VOICE_RATE, volume, wiring)) {
				retry = now() + RETRY;
			} else {
				is_open = 1;
				printf("speaker on\n");
			}
		}
		while (is_open) {
			int16_t block[BLOCK];
			long waiting = speaker_waiting();

			if (waiting >= AHEAD)
				break;
			t = now();
			if (waiting >= 0 && voice_take(block, BLOCK, t)) {
				last_voice = t;
				if (duck && !ducking)
					speaker_duck(card, ducking = 1);
			}
			if (waiting < 0 || speaker_write(block, BLOCK)) {
				speaker_close();
				is_open = 0;
				retry = t + RETRY;
			}
		}
		if (!talkers && is_open && now() - last_voice > UNDUCK) {
			speaker_close();
			voice_reset();
			forget_level();
			is_open = 0;
			printf("speaker off\n");
		}
		if (!is_open)
			voice_reset();
		if (ducking && now() - last_voice > UNDUCK)
			speaker_duck(card, ducking = 0);
	}
	speaker_duck(card, 0);
	speaker_close();
	return 0;
}

static int chime(void)
{
	static const double notes[] = { 659.3, 523.3 };
	unsigned int i, n = VOICE_RATE * 6 / 10;

	if (speaker_open(card, VOICE_RATE, volume, wiring))
		return 1;
	for (i = 0; i < 2 * n + VOICE_RATE / 5; i++) {
		unsigned int k = i % n;
		double s = i < 2 * n ? 12000 * exp(-4.0 * k / n) * (k < 40 ? k / 40.0 : 1) *
			   sin(2 * M_PI * notes[i / n] * k / VOICE_RATE) : 0;

		if (speaker_play_sample(s))
			return 1;
	}
	return speaker_play_end();
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_handler = on_signal };
	const char *auth = getenv("CAM264_AUTH"), *file = NULL;
	int opt, mode = 0;

	while ((opt = getopt(argc, argv, "c:v:w:df:tmR")) != -1)
		switch (opt) {
		case 'c': card = atoi(optarg); break;
		case 'v': volume = atoi(optarg); break;
		case 'w': wiring = atoi(optarg) ? SPEAKER_DIFFERENTIAL : SPEAKER_STEREO; break;
		case 'd': duck = 1; break;
		case 'f': file = optarg; mode = opt; break;
		case 't': case 'm': case 'R': mode = opt; break;
		default: return 2;
		}
	if (optind + !mode != argc || volume < 1 || volume > SPEAKER_MAX_VOLUME) {
		fprintf(stderr, "usage: %s [-c card] [-v 1-10] [-w 0|1] [-d] port | -t | -m | -R\n",
			argv[0]);
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	speaker_restore_mic(card);
	if (mode == 'R')
		return 0;
	if (mode == 't')
		return chime();
	if (mode == 'f')
		return play_file(file);
	if (mode == 'm')
		return measure(card, volume, auth);
	if (auth && *auth) {
		auth64 = malloc(strlen(auth) * 4 / 3 + 8);
		if (!auth64)
			return 1;
		base64(auth64, (const uint8_t *)auth, strlen(auth));
	}
	return serve(atoi(argv[optind]));
}
