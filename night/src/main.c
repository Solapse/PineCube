// SPDX-License-Identifier: GPL-2.0
/*
 * pinecam-nightd: night vision for the PineCube. Runs beside the live stream.
 *
 *   pinecam-nightd auto|day|night   switch and keep going until stopped
 *   pinecam-nightd light            print how much light the camera sees
 *   pinecam-nightd test             find out in a dark room how the LEDs and the filter
 *                                   are wired, and print the settings for it
 *
 * Settings come from the environment: LED_ON and FILTER_DAY (0 or 1), NIGHT_BELOW,
 * NIGHT_FPS and FILTER_GPIO (chip label:line). The camera belongs to the stream, so this
 * changes only its saturation, and at night how far its automatic exposure may go.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>
#include "night.h"

#define BUS "/dev/i2c-1"
#define CAMERA 0x3c
#define RECOVER "/usr/local/lib/pinecam-night/restart-camera.sh"
#define COLOUR 64	/* the driver's normal saturation */
#define GREY 1		/* 0 would switch the adjustment off, which gives colour */

/* How far the camera may turn itself up at night. The lights are weak. */
#define DAY_GAIN 0x0f8		/* 15.5 times, the driver's limit */
#define NIGHT_GAIN 0x3ff	/* 64 times, all there is */

/*
 * The camera's automatic exposure loses the higher bits of exposures from 2048 lines
 * on: 26 bands of 168 lines gave 272 lines instead of 4368, and 15 gave 472 instead of
 * 2520. So it only goes up to this. Longer exposures work when they are set by hand.
 */
#define MAX_EXPOSURE 2040
#define MAX_BANDS 63
#define FIXED_BELOW 30		/* expose longer when the picture is darker than this */
#define FIXED_ABOVE 100		/* and stop when it is brighter than this */

static double night_fps = 5;
static int led_on = 0, filter_day = 0, gpio = -1;
static int boosted;	/* night limits are in use */
static unsigned int looks;
static int jammed;	/* timeouts in a row */
static volatile sig_atomic_t stopped;

static void on_signal(int sig)
{
	(void)sig;
	stopped = 1;
}

static void say(const char *text)
{
	printf("%s\n", text);
}

static void pause_for(double seconds)
{
	struct timespec t = { (time_t)seconds, (long)((seconds - (time_t)seconds) * 1e9) };

	/* A signal ends the pause early */
	if (!stopped)
		nanosleep(&t, NULL);
}

/* Reads count registers in a row. */
static int camera_read_block(int fd, unsigned int reg, uint8_t *in, unsigned int count)
{
	uint8_t out[2] = { reg >> 8, reg };
	struct i2c_msg msg[2] = {
		{ .addr = CAMERA, .len = 2, .buf = out },
		{ .addr = CAMERA, .len = count, .buf = in, .flags = I2C_M_RD } };
	struct i2c_rdwr_ioctl_data data = { .msgs = msg, .nmsgs = 2 };

	if (ioctl(fd, I2C_RDWR, &data) >= 0) {
		jammed = 0;
		return 0;
	}
	/* A camera that is off doesn't answer. A timeout means that the bus hangs. */
	jammed = errno == ETIMEDOUT ? jammed + 1 : 0;
	return -1;
}

/* The same as one number, most significant register first. */
static long camera_read(int fd, unsigned int reg, unsigned int count)
{
	uint8_t in[4];
	unsigned int i;
	long value = 0;

	if (camera_read_block(fd, reg, in, count))
		return -1;
	for (i = 0; i < count; i++)
		value = value << 8 | in[i];
	return value;
}

static int camera_write(int fd, unsigned int reg, unsigned int value, unsigned int count)
{
	uint8_t out[4] = { reg >> 8, reg, count > 1 ? value >> 8 : value, value };
	struct i2c_msg msg = { .addr = CAMERA, .len = 2 + count, .buf = out };
	struct i2c_rdwr_ioctl_data data = { .msgs = &msg, .nmsgs = 1 };

	return ioctl(fd, I2C_RDWR, &data) < 0 ? -1 : 0;
}

/* Opens the camera's controls in its kernel driver. */
static int open_controls(void)
{
	char path[80], name[64];
	int i;

	for (i = 0; i < 32; i++) {
		FILE *f;

		snprintf(path, sizeof(path), "/sys/class/video4linux/v4l-subdev%d/name", i);
		f = fopen(path, "r");
		if (!f)
			continue;
		if (!fgets(name, sizeof(name), f))
			name[0] = 0;
		fclose(f);
		if (strncmp(name, "ov5640", 6))
			continue;
		snprintf(path, sizeof(path), "/dev/v4l-subdev%d", i);
		return open(path, O_RDWR);
	}
	errno = ENODEV;
	return -1;
}

/*
 * Lines per frame without the changes made at night. The driver doesn't notice those,
 * so it still has the normal number. This doesn't use the bus. 0 if there is no camera.
 */
static long normal_lines(void)
{
	struct v4l2_control c = { .id = V4L2_CID_VBLANK };
	struct v4l2_subdev_format f = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
	int sub = open_controls();
	int err = sub < 0 || ioctl(sub, VIDIOC_G_CTRL, &c) || ioctl(sub, VIDIOC_SUBDEV_G_FMT, &f);

	if (sub >= 0)
		close(sub);
	return err ? 0 : (long)f.format.height + c.value;
}

/* The stream's frame rate. Exposure is counted in lines, so the time depends on it. */
static double frame_rate(void)
{
	FILE *f = fopen("/etc/default/pinecam", "r");
	unsigned int fps = 0;
	char line[128];

	while (f && fgets(line, sizeof(line), f))
		if (sscanf(line, "FPS=%u", &fps) == 1)
			break;
	if (f)
		fclose(f);
	return fps ? fps : 15;
}

struct reading { long average, lines, gain; int fixed; };

/*
 * Brightness of the picture divided by how hard the camera worked for it: exposure in
 * seconds times gain. The automatic exposure keeps the brightness near 44, so in
 * 1080p at 15 frames a second it runs out of range at about 43, without the changes
 * for the night.
 *
 * Two short transfers. Many of them have hung the camera's bus before.
 */
static double measure(struct reading *r)
{
	uint8_t v[12];	/* 0x3500 to 0x350b */
	long normal = normal_lines();
	int fd = open(BUS, O_RDWR), err;

	if (fd < 0)
		return -1;
	err = !normal || camera_read_block(fd, 0x3500, v, sizeof(v));
	r->average = err ? -1 : camera_read(fd, 0x56a1, 1);
	close(fd);
	if (r->average < 0)
		return -1;
	r->lines = (v[0] & 15) << 12 | v[1] << 4 | v[2] >> 4;	/* registers have 1/16 lines */
	r->fixed = (v[3] & 3) == 3;
	r->gain = (v[10] & 3) << 8 | v[11];			/* in 1/16 */
	if (!r->gain || !r->lines)
		return -1;
	return r->average / (r->lines / (normal * frame_rate()) * (r->gain / 16.0));
}

static unsigned int bands(long lines, long step)
{
	return lines / step > MAX_BANDS ? MAX_BANDS : lines / step;
}

/*
 * Exposes every frame for as long and with as much gain as possible, so that pictures
 * can be compared, or gives the camera back to its automatic exposure.
 */
static void fixed_exposure(int on, int force)
{
	int fd = open(BUS, O_RDWR);
	long total;

	if (fd < 0)
		return;
	total = camera_read(fd, 0x380e, 2);
	/* In short frames the automatic exposure can do it all */
	if (total > 4 && !(on && total - 4 <= MAX_EXPOSURE && !force)) {
		/* The automatic exposure continues from the last values */
		long lines = on || total - 4 < MAX_EXPOSURE ? total - 4 : MAX_EXPOSURE;

		camera_write(fd, 0x3503, 3, 1);
		camera_write(fd, 0x3500, lines >> 12, 1);
		camera_write(fd, 0x3501, lines << 4 & 0xffff, 2);
		camera_write(fd, 0x350a, NIGHT_GAIN, 2);
		if (!on)
			camera_write(fd, 0x3503, 0, 1);
	}
	close(fd);
}

/*
 * At night: fewer frames, so that each can be exposed for longer, and more gain. The
 * automatic exposure stays on and uses only what it needs. The driver has no controls
 * for this. The camera forgets it when the stream restarts, so this is called often.
 */
static void boost(int on)
{
	int fd = open(BUS, O_RDWR);
	long normal, lines, longest, step50, step60, gain = on ? NIGHT_GAIN : DAY_GAIN;
	double fps = frame_rate();
	long now, a, b;
	int err = 0;

	if (fd < 0)
		return;
	normal = normal_lines();
	now = camera_read(fd, 0x380e, 2);
	if (!normal || now < 0)
		goto out;	/* the camera is off, and starts with its normal values */
	lines = on && fps > night_fps ? normal * fps / night_fps : normal;
	if (lines > 0xfff0)
		lines = 0xfff0;
	longest = lines - 4 < MAX_EXPOSURE ? lines - 4 : MAX_EXPOSURE;
	if (now == lines && camera_read(fd, 0x3a18, 2) == gain)
		goto out;
	a = camera_read(fd, 0x3a08, 2);
	b = camera_read(fd, 0x3a0a, 2);
	step50 = a > 0 ? a & 0x3ff : 0;
	step60 = b > 0 ? b & 0x3ff : 0;
	/* The frame must never be shorter than the longest exposure */
	if (now < lines)
		err |= camera_write(fd, 0x380e, lines, 2);
	err |= camera_write(fd, 0x3a02, longest, 2);
	err |= camera_write(fd, 0x3a14, longest, 2);
	/* Exposure in whole flickers of the mains: the most of those in a frame */
	if (step50)
		err |= camera_write(fd, 0x3a0e, bands(longest, step50), 1);
	if (step60)
		err |= camera_write(fd, 0x3a0d, bands(longest, step60), 1);
	err |= camera_write(fd, 0x3a18, gain, 2);
	if (now > lines) {
		/* Shorten the exposure first, and give the long frame time to end */
		err |= camera_write(fd, 0x3503, 3, 1);
		err |= camera_write(fd, 0x3500, longest >> 12, 1);
		err |= camera_write(fd, 0x3501, longest << 4 & 0xffff, 2);
		err |= camera_write(fd, 0x350a, gain, 2);
		sleep(1);	/* also while stopping */
		err |= camera_write(fd, 0x380e, lines, 2);
		err |= camera_write(fd, 0x3503, 0, 1);
	}
	if (err)
		fprintf(stderr, "note: could not change the camera's exposure limits: %s\n", strerror(errno));
out:
	close(fd);
}

/*
 * For every look at the light. At night, when the automatic exposure is at its limit
 * and the picture is still dark, take the whole frame's time. That can't follow the
 * light, so go back as soon as something bright turns up.
 */
static double light(void)
{
	struct reading r;
	double l;

	/* Now and then, because the camera forgets it when the stream restarts */
	if (boosted && looks++ % 8 == 0)
		boost(1);
	l = measure(&r);
	if (l < 0 || !boosted)
		return l;
	if (r.fixed) {
		if (r.average > FIXED_ABOVE)
			fixed_exposure(0, 0);
	} else if (r.average < FIXED_BELOW && r.gain >= NIGHT_GAIN * 9 / 10 &&
		   r.lines >= MAX_EXPOSURE * 8 / 10) {
		fixed_exposure(1, 0);
	}
	return l;
}

static void write_led(const char *name, int value)
{
	char path[80];
	FILE *f;

	snprintf(path, sizeof(path), "/sys/class/leds/%s/brightness", name);
	f = fopen(path, "w");
	if (!f || fprintf(f, "%d\n", value) < 0 || fclose(f))
		fprintf(stderr, "note: could not set %s: %s\n", path, strerror(errno));
}

static void leds_raw(int value)
{
	write_led("pine64:ir:led1", value);
	write_led("pine64:ir:led2", value);
}

static void leds(int on)
{
	leds_raw(on ? led_on : !led_on);
}

static void filter_raw(int value)
{
	struct gpio_v2_line_values v = { .bits = value, .mask = 1 };

	if (ioctl(gpio, GPIO_V2_LINE_SET_VALUES_IOCTL, &v))
		fprintf(stderr, "note: could not move the filter: %s\n", strerror(errno));
}

static void filter(int day)
{
	filter_raw(day ? filter_day : !filter_day);
}

static void colour(int on)
{
	struct v4l2_control c = { .id = V4L2_CID_SATURATION, .value = on ? COLOUR : GREY };
	int fd = open_controls();

	if (fd < 0 || ioctl(fd, VIDIOC_S_CTRL, &c))
		fprintf(stderr, "note: could not change the colour: %s\n", strerror(errno));
	if (fd >= 0)
		close(fd);
}

static void picture(int day)
{
	colour(day);
	boosted = !day;
	looks = 1;
	boost(!day);
}

/* The filter's motor driver hangs on one GPIO, PB13. */
static int open_filter(const char *where)
{
	char label[32] = "", path[32];
	unsigned int line = 0;
	int i, fd;

	if (sscanf(where, "%31[^:]:%u", label, &line) != 2)
		return -1;
	for (i = 0; i < 16; i++) {
		struct gpiochip_info info = { 0 };
		struct gpio_v2_line_request req = { .offsets = { line }, .num_lines = 1,
			.consumer = "pinecam-night",
			.config = { .flags = GPIO_V2_LINE_FLAG_OUTPUT, .num_attrs = 1,
				    .attrs = { { .attr = { .id = GPIO_V2_LINE_ATTR_ID_OUTPUT_VALUES,
							   .values = filter_day }, .mask = 1 } } } };

		snprintf(path, sizeof(path), "/dev/gpiochip%d", i);
		fd = open(path, O_RDWR);
		if (fd < 0)
			continue;
		if (!ioctl(fd, GPIO_GET_CHIPINFO_IOCTL, &info) && !strcmp(info.label, label)) {
			i = ioctl(fd, GPIO_V2_GET_LINE_IOCTL, &req);
			close(fd);
			return i ? -1 : req.fd;
		}
		close(fd);
	}
	errno = ENODEV;
	return -1;
}

/* The camera's limits as it has them, to see why an exposure stops short */
static void show_limits(void)
{
	int fd = open(BUS, O_RDWR);

	if (fd < 0)
		return;
	printf("Limits: exposure %ld and %ld, bands %ld x %ld and %ld x %ld, gain %ld, control 0x%lx 0x%lx\n",
	       camera_read(fd, 0x3a02, 2), camera_read(fd, 0x3a14, 2),
	       camera_read(fd, 0x3a0d, 1), camera_read(fd, 0x3a0a, 2),
	       camera_read(fd, 0x3a0e, 1), camera_read(fd, 0x3a08, 2),
	       camera_read(fd, 0x3a18, 2), camera_read(fd, 0x3a00, 1), camera_read(fd, 0x3503, 1));
	close(fd);
}

/*
 * In a dark room, only LEDs that are on and a filter that lets infrared through give a
 * bright picture. So the brightest of the four combinations shows how both are wired.
 */
static int test(void)
{
	double seen[2][2];
	struct reading r;
	int led, position, l = 0, p = 0, i;

	printf("Measuring, about 75 seconds. The filter should click.\n");
	picture(0);
	fixed_exposure(1, 1);
	for (position = 0; position < 2 && !stopped; position++)
		for (led = 0; led < 2 && !stopped; led++) {
			filter_raw(position);
			leds_raw(led);
			pause_for(3 * NIGHT_SETTLE);
			seen[led][position] = measure(&r);
			if (seen[led][position] < 0) {
				fprintf(stderr, "PROBLEM: the camera is off. Is the stream running?\n");
				fixed_exposure(0, 0);
				return 1;
			}
			printf("LED_ON=%d FILTER=%d light %.2f (brightness %ld of 255, exposure %ld lines, gain %.1f)\n",
			       led, position, seen[led][position], r.average, r.lines, r.gain / 16.0);
			if (seen[led][position] > seen[l][p]) {
				l = led;
				p = position;
			}
		}
	/* What the picture will be like at night, the brightest way */
	filter_raw(p);
	leds_raw(l);
	fixed_exposure(0, 0);
	for (i = 0; i < 10 && !stopped; i++) {
		pause_for(NIGHT_STEP);
		light();
	}
	pause_for(NIGHT_SETTLE);
	if (stopped)
		return 1;
	if (measure(&r) >= 0)
		printf("Night picture: brightness %ld of 255, exposure %ld lines, gain %.1f, %s\n",
		       r.average, r.lines, r.gain / 16.0, r.fixed ? "fixed" : "automatic");
	show_limits();
	if (seen[l][p] < 1.5 * seen[!l][p] || seen[l][p] < 1.3 * seen[l][!p]) {
		printf("UNCLEAR: too little difference. The room may be too light, or the LEDs or\n"
		       "the filter don't work. Settings stay as they were.\n");
		return 3;
	}
	printf("RESULT LED_ON=%d FILTER_DAY=%d\n", l, !p);
	printf("Infrared light makes the picture %.0f times brighter.\n", seen[l][p] / (seen[!l][p] > 0.1 ? seen[!l][p] : 0.1));
	return 0;
}

/*
 * The camera hangs its bus until it loses power, and its driver can't stop it properly
 * without the bus. So this reloads the driver and starts the stream again.
 */
static void recover(struct night *n)
{
	static time_t last;
	struct timespec t;

	jammed = 0;
	clock_gettime(CLOCK_MONOTONIC, &t);
	if (last && t.tv_sec - last < 600)
		return;
	last = t.tv_sec;
	printf("the camera hangs, restarting it\n");
	if (system(RECOVER))
		fprintf(stderr, "PROBLEM: the camera did not come back. Please restart the board\n");
	night_set(n, n->is_night);
}

static int setting(const char *name, int normal)
{
	const char *s = getenv(name);

	return s && *s ? atoi(s) != 0 : normal;
}

int main(int argc, char **argv)
{
	static const struct night_hw hw = { light, leds, filter, picture, pause_for, say };
	struct night n = { .hw = &hw, .dark = 55 };
	struct sigaction sa = { .sa_handler = on_signal };
	const char *mode = argc == 2 ? argv[1] : "", *s;
	int ret = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (!strcmp(mode, "light")) {
		struct reading r;
		double l = measure(&r);

		if (l < 0) {
			fprintf(stderr, "The camera is off\n");
			return 1;
		}
		printf("%.1f, brightness %ld of 255, exposure %ld lines, gain %.1f, %s\n", l,
		       r.average, r.lines, r.gain / 16.0, r.fixed ? "fixed" : "automatic");
		return 0;
	}
	if (strcmp(mode, "auto") && strcmp(mode, "day") && strcmp(mode, "night") && strcmp(mode, "test")) {
		fprintf(stderr, "usage: %s auto|day|night|light|test\n", argv[0]);
		return 2;
	}
	led_on = setting("LED_ON", led_on);
	filter_day = setting("FILTER_DAY", filter_day);
	s = getenv("NIGHT_BELOW");
	if (s && atof(s) > 0)
		n.dark = atof(s);
	s = getenv("NIGHT_FPS");
	if (s && atof(s) >= 1)
		night_fps = atof(s);
	s = getenv("FILTER_GPIO");
	gpio = open_filter(s && *s ? s : "1c20800.pinctrl:45");
	if (gpio < 0) {
		fprintf(stderr, "PROBLEM: no access to the infrared filter: %s\n", strerror(errno));
		return 1;
	}
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);

	if (!strcmp(mode, "test")) {
		ret = test();
	} else {
		night_set(&n, !strcmp(mode, "night"));
		printf("%s, now %s\n", mode, n.is_night ? "night" : "day");
		while (!stopped) {
			pause_for(NIGHT_STEP);
			if (stopped)
				break;
			if (!strcmp(mode, "auto"))
				night_step(&n);
			else
				light();
			if (jammed >= 3 && !stopped)
				recover(&n);
		}
	}
	/* Leave the camera as it was without this program */
	night_set(&n, 0);
	return ret;
}
