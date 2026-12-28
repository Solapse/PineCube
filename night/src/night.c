// SPDX-License-Identifier: GPL-2.0
/*
 * The board has no light sensor, so the camera is the sensor. By day that is easy.
 * At night the camera sees mostly its own LEDs, so a bright picture may only be
 * something close by. Before going back to day, the LEDs go off for a moment to see
 * how much light there is without them.
 */
#include <stdio.h>
#include "night.h"

void night_set(struct night *n, int night)
{
	n->is_night = night;
	n->same = 0;
	n->since_probe = NIGHT_PROBE_EVERY;
	n->probe_light = 0;
	/* The LEDs are never on behind a closed filter, where they would do nothing. */
	if (!night)
		n->hw->leds(0);
	n->hw->filter(!night);
	n->hw->colour(!night);
	if (night)
		n->hw->leds(1);
}

/* With the LEDs off for a moment: is it light enough for day? */
static int light_without_leds(struct night *n, double before)
{
	char text[96];
	double light;

	n->hw->leds(0);
	n->hw->wait(NIGHT_SETTLE);
	light = n->hw->light();
	if (light >= n->dark * NIGHT_DAY_FACTOR)
		return 1;
	n->hw->leds(1);
	n->hw->wait(NIGHT_SETTLE);
	n->since_probe = 0;
	n->probe_light = before;
	if (light >= 0) {
		snprintf(text, sizeof(text), "still dark: light %.0f with the LEDs, %.0f without", before, light);
		n->hw->log(text);
	}
	return 0;
}

void night_step(struct night *n)
{
	double light = n->hw->light();
	char text[96];
	int change;

	n->since_probe += NIGHT_STEP;
	if (light < 0) {
		n->same = 0;
		return;
	}
	if (!n->is_night)
		change = light < n->dark;
	else
		change = light >= n->dark * NIGHT_DAY_FACTOR &&
			 (n->since_probe >= NIGHT_PROBE_EVERY || light > n->probe_light * 1.5);
	n->same = change ? n->same + NIGHT_STEP : 0;
	if (n->same < NIGHT_DELAY)
		return;
	n->same = 0;
	if (n->is_night && !light_without_leds(n, light))
		return;
	snprintf(text, sizeof(text), "%s (light %.0f)", n->is_night ? "day" : "night", light);
	n->hw->log(text);
	night_set(n, !n->is_night);
	n->hw->wait(NIGHT_SETTLE);
}
