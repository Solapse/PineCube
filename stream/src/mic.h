/* SPDX-License-Identifier: GPL-2.0 */
/* Reads the PineCube's microphone, straight from the kernel's sound driver. */
#ifndef MIC_H
#define MIC_H

#include <stddef.h>
#include <stdint.h>

#define MIC_MAX_BOOST 7

/*
 * Opens the microphone in mono. card is the sound card's number, or -1 to look
 * for the PineCube's. boost is 0 (none), or 1 to 7 (24 to 42 dB). Returns a
 * file descriptor to poll, or -1 with a message printed.
 */
int mic_open(int card, unsigned int rate, unsigned int boost);

/*
 * Reads what is waiting, at most max samples, and never blocks. Returns how many
 * samples, or -1 if the microphone stopped working. *when is the time that the
 * first of them was heard (CLOCK_MONOTONIC). *lost is set after a gap.
 */
int mic_read(int16_t *samples, size_t max, double *when, int *lost);

void mic_close(void);

#endif
