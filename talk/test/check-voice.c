// SPDX-License-Identifier: GPL-2.0
/* Checks voice.c: decoding, the gate, one talker at a time, and the limits. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/voice.h"

static int failed;

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

static uint8_t tone[160], quiet[160], other[160], long_packet[1024];

static int peak(const int16_t *s, int n)
{
	int m = 0;

	while (n--)
		m = abs(s[n]) > m ? abs(s[n]) : m;
	return m;
}

int main(void)
{
	int16_t out[160];
	double t = 10;
	int i, n;

	/* Values from ITU-T G.711 */
	CHECK(voice_alaw(0xd5) == 8 && voice_alaw(0x55) == -8);
	CHECK(voice_alaw(0xaa) == 32256 && voice_alaw(0x2a) == -32256);

	memset(quiet, 0xd5, sizeof(quiet));
	for (i = 0; i < 160; i++) {
		tone[i] = i / 4 % 2 ? 0xa5 : 0x25;	/* 1 kHz square */
		other[i] = i / 8 % 2 ? 0xb5 : 0x35;
	}
	memset(long_packet, 0xd5, sizeof(long_packet));
	for (i = 900; i < 1024; i++)
		long_packet[i] = i / 4 % 2 ? 0x85 : 0x05;	/* quiet */
	/* Silence never opens the gate. */
	for (i = 0; i < 50; i++, t += .02)
		voice_packet(0, VOICE_PCMA, quiet, 160, t);
	CHECK(!voice_waiting() && !voice_take(out, 160, t));

	/* A voice does, after a packet and 60 ms have arrived. */
	voice_packet(0, VOICE_PCMA, tone, 160, t);
	CHECK(!voice_take(out, 160, t));
	for (i = 0; i < 3; i++)
		voice_packet(0, VOICE_PCMA, tone, 160, t);
	CHECK(voice_waiting() == 640 && voice_take(out, 160, t) && peak(out, 160) > 1000);

	/* Somebody else isn't mixed in, until the first is quiet for a second. */
	voice_packet(1, VOICE_PCMA, other, 160, t + .1);
	CHECK(voice_waiting() == 480);
	while (voice_take(out, 160, t))
		;
	voice_packet(1, VOICE_PCMA, other, 160, t + 1.2);
	CHECK(voice_waiting() == 160);
	/* A single packet is played too, a little later. */
	CHECK(!voice_take(out, 160, t + 1.25) && voice_take(out, 160, t + 1.42));

	/* When the first leaves, the other can talk at once. */
	voice_forget(1);
	voice_packet(0, VOICE_PCMA, tone, 160, t + 1.43);
	CHECK(voice_waiting() == 160);

	/* A backlog stays below 0.6 s. */
	for (i = 0; i < 100; i++)
		voice_packet(0, VOICE_PCMA, tone, 160, t + 2);
	CHECK(voice_waiting() == 4800);
	voice_reset();

	/* The gate closes 0.3 s after the voice, and quiet stays quiet. */
	for (i = n = 0; i < 100; i++) {
		size_t before = voice_waiting();

		voice_packet(0, VOICE_PCMU, (uint8_t[160]){ [0 ... 159] = 0xff }, 160, t + 2 + i * .02);
		n += voice_waiting() > before;
	}
	CHECK(n >= 14 && n <= 16);

	/* go2rtc's packets of 1024, with a word that starts near the end */
	voice_reset();
	voice_packet(0, VOICE_PCMA, long_packet, 1024, t + 6);
	CHECK(voice_waiting() == 1024 && !voice_take(out, 160, t + 6.1));
	voice_packet(0, VOICE_PCMA, long_packet, 1024, t + 6.128);
	CHECK(voice_take(out, 160, t + 6.13));

	/* Nonsense */
	voice_reset();
	voice_packet(0, 96, tone, 160, t + 9);
	voice_packet(7, VOICE_PCMA, tone, 160, t + 9);
	voice_packet(-1, VOICE_PCMA, tone, 160, t + 9);
	voice_packet(0, VOICE_PCMA, tone, 0, t + 9);
	voice_packet(0, VOICE_PCMA, tone, 100000, t + 9);
	CHECK(!voice_waiting());
	printf(failed ? "FAILED\n" : "voice: OK\n");
	return failed;
}
