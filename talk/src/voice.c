// SPDX-License-Identifier: GPL-2.0
#include "voice.h"

#define MS (VOICE_RATE / 1000)
#define QUEUE (600 * MS)	/* the most that waits; older sound is dropped */
#define START (60 * MS)		/* wait for a packet and this much, to ride out an uneven network */
#define START_LATEST 0.2	/* seconds after which less is good enough */
#define HOLD 0.3		/* seconds that a voice goes on after a quiet moment */
#define FREE 1.0		/* seconds of quiet before somebody else can talk */
#define LOUD 180		/* mean square root that counts as a voice: -45 dB */
#define PACKET_MAX 2048		/* go2rtc sends 1024 */
#define PART (20 * MS)

static int16_t queue[QUEUE];
static size_t head, count;
static int playing;
static size_t packet;		/* length of the last one */
static double queued_since;

static int owner = -1;
static double owner_heard;

static struct talker {
	double last, heard;	/* when the last packet came, and the last voice */
	int active;
	int32_t average;	/* times 4096 */
} talkers[VOICE_TALKERS];

static int ulaw(uint8_t v)
{
	int t;

	v = ~v;
	t = (((v & 15) << 3) + 0x84) << (v >> 4 & 7);
	return v & 0x80 ? 0x84 - t : t - 0x84;
}

int voice_alaw(uint8_t v)
{
	int t, segment;

	v ^= 0x55;
	t = (v & 15) << 4;
	segment = v >> 4 & 7;
	t += segment ? 0x108 : 8;
	if (segment > 1)
		t <<= segment - 1;
	return v & 0x80 ? t : -t;
}

static void push(int16_t s)
{
	if (count == QUEUE) {
		head = (head + 1) % QUEUE;
		count--;
	}
	queue[(head + count++) % QUEUE] = s;
}

void voice_packet(int talker, int type, const uint8_t *data, size_t len, double seconds)
{
	struct talker *t;
	int16_t s[PACKET_MAX];
	int64_t sum = 0, loudest = 0;
	size_t i, n = 0;

	if (talker < 0 || talker >= VOICE_TALKERS || !len || len > PACKET_MAX ||
	    (type != VOICE_PCMU && type != VOICE_PCMA))
		return;
	t = &talkers[talker];
	if (seconds - t->last > HOLD)
		t->average = 0;
	t->last = seconds;
	for (i = 0; i < len; i++) {
		int v = type == VOICE_PCMU ? ulaw(data[i]) : voice_alaw(data[i]);

		/* Take out an offset and rumble, which a small speaker can't play. */
		t->average += v * 256 - t->average / 16;
		v -= t->average / 4096;
		s[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
		/* One loud part is enough: a word can start anywhere in a long packet. */
		sum += (int32_t)s[i] * s[i];
		if (++n == PART || i == len - 1) {
			if (sum / (int64_t)n > loudest)
				loudest = sum / n;
			sum = n = 0;
		}
	}
	if (loudest >= LOUD * LOUD) {
		t->heard = seconds;
		t->active = 1;
	} else if (seconds - t->heard > HOLD) {
		t->active = 0;
	}
	if (!t->active)
		return;
	if (owner != talker && owner >= 0 && seconds - owner_heard < FREE)
		return;
	owner = talker;
	owner_heard = seconds;
	packet = len;
	if (!count)
		queued_since = seconds;
	for (i = 0; i < len; i++)
		push(s[i]);
}

int voice_take(int16_t *out, size_t n, double seconds)
{
	size_t i;

	if (!playing && count && (count >= START + packet || seconds - queued_since >= START_LATEST))
		playing = 1;
	for (i = 0; i < n; i++) {
		if (playing && count) {
			out[i] = queue[head];
			head = (head + 1) % QUEUE;
			count--;
		} else {
			out[i] = 0;
		}
	}
	if (!playing)
		return 0;
	if (!count)
		playing = 0;
	return 1;
}

size_t voice_waiting(void)
{
	return count;
}

void voice_forget(int talker)
{
	talkers[talker] = (struct talker){ .active = 0 };
	if (owner == talker)
		owner = -1;
}

void voice_reset(void)
{
	count = head = 0;
	playing = 0;
}
