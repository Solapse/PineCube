/* SPDX-License-Identifier: GPL-2.0 */
/* Turns packets of G.711 into an even flow of samples for the speaker. */
#ifndef VOICE_H
#define VOICE_H

#include <stddef.h>
#include <stdint.h>

#define VOICE_RATE 8000
#define VOICE_TALKERS 4

/* RTP payload types */
#define VOICE_PCMU 0
#define VOICE_PCMA 8

/*
 * Takes one packet from a talker (0 to VOICE_TALKERS - 1). Only what is loud
 * enough to be a voice is kept, and only one talker is heard at a time. seconds
 * is the time now.
 */
void voice_packet(int talker, int type, const uint8_t *data, size_t len, double seconds);

/* Fills in n samples, with silence where there is no voice. Returns whether there was any. */
int voice_take(int16_t *out, size_t n, double seconds);

/*
 * How loud the loudest 20 ms were since the last call, in dB below the loudest
 * possible. -100 if nothing came. *voice is set if some of it was played.
 */
double voice_level(int *voice);

/* Samples that are waiting */
size_t voice_waiting(void);

/* A talker has left, or a new one uses the same number. */
void voice_forget(int talker);

/* One A-law sample */
int voice_alaw(uint8_t v);

/* Drops what is waiting. */
void voice_reset(void);

#endif
