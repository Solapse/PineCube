// SPDX-License-Identifier: GPL-2.0
/*
 * Stands in for speaker.c on a PC: "plays" at the right speed into the file
 * FAKE_SPEAKER, as raw 16-bit samples, and appends what happens to FAKE_LOG.
 * With FAKE_WIRING=0 or 1, the other wiring gives silence.
 */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include "../src/speaker.h"

static FILE *out;
static double start, rate;
static long written;
static int silent;

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void note(const char *what)
{
	FILE *f = fopen(getenv("FAKE_LOG"), "a");

	fprintf(f, "%.3f %s\n", now(), what);
	fclose(f);
}

int speaker_open(int card, unsigned int r, unsigned int volume, enum speaker_wiring wiring)
{
	const char *w = getenv("FAKE_WIRING");

	(void)card;
	(void)volume;
	silent = w && atoi(w) != (int)wiring;
	usleep(700000);		/* like the real driver */
	out = fopen(getenv("FAKE_SPEAKER"), "a");
	setvbuf(out, NULL, _IONBF, 0);
	rate = r;
	start = now();
	written = 0;
	note("on");
	return 0;
}

long speaker_waiting(void)
{
	long left = written - (long)((now() - start) * rate);

	if (left < 0) {
		if (written)
			note("ran empty");
		start = now();
		written = left = 0;
	}
	return left;
}

int speaker_write(const int16_t *s, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++) {
		int16_t v = silent ? 0 : s[i];

		fwrite(&v, 2, 1, out);
	}
	written += n;
	return 0;
}

void speaker_close(void)
{
	if (out) {
		fclose(out);
		note("off");
	}
	out = NULL;
}

void speaker_duck(int card, int on)
{
	(void)card;
	note(on ? "microphone down" : "microphone up");
}

void speaker_restore_mic(int card)
{
	(void)card;
}
