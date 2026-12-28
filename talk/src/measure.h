/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MEASURE_H
#define MEASURE_H

#include <stdint.h>

/* Plays tones, listens to them through the live stream, and prints what it hears. */
int measure(int card, unsigned int volume, const char *auth);

/* For programs that play something and wait for it. Both return 1 if the speaker fails. */
int speaker_play_sample(double s);
int speaker_play_end(void);

#endif
