/* SPDX-License-Identifier: GPL-2.0 */
/* Plays on the PineCube's speaker, straight through the kernel's sound driver. */
#ifndef SPEAKER_H
#define SPEAKER_H

#include <stddef.h>
#include <stdint.h>

#define SPEAKER_MAX_VOLUME 10

enum speaker_wiring { SPEAKER_STEREO, SPEAKER_DIFFERENTIAL };

/*
 * Switches the speaker on, in mono. card is the sound card's number, or -1 to
 * look for the PineCube's. volume is 1 to 10, in steps of 3 dB. The kernel's
 * driver needs 0.7 s for this. Returns -1 with a message printed if it fails.
 */
int speaker_open(int card, unsigned int rate, unsigned int volume, enum speaker_wiring wiring);

/* Samples that still have to be played, or -1 if the speaker stopped working. */
long speaker_waiting(void);

/* Never blocks. Returns -1 if the speaker stopped working. */
int speaker_write(const int16_t *samples, size_t n);

/* Switches off. The driver keeps the amplifier on for about 5 more seconds. */
void speaker_close(void);

/*
 * Turns the microphone's amplifier down while the speaker plays, and back
 * afterwards. The old setting is kept in a file, so that speaker_restore_mic()
 * can put it back after a crash.
 */
void speaker_duck(int card, int on);
void speaker_restore_mic(int card);

#endif
