// SPDX-License-Identifier: GPL-2.0
/*
 * Keeps the PineCube's hardware watchdog from firing while the board is healthy.
 * If the kernel freezes, or nothing can be read from the SD card any more, this
 * stops, and the chip resets the board 16 seconds later.
 *
 * systemd can do this too (RuntimeWatchdogSec), but it pauses during every
 * "systemctl daemon-reload". On a slow board that can take longer than the
 * watchdog waits, which would reset a healthy system.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/watchdog.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#ifndef DEVICE			/* "make check" replaces these */
#define DEVICE "/dev/watchdog0"
#define CARD_SECONDS 20		/* between two reads */
#define CARD_LIMIT 180		/* without a good read, the card counts as gone */
#endif
#define PING_SECONDS 4

static atomic_uint last_read;	/* 0: the card was never read, so don't judge it */
static volatile sig_atomic_t stopped;
static const char *card;

static unsigned int now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec;
}

static void stop(int sig)
{
	(void)sig;
	stopped = 1;
}

/* A read that hangs only blocks this thread. */
static void *read_card(void *unused)
{
	static char buf[4096] __attribute__((aligned(4096)));

	(void)unused;
	for (;; sleep(CARD_SECONDS)) {
		int fd = open(card, O_RDONLY | O_DIRECT | O_CLOEXEC);

		if (fd < 0)
			continue;
		if (pread(fd, buf, sizeof(buf), 0) == sizeof(buf))
			last_read = now();
		close(fd);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	struct sigaction sa = { .sa_handler = stop };
	struct sched_param rt = { .sched_priority = 1 };
	int fd, seconds = 16;
	pthread_attr_t attr;
	pthread_t t;

	if (argc != 2) {
		fprintf(stderr, "usage: %s /dev/mmcblk0\n", argv[0]);
		return 2;
	}
	card = argv[1];
	setvbuf(stdout, NULL, _IOLBF, 0);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);

	/* Without the card there is nothing to load this program's pages from. */
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, 32768);
	if (pthread_create(&t, &attr, read_card, NULL)) {
		fprintf(stderr, "FAILED: start the card check\n");
		return 1;
	}
	if (mlockall(MCL_CURRENT))
		perror("note: could not lock the memory");
	if (sched_setscheduler(0, SCHED_FIFO, &rt))
		perror("note: could not raise the priority");

	fd = open(DEVICE, O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		perror("FAILED: open the watchdog");
		return 1;
	}
	if (ioctl(fd, WDIOC_SETTIMEOUT, &seconds))
		perror("note: could not set the time");
	ioctl(fd, WDIOC_GETTIMEOUT, &seconds);
	printf("watching: the board restarts %d seconds after a freeze\n", seconds);

	while (!stopped) {
		unsigned int good = last_read;

		if (good && now() - good > CARD_LIMIT) {
			printf("the SD card stopped answering, restarting the board\n");
			for (;;)
				pause();
		}
		ioctl(fd, WDIOC_KEEPALIVE, 0);
		sleep(PING_SECONDS);
	}
	/* The letter V tells the driver to switch the watchdog off. */
	if (write(fd, "V", 1) != 1)
		perror("could not switch the watchdog off");
	close(fd);
	printf("switched off\n");
	return 0;
}
