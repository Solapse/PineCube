// SPDX-License-Identifier: GPL-2.0
/*
 * Sends the microphone along with the live video, as G.711 A-law: 8000 samples
 * a second, one byte each. It costs next to nothing to make, and browsers can
 * play it over WebRTC as it is.
 */
#include <stdint.h>
#include "mic.h"
#include "rtsp.h"
#include "sound.h"

#define PACKET (RTSP_AUDIO_RATE / 50)	/* 20 ms */

static uint8_t packet[PACKET];
static unsigned int fill;
static double packet_start;
static int32_t average;		/* of the input, times 4096 */
static int gain = 1;

static uint8_t alaw(int v)
{
	int sign = v >= 0 ? 0x80 : 0, segment = 0;

	if (v < 0)
		v = -v - 1;
	if (v > 32767)
		v = 32767;
	v >>= 4;			/* 11 bits are left */
	while (v >> segment > 31)
		segment++;
	if (v > 15)
		v = (segment + 1) << 4 | (v >> segment & 15);
	return (v | sign) ^ 0x55;
}

int sound_open(int card, unsigned int volume)
{
	unsigned int boost = volume > MIC_MAX_BOOST ? MIC_MAX_BOOST : volume;

	gain = 1 << (volume - boost);
	return mic_open(card, RTSP_AUDIO_RATE, boost);
}

int sound_service(void)
{
	int16_t samples[512];
	double when = 0;
	int i, n, lost;

	do {
		n = mic_read(samples, sizeof(samples) / sizeof(*samples), &when, &lost);
		if (n < 0)
			return -1;
		if (lost)
			fill = 0;
		for (i = 0; i < n; i++) {
			/* Take out what changes slowly: an offset, and rumble below 80 Hz. */
			average += samples[i] * 256 - average / 16;
			if (!fill)
				packet_start = when + (double)i / RTSP_AUDIO_RATE;
			packet[fill++] = alaw((samples[i] - average / 4096) * gain);
			if (fill == PACKET) {
				rtsp_audio(packet, PACKET, packet_start);
				fill = 0;
			}
		}
	} while (n == sizeof(samples) / sizeof(*samples));
	return 0;
}
