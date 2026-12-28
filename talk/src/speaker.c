// SPDX-License-Identifier: GPL-2.0
/*
 * Plays on the PineCube's speaker. Talks to the kernel directly, like
 * ../../stream/src/mic.c does for the microphone, because the program is linked
 * statically and only needs a small part of alsa-lib.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>
#include "speaker.h"

#define VOLUME "Line Out Playback Volume"
#define BOOST "Mic1 Boost Volume"
#define STALLED 1.5	/* seconds without progress */

static int pcm = -1;
static long last_waiting;
static double progress;
static int ducked = -1;		/* the microphone's setting from before */

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int fail(const char *what)
{
	fprintf(stderr, "speaker: %s: %s\n", what, strerror(errno));
	speaker_close();
	return -1;
}

static int control_info(int ctl, const char *name, struct snd_ctl_elem_info *info)
{
	memset(info, 0, sizeof(*info));
	info->id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	snprintf((char *)info->id.name, sizeof(info->id.name), "%s", name);
	return ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_INFO, info);
}

static int control(int ctl, const char *name, long *value, int write)
{
	struct snd_ctl_elem_value v = { .id.iface = SNDRV_CTL_ELEM_IFACE_MIXER };
	struct snd_ctl_elem_info info;
	unsigned int i;
	int enumerated;

	if (control_info(ctl, name, &info))
		return -1;
	enumerated = info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED;
	snprintf((char *)v.id.name, sizeof(v.id.name), "%s", name);
	if (!write) {
		if (ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_READ, &v))
			return -1;
		*value = enumerated ? (long)v.value.enumerated.item[0] : v.value.integer.value[0];
		return 0;
	}
	for (i = 0; i < info.count && i < 2; i++) {
		if (enumerated)
			v.value.enumerated.item[i] = *value;
		else
			v.value.integer.value[i] = *value;
	}
	return ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_WRITE, &v) < 0 ? -1 : 0;
}

static void set_control(int ctl, const char *name, long value)
{
	if (control(ctl, name, &value, 1))
		fprintf(stderr, "speaker: could not set %s: %s\n", name, strerror(errno));
}

/* Opens the mixer. *card is looked for if it is -1. */
static int open_control(int *card)
{
	struct snd_ctl_elem_info info;
	char path[32];
	int i, ctl;

	for (i = *card < 0 ? 0 : *card; i < (*card < 0 ? 8 : *card + 1); i++) {
		snprintf(path, sizeof(path), "/dev/snd/controlC%d", i);
		ctl = open(path, O_RDWR | O_CLOEXEC);
		if (ctl < 0)
			continue;
		if (*card >= 0 || !control_info(ctl, VOLUME, &info)) {
			*card = i;
			return ctl;
		}
		close(ctl);
	}
	errno = ENODEV;
	return -1;
}

static void set_param(struct snd_pcm_hw_params *p, int which, unsigned int min, unsigned int max)
{
	struct snd_interval *i = &p->intervals[which - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

	i->min = min;
	i->max = max;
	i->integer = 1;
}

static void set_mask(struct snd_pcm_hw_params *p, int which, unsigned int bit)
{
	struct snd_mask *m = &p->masks[which - SNDRV_PCM_HW_PARAM_FIRST_MASK];

	memset(m, 0, sizeof(*m));
	m->bits[bit / 32] = 1u << bit % 32;
}

int speaker_open(int card, unsigned int rate, unsigned int volume, enum speaker_wiring wiring)
{
	struct snd_pcm_hw_params p = { .rmask = ~0u, .info = ~0u };
	char path[32];
	unsigned int i;
	int ctl = open_control(&card);

	if (ctl < 0)
		return fail("no sound card with a speaker");
	snprintf(path, sizeof(path), "/dev/snd/pcmC%dD0p", card);
	pcm = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
	if (pcm < 0) {
		close(ctl);
		return fail(path);
	}
	set_control(ctl, "DAC Playback Volume", 63);	/* 0 dB */
	set_control(ctl, "DAC Playback Switch", 1);
	set_control(ctl, "Line Out Source Playback Route", wiring);
	/* 31 is 0 dB, and each number below that is 1.5 dB less. */
	set_control(ctl, VOLUME, 31 - 2 * (SPEAKER_MAX_VOLUME - (long)volume));
	set_control(ctl, "Line Out Playback Switch", 1);
	close(ctl);

	for (i = 0; i < sizeof(p.masks) / sizeof(p.masks[0]); i++)
		memset(&p.masks[i], 0xff, sizeof(p.masks[i]));
	for (i = 0; i < sizeof(p.intervals) / sizeof(p.intervals[0]); i++)
		p.intervals[i].max = UINT_MAX;
	set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
	set_mask(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
	set_param(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 1, 1);
	/* The microphone's rate too: they share a clock. */
	set_param(&p, SNDRV_PCM_HW_PARAM_RATE, rate, rate);
	set_param(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, rate / 125 * 4, rate / 125 * 4);
	/* Fits in the buffer that the driver set aside at boot, so no video memory is used. */
	set_param(&p, SNDRV_PCM_HW_PARAM_BUFFER_SIZE, rate / 4, rate / 2);
	if (ioctl(pcm, SNDRV_PCM_IOCTL_HW_PARAMS, &p))
		return fail("set the sound format");
	if (ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE))
		return fail("switch on");
	last_waiting = 0;
	progress = now();
	return 0;
}

long speaker_waiting(void)
{
	snd_pcm_sframes_t delay = 0;

	if (pcm < 0)
		return -1;
	if (ioctl(pcm, SNDRV_PCM_IOCTL_DELAY, &delay)) {
		/* We were too slow, and it ran empty. The next write starts it again. */
		if (errno != EPIPE || ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE))
			return fail("stopped");
		delay = 0;
	}
	if (delay < last_waiting || !delay)
		progress = now();
	last_waiting = delay;
	if (now() - progress > STALLED) {
		errno = ETIMEDOUT;
		return fail("plays nothing");
	}
	return delay < 0 ? 0 : delay;
}

int speaker_write(const int16_t *samples, size_t n)
{
	ssize_t r = write(pcm, samples, n * sizeof(*samples));

	if (r < 0 && errno != EAGAIN && errno != EINTR && errno != EPIPE)
		return fail("play");
	if (r > 0)
		last_waiting += r / (ssize_t)sizeof(*samples);
	return 0;
}

void speaker_close(void)
{
	if (pcm >= 0)
		close(pcm);
	pcm = -1;
}

static const char *state_file(void)
{
	static char path[200];
	const char *dir = getenv("RUNTIME_DIRECTORY");

	if (!dir)
		return NULL;
	snprintf(path, sizeof(path), "%s/microphone", dir);
	return path;
}

static void unduck(int card, long old)
{
	const char *path = state_file();
	int ctl = open_control(&card);
	long value;

	if (ctl < 0)
		return;
	/* If it isn't 0 any more, the stream has started again and set it itself. */
	if (!control(ctl, BOOST, &value, 0) && !value)
		set_control(ctl, BOOST, old);
	close(ctl);
	if (path)
		unlink(path);
}

void speaker_duck(int card, int on)
{
	const char *path = state_file();
	long value;
	FILE *f;
	int ctl;

	if (!on) {
		if (ducked >= 0)
			unduck(card, ducked);
		ducked = -1;
		return;
	}
	if (ducked >= 0)
		return;
	ctl = open_control(&card);
	if (ctl < 0)
		return;
	if (!control(ctl, BOOST, &value, 0) && value > 0) {
		f = path ? fopen(path, "w") : NULL;
		if (f) {
			fprintf(f, "%ld\n", value);
			fclose(f);
		}
		ducked = value;
		value = 0;
		set_control(ctl, BOOST, value);
	}
	close(ctl);
}

void speaker_restore_mic(int card)
{
	const char *path = state_file();
	FILE *f = path ? fopen(path, "r") : NULL;
	long old;

	if (!f)
		return;
	if (fscanf(f, "%ld", &old) == 1 && old > 0 && old <= 7)
		unduck(card, old);
	fclose(f);
}
