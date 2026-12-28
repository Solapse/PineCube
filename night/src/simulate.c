// SPDX-License-Identifier: GPL-2.0
/* Runs the day and night logic through made-up days, and checks what it does. */
#include <stdio.h>
#include "night.h"

static double t, room, from_leds;
static int led, day, colours, switches, blinks, camera_off, failed;

static double see(void)
{
	/* An open filter also lets in more of the room's light */
	return camera_off ? -1 : room * (day ? 1 : 1.8) + (led && !day ? from_leds : 0);
}
static void leds(int on) { if (led && !on) blinks++; led = on; }
static void filter(int d) { if (d != day) switches++; day = d; }
static void colour(int on) { colours = on; }
static void pause_for(double s) { t += s; }
static void say(const char *text) { printf("  %6.0f s  %s\n", t, text); }

static const struct night_hw hw = { see, leds, filter, colour, pause_for, say };
static struct night n;

static void begin(const char *name, double ir)
{
	printf("%s\n", name);
	n = (struct night){ .hw = &hw, .dark = 55 };
	t = 0;
	from_leds = ir;
	camera_off = 0;
	day = 1;
	night_set(&n, 0);
	switches = blinks = 0;
}

static void run(double seconds, double to)
{
	double from = room, start = t;

	while (t - start < seconds) {
		room = from + (to - from) * (t - start) / seconds;
		night_step(&n);
		t += NIGHT_STEP;
	}
	room = to;
}

static void check(int ok, const char *what)
{
	printf("  %s: %s\n", ok ? "ok" : "FAILED", what);
	failed |= !ok;
}

int main(void)
{
	double irs[] = { 5, 60, 500, 5000 };
	unsigned int i;
	char name[64];

	for (i = 0; i < 4; i++) {
		snprintf(name, sizeof(name), "Dusk to dawn, LEDs give %.0f", irs[i]);
		room = 5000;
		begin(name, irs[i]);
		run(3600, 1);
		check(n.is_night && led && !day && !colours, "night after dusk");
		run(8 * 3600, 1);
		check(n.is_night && switches == 1, "stays night");
		check(blinks <= 8 * 4 + 1, "looks at most every 15 minutes");
		run(3600, 5000);
		check(!n.is_night && !led && day && colours && switches == 2, "day after dawn, one switch each way");
	}
	room = 1000;
	begin("Light switched off and on", 500);
	run(60, 1000); room = 1; run(60, 1);
	check(n.is_night, "night within a minute");
	room = 1000; run(120, 1000);
	check(!n.is_night, "day within two minutes");

	room = 1000;
	begin("Hand over the lens for 6 seconds", 500);
	room = 0; run(6, 0); room = 1000; run(60, 1000);
	check(!switches, "nothing changes");

	begin("Somebody walks close to the camera at night", 60);
	room = 1; run(120, 1);
	from_leds = 3000; run(120, 1); from_leds = 60; run(600, 1);
	check(n.is_night && switches == 1, "stays night");

	begin("Stream stops at night", 60);
	room = 1; run(120, 1); camera_off = 1; run(600, 1); camera_off = 0; run(60, 1);
	check(n.is_night && switches == 1, "stays night");

	for (room = 30; room < 400; room += 10) {
		double level = room;

		snprintf(name, sizeof(name), "Constant dim light %.0f", level);
		begin(name, 300);
		run(4 * 3600, level);
		check(switches <= 1, "does not go back and forth");
	}
	printf(failed ? "RESULT: FAILED\n" : "RESULT: OK\n");
	return failed;
}
