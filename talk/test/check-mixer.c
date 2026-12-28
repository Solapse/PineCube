// SPDX-License-Identifier: GPL-2.0
/* Checks that speaker.c always puts the microphone back, with a pretended mixer. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>
#include "../src/speaker.h"

static long boost;
static int failed;

#define CHECK(x) do { if (!(x)) { printf("FAILED line %d: %s\n", __LINE__, #x); failed = 1; } } while (0)

int __real_open(const char *path, int flags, ...);
int __wrap_open(const char *path, int flags, ...)
{
	return strncmp(path, "/dev/snd/controlC0", 18) ? -1 : __real_open("/dev/null", flags);
}

int __wrap_ioctl(int fd, unsigned long req, ...)
{
	va_list a;
	void *p;

	(void)fd;
	va_start(a, req);
	p = va_arg(a, void *);
	va_end(a);
	if (req == SNDRV_CTL_IOCTL_ELEM_INFO) {
		((struct snd_ctl_elem_info *)p)->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
		((struct snd_ctl_elem_info *)p)->count = 1;
	} else if (!strcmp((char *)((struct snd_ctl_elem_value *)p)->id.name, "Mic1 Boost Volume")) {
		if (req == SNDRV_CTL_IOCTL_ELEM_READ)
			((struct snd_ctl_elem_value *)p)->value.integer.value[0] = boost;
		else
			boost = ((struct snd_ctl_elem_value *)p)->value.integer.value[0];
	}
	return 0;
}

int main(void)
{
	char dir[] = "/tmp/mixerXXXXXX", file[64];

	setenv("RUNTIME_DIRECTORY", mkdtemp(dir), 1);
	snprintf(file, sizeof(file), "%s/microphone", dir);

	boost = 7;
	speaker_duck(-1, 1);
	speaker_duck(-1, 1);
	CHECK(boost == 0 && !access(file, F_OK));
	speaker_duck(-1, 0);
	speaker_duck(-1, 0);
	CHECK(boost == 7 && access(file, F_OK));

	/* The stream restarts with another volume while somebody talks. */
	speaker_duck(-1, 1);
	boost = 5;
	speaker_duck(-1, 0);
	CHECK(boost == 5 && access(file, F_OK));

	/* Killed while somebody talks: the next start puts it back. */
	speaker_duck(-1, 1);
	CHECK(boost == 0);
	speaker_restore_mic(-1);
	CHECK(boost == 5 && access(file, F_OK));
	speaker_restore_mic(-1);
	CHECK(boost == 5);

	rmdir(dir);
	printf(failed ? "FAILED\n" : "mixer: OK\n");
	return failed;
}
