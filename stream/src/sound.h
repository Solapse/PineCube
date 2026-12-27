/* SPDX-License-Identifier: GPL-2.0 */
/* Sends the microphone along with the live video, as G.711 A-law. */
#ifndef SOUND_H
#define SOUND_H

#define SOUND_MAX_VOLUME 10

/*
 * volume is 0 to 10. Up to 7 it sets the microphone's amplifier, and each step
 * above that doubles the signal. card is as for mic_open(). Returns a file
 * descriptor to poll, or -1.
 */
int sound_open(int card, unsigned int volume);

/*
 * Passes on what the microphone heard. Never blocks. Returns -1 when the
 * microphone has stopped working; the video goes on without it.
 */
int sound_service(void);

#endif
