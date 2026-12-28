/* SPDX-License-Identifier: GPL-2.0 */
/* Decides between day and night. The hardware is behind struct night_hw, so that a simulation can stand in. */
#ifndef NIGHT_H
#define NIGHT_H

struct night_hw {
	/* How much light the camera sees, in its own units. Negative if the camera is off. */
	double (*light)(void);
	void (*leds)(int on);
	void (*filter)(int day);	/* 1: blocks infrared, 0: lets it through */
	void (*colour)(int on);
	void (*wait)(double seconds);
	void (*log)(const char *text);
};

struct night {
	const struct night_hw *hw;
	double dark;		/* night starts below this much light */
	int is_night;
	double same;		/* seconds that the light has asked for a change */
	double since_probe;	/* seconds since the LEDs were last switched off to look */
	double probe_light;	/* the light just before that */
};

#define NIGHT_STEP 2.0		/* seconds between calls of night_step() */
#define NIGHT_DELAY 10.0	/* seconds of darkness, or light, before anything changes */
#define NIGHT_DAY_FACTOR 4.0	/* day needs this many times the light at which night starts */
#define NIGHT_PROBE_EVERY 900.0
#define NIGHT_SETTLE 4.0	/* seconds the camera needs to adjust its exposure */

void night_set(struct night *n, int night);
void night_step(struct night *n);

#endif
