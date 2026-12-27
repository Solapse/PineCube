// SPDX-License-Identifier: GPL-2.0
/*
 * Reads the PineCube's microphone. Talks to the kernel directly, because the
 * programs are linked statically and only need a small part of alsa-lib.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sound/asound.h>
#include "mic.h"

#define SWITCH "Mic1 Capture Switch"

static int pcm = -1;
static unsigned int mic_rate;

static int fail(const char *what)
{
	fprintf(stderr, "microphone: %s: %s\n", what, strerror(errno));
	mic_close();
	return -1;
}

static int has_control(int ctl, const char *name)
{
	struct snd_ctl_elem_info info = { .id.iface = SNDRV_CTL_ELEM_IFACE_MIXER };

	snprintf((char *)info.id.name, sizeof(info.id.name), "%s", name);
	return !ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_INFO, &info);
}

static void set_control(int ctl, const char *name, long value)
{
	struct snd_ctl_elem_info info = { .id.iface = SNDRV_CTL_ELEM_IFACE_MIXER };
	struct snd_ctl_elem_value v = { .id.iface = SNDRV_CTL_ELEM_IFACE_MIXER };
	unsigned int i;

	snprintf((char *)info.id.name, sizeof(info.id.name), "%s", name);
	snprintf((char *)v.id.name, sizeof(v.id.name), "%s", name);
	if (!ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_INFO, &info)) {
		for (i = 0; i < info.count && i < 2; i++)
			v.value.integer.value[i] = value;
		if (ioctl(ctl, SNDRV_CTL_IOCTL_ELEM_WRITE, &v) >= 0)
			return;
	}
	fprintf(stderr, "microphone: could not set %s: %s\n", name, strerror(errno));
}

static int open_control(int card)
{
	char path[32];

	snprintf(path, sizeof(path), "/dev/snd/controlC%d", card);
	return open(path, O_RDWR | O_CLOEXEC);
}

static void set_param(struct snd_pcm_hw_params *p, int which, unsigned int value)
{
	struct snd_interval *i = &p->intervals[which - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

	i->min = i->max = value;
	i->integer = 1;
}

static void set_mask(struct snd_pcm_hw_params *p, int which, unsigned int bit)
{
	struct snd_mask *m = &p->masks[which - SNDRV_PCM_HW_PARAM_FIRST_MASK];

	memset(m, 0, sizeof(*m));
	m->bits[bit / 32] = 1u << bit % 32;
}

int mic_open(int card, unsigned int rate, unsigned int boost)
{
	struct snd_pcm_hw_params p = { .rmask = ~0u, .info = ~0u };
	struct snd_interval *buffer;
	char path[32];
	unsigned int i;
	int ctl = -1;

	if (card < 0) {
		for (card = 0; card < 8; card++) {
			ctl = open_control(card);
			if (ctl >= 0 && has_control(ctl, SWITCH))
				break;
			if (ctl >= 0)
				close(ctl);
			ctl = -1;
		}
		if (ctl < 0) {
			errno = ENODEV;
			return fail("no sound card with a microphone");
		}
	} else {
		ctl = open_control(card);
		if (ctl < 0)
			return fail("open the sound card");
	}
	if (has_control(ctl, SWITCH)) {
		set_control(ctl, SWITCH, 1);
		set_control(ctl, "Mic1 Boost Volume", boost);
		set_control(ctl, "ADC Gain Capture Volume", 3);	/* 0 dB */
	}
	close(ctl);

	snprintf(path, sizeof(path), "/dev/snd/pcmC%dD0c", card);
	pcm = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (pcm < 0)
		return fail(path);

	for (i = 0; i < sizeof(p.masks) / sizeof(p.masks[0]); i++)
		memset(&p.masks[i], 0xff, sizeof(p.masks[i]));
	for (i = 0; i < sizeof(p.intervals) / sizeof(p.intervals[0]); i++)
		p.intervals[i].max = UINT_MAX;
	set_mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	set_mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
	set_mask(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
	set_param(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 1);
	set_param(&p, SNDRV_PCM_HW_PARAM_RATE, rate);
	/* A 32 ms block at a time, and half a second to a second before sound is lost */
	set_param(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, rate / 125 * 4);
	buffer = &p.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
	buffer->min = rate / 2;
	buffer->max = rate;
	if (ioctl(pcm, SNDRV_PCM_IOCTL_HW_PARAMS, &p))
		return fail("set the sound format");
	mic_rate = rate;
	if (ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE) || ioctl(pcm, SNDRV_PCM_IOCTL_START))
		return fail("start recording");
	return pcm;
}

int mic_read(int16_t *samples, size_t max, double *when, int *lost)
{
	struct timespec t;
	snd_pcm_sframes_t delay = 0;
	ssize_t n;
	int err;

	*lost = 0;
	if (pcm < 0)
		return -1;
	err = ioctl(pcm, SNDRV_PCM_IOCTL_DELAY, &delay);
	clock_gettime(CLOCK_MONOTONIC, &t);
	n = err ? -1 : read(pcm, samples, max * sizeof(*samples));
	if (n < 0) {
		if (errno == EAGAIN || errno == EINTR)
			return 0;
		/* We were too slow, and the sound buffer ran over: start again. */
		if (errno == EPIPE && !ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE) &&
		    !ioctl(pcm, SNDRV_PCM_IOCTL_START)) {
			*lost = 1;
			return 0;
		}
		return fail("recording stopped");
	}
	*when = t.tv_sec + t.tv_nsec / 1e9 - (double)delay / mic_rate;
	return n / sizeof(*samples);
}

void mic_close(void)
{
	if (pcm >= 0)
		close(pcm);
	pcm = -1;
}
