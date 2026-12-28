// SPDX-License-Identifier: GPL-2.0
/*
 * Measures the speaker with the PineCube's own microphone.
 *
 * The chip's line output has two signals, left and right. The amplifier takes
 * two inputs, and the published schematic could not be read well enough to see
 * how they are connected. If it amplifies the difference between left and right,
 * the same sound on both gives silence, and right has to be left upside down
 * ("Mono Differential"). If each is used alone, "Stereo" is right, and the other
 * setting may cancel. So try both.
 *
 * The live stream has the microphone open, and only one program can. So this
 * listens to the stream, like any other viewer, without interrupting it.
 */
#include <arpa/inet.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "base64.h"
#include "measure.h"
#include "speaker.h"
#include "voice.h"

#define TONE 1.2	/* seconds */
#define SETTLE 0.6	/* seconds from playing until it surely arrived in the stream */
#define WINDOW (VOICE_RATE / 2)
#define LEVEL 8000	/* amplitude: 12 dB below the loudest */

static int stream = -1;
static uint8_t in[4096];
static size_t in_len;
static int16_t heard[WINDOW];
static size_t heard_pos;

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* Reads what the stream sent, and waits for it at most this long. */
static void listen_for(int ms)
{
	struct pollfd p = { .fd = stream, .events = POLLIN };
	size_t len, i;
	ssize_t n;

	if (stream < 0) {
		poll(NULL, 0, ms);
		return;
	}
	if (poll(&p, 1, ms) < 1)
		return;
	n = recv(stream, in + in_len, sizeof(in) - in_len, MSG_DONTWAIT);
	if (n <= 0) {
		close(stream);
		stream = -1;
		return;
	}
	in_len += n;
	while (in_len >= 4) {
		if (in[0] != '$') {	/* an answer to a request */
			memmove(in, in + 1, --in_len);
			continue;
		}
		len = 4 + (in[2] << 8 | in[3]);
		if (len > sizeof(in)) {
			in_len = 0;
			return;
		}
		if (in_len < len)
			return;
		if (in[1] == 0 && len > 16 && (in[5] & 127) == VOICE_PCMA)
			for (i = 16; i < len; i++) {
				heard[heard_pos] = voice_alaw(in[i]);
				heard_pos = (heard_pos + 1) % WINDOW;
			}
		in_len -= len;
		memmove(in, in + len, in_len);
	}
}

/* One request. Returns the status, with the headers in in[]. */
static int ask(const char *method, const char *url, const char *headers)
{
	static int seq;
	char out[900];
	double end = now() + 3;
	int n, status;

	n = snprintf(out, sizeof(out), "%s %s RTSP/1.0\r\nCSeq: %d\r\n%s\r\n", method, url, ++seq,
		     headers);
	if (send(stream, out, n, MSG_NOSIGNAL) != n)
		return -1;
	in_len = 0;
	while (now() < end) {
		struct pollfd p = { .fd = stream, .events = POLLIN };
		ssize_t r = poll(&p, 1, 200) > 0 ?
			    recv(stream, in + in_len, sizeof(in) - 1 - in_len, 0) : -1;

		if (!r)
			return -1;
		if (r < 0)
			continue;
		in_len += r;
		in[in_len] = 0;
		if (strstr((char *)in, "\r\n\r\n"))
			return sscanf((char *)in, "RTSP/1.0 %d", &status) == 1 ? status : -1;
	}
	return -1;
}

static int open_stream(const char *auth)
{
	const char *port = getenv("PORT");
	struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port ? atoi(port) : 8554),
				 .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
	char login[400] = "", headers[600], url[64];
	const char *p;
	size_t i;

	if (auth && *auth && strlen(auth) < 200) {
		strcpy(login, "Authorization: Basic ");
		base64(login + strlen(login), (const uint8_t *)auth, strlen(auth));
		strcat(login, "\r\n");
	}
	stream = socket(AF_INET, SOCK_STREAM, 0);
	if (stream < 0 || connect(stream, (struct sockaddr *)&a, sizeof(a)))
		return -1;
	snprintf(url, sizeof(url), "rtsp://127.0.0.1:%d/trackID=1", ntohs(a.sin_port));
	snprintf(headers, sizeof(headers),
		 "%sTransport: RTP/AVP/TCP;unicast;interleaved=0-1\r\n", login);
	if (ask("SETUP", url, headers) != 200)
		return -1;
	p = strstr((char *)in, "Session: ");
	i = p ? strcspn(p, ";\r\n") : 0;
	snprintf(headers, sizeof(headers), "%s%.*s\r\n", login, (int)(i < 60 ? i : 60), p ? p : "");
	if (ask("PLAY", url, headers) != 200)
		return -1;
	in_len = 0;
	return 0;
}

static int16_t block[80];
static size_t fill;

static int flush(void)
{
	long waiting;

	while ((waiting = speaker_waiting()) > VOICE_RATE / 10)
		listen_for(10);
	if (waiting < 0 || speaker_write(block, fill))
		return 1;
	fill = 0;
	return 0;
}

int speaker_play_sample(double s)
{
	block[fill++] = s;
	return fill == sizeof(block) / sizeof(*block) ? flush() : 0;
}

int speaker_play_end(void)
{
	double end = now() + 0.3;

	if (fill && flush())
		return 1;
	while (now() < end)
		listen_for(10);
	speaker_close();
	return 0;
}

/* How loud one frequency is in what the microphone heard last, in dB below the loudest */
static double level(double hz)
{
	double re = 0, im = 0;
	size_t i;

	for (i = 0; i < WINDOW; i++) {
		double a = 2 * M_PI * hz * i / VOICE_RATE;
		double w = 1 - cos(2 * M_PI * i / WINDOW);
		double s = heard[(heard_pos + i) % WINDOW] * w;

		re += s * cos(a);
		im += s * sin(a);
	}
	return 20 * log10(2 * sqrt(re * re + im * im) / WINDOW / 32768 + 1e-6);
}

static void wait_listening(double seconds)
{
	double end = now() + seconds;

	while (now() < end)
		listen_for(20);
}

/* Plays a tone, and returns how loud the microphone hears it. */
static int tone(double hz, double *db)
{
	unsigned int i, n = TONE * VOICE_RATE;

	for (i = 0; i < n; i++) {
		double edge = i < 80 ? i / 80.0 : n - i < 80 ? (n - i) / 80.0 : 1;

		if (speaker_play_sample(LEVEL * edge * sin(2 * M_PI * hz * i / VOICE_RATE)))
			return 1;
		/* Near the end, the last half second in the stream is all tone. */
		if (i == n - 1)
			*db = level(hz);
	}
	return 0;
}

int measure(int card, unsigned int volume, const char *auth)
{
	static const double tones[] = { 300, 500, 800, 1000, 1500, 2000, 2500, 3000, 3400 };
	static const char *names[] = { "stereo", "differential" };
	double db[2], quiet, d;
	unsigned int i;
	int w, best;

	if (open_stream(auth)) {
		if (stream >= 0)
			close(stream);
		stream = -1;
		printf("The live stream has no sound to listen to, so you have to listen yourself.\n");
	}
	/* The speaker is loud for a microphone this close. Turn the microphone down. */
	speaker_duck(card, 1);
	wait_listening(SETTLE + 0.6);
	quiet = level(1000);

	for (w = 0; w < 2; w++) {
		printf("%s beep: wiring %d (%s)", w ? "Second" : "First", w, names[w]);
		fflush(stdout);
		if (speaker_open(card, VOICE_RATE, volume, w) || tone(1000, &db[w]) ||
		    speaker_play_end()) {
			speaker_duck(card, 0);
			return 1;
		}
		if (stream >= 0)
			printf(": %.0f dB, and %.0f dB in silence", db[w], quiet);
		printf("\n");
		wait_listening(1);
	}
	if (stream < 0) {
		printf("RESULT UNKNOWN\n");
		speaker_duck(card, 0);
		return 0;
	}
	best = db[1] > db[0];
	if (db[best] < quiet + 10) {
		printf("RESULT SILENT\n");
		speaker_duck(card, 0);
		return 0;
	}
	printf("How well the speaker plays each tone, as the microphone hears it:\n");
	if (!speaker_open(card, VOICE_RATE, volume, best)) {
		for (i = 0; i < sizeof(tones) / sizeof(*tones); i++) {
			if (tone(tones[i], &d))
				break;
			printf("  %4.0f Hz: %.0f dB\n", tones[i], d);
		}
		speaker_play_end();
	}
	speaker_duck(card, 0);
	/* With hardly any difference, both work. */
	printf("RESULT WIRING=%d\n", db[1] > db[0] + 3 ? 1 : 0);
	return 0;
}
