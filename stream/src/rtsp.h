/* SPDX-License-Identifier: GPL-2.0 */
/* A small RTSP server for one H.264 stream with sound, over TCP or UDP. */
#ifndef RTSP_H
#define RTSP_H

#include <poll.h>
#include <stddef.h>
#include <stdint.h>

#define RTSP_MAX_CLIENTS 4
#define RTSP_MAX_POLL (RTSP_MAX_CLIENTS + 3)
#define RTSP_AUDIO_RATE 8000

/* auth is "user:password", or NULL to let everyone watch. */
int rtsp_open(unsigned int port, const char *auth, unsigned int fps);

/* Fills in at most RTSP_MAX_POLL entries, and returns how many. */
unsigned int rtsp_poll(struct pollfd *p);

/* Handles whatever is waiting on the sockets. Never blocks. */
void rtsp_service(void);

/*
 * Sends one coded picture (Annex B) to everyone who is watching. Returns whether
 * it is a key frame.
 */
int rtsp_frame(const uint8_t *data, size_t len, double seconds);

/* Tells new viewers whether there is sound. There is none until this is called. */
void rtsp_has_audio(int on);

/*
 * Sends G.711 A-law sound, at most 1000 samples. seconds is when the first sample
 * was heard, on the same clock as the pictures.
 */
void rtsp_audio(const uint8_t *data, size_t len, double seconds);

/* True once after somebody starts to watch: they need a key frame. */
int rtsp_wants_key(void);

#endif
