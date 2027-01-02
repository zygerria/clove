#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "jitter.h"

enum { STEP = JITTER_STEP, SECOND = 48000, SLOTS = 64, BIG = 1275, LONG = 5760, LEAST = 2 * STEP,
	MOST = 12 * STEP, DRY = 5, WINDOW = 100, CALM = 1500, TOOMUCH = 15 * STEP, GRAIN = 120,
	QUIET = 300 };

struct slot {
	uint32_t at;
	int len, size;
	unsigned char data[BIG];
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct slot slots[SLOTS];
static opus_int16 ready[LONG + STEP];
static uint32_t due, end, source;
static int have, playing, started, dry, calm, count, low, spare, extra, target = LEAST + STEP;
static unsigned long played, lost;

static int
after(uint32_t a, uint32_t b)
{
	return (int32_t)(a - b);
}

static void
restart(void)
{
	int i;

	for (i = 0; i < SLOTS; i++)
		slots[i].size = 0;
	started = playing = dry = extra = count = 0;
}

void
jitter_put(const unsigned char *p, size_t n, uint32_t at, uint32_t who)
{
	int len = n && n <= BIG ? opus_packet_get_nb_samples(p, n, SECOND) : 0, i;
	struct slot *s = NULL;

	if (len <= 0 || len > LONG)
		return;
	pthread_mutex_lock(&lock);
	if (started && (who != source || abs(after(at, end)) > 10 * SECOND))
		restart();
	for (i = 0; i < SLOTS; i++) {
		if (slots[i].size && slots[i].at == at)
			goto out;
		if (!slots[i].size)
			s = &slots[i];
	}
	if (!s || (playing && after(at, due) < 0))
		goto out;
	source = who;
	if (!started || after(at + len, end) > 0)
		end = at + len;
	started = 1;
	s->at = at;
	s->len = len;
	s->size = n;
	memcpy(s->data, p, n);
out:
	pthread_mutex_unlock(&lock);
}

static struct slot *
first(void)
{
	struct slot *s = NULL;
	int i;

	for (i = 0; i < SLOTS; i++) {
		if (slots[i].size && playing && after(slots[i].at, due) < 0)
			slots[i].size = 0;
		if (slots[i].size && (!s || after(slots[i].at, s->at) < 0))
			s = &slots[i];
	}
	return s;
}

static int
quiet(const opus_int16 *pcm, int n)
{
	for (; n--; pcm++)
		if (abs(*pcm) > QUIET)
			return 0;
	return 1;
}

static void
hold(void)
{
	int depth = after(end, due);

	if (depth < low || !count)
		low = depth;
	if (++count == WINDOW) {
		extra = low > target + 2 * STEP ? (low - target) / STEP : 0;
		count = 0;
	}
	if (!calm || depth < spare)
		spare = depth;
	if (++calm == CALM) {
		target -= spare > 2 * STEP && target > LEAST ? STEP : 0;
		calm = 0;
	}
}

static int
fill(OpusDecoder *dec, opus_int16 *pcm)
{
	struct slot *s = first();
	int n = STEP, gap;

	if (!playing) {
		if (!s || after(end, s->at) < target) {
			memset(pcm, 0, STEP * sizeof *pcm);
			return STEP;
		}
		playing = 1;
		due = s->at;
	}
	if (s && after(end, due) > target + TOOMUCH) {
		due = end - target;
		for (; (s = first()) && after(s->at, due) > 0; due = s->at)
			;
	}
	if (!s) {
		if (++dry == DRY) {
			playing = 0;
			target += target < MOST ? STEP : 0;
		}
		calm = 0;
		played++;
		lost++;
		n = opus_decode(dec, NULL, 0, pcm, STEP, 0);
		return n > 0 ? n : STEP;
	}
	dry = 0;
	hold();
	gap = after(s->at, due);
	if (gap >= SECOND || gap % GRAIN)
		gap = 0;
	if (gap) {
		played++;
		lost++;
		n = gap > STEP ? STEP : gap;
		n = gap <= s->len ? opus_decode(dec, s->data, s->size, pcm, gap, 1) :
		    opus_decode(dec, NULL, 0, pcm, n, 0);
		due += n > 0 ? n : gap;
		return n > 0 ? n : 0;
	}
	n = opus_decode(dec, s->data, s->size, pcm, LONG, 0);
	due = s->at + s->len;
	s->size = 0;
	played++;
	if (n > 0 && extra > 0 && quiet(pcm, n)) {
		extra -= (n + STEP - 1) / STEP;
		return 0;
	}
	return n > 0 ? n : 0;
}

void
jitter_get(OpusDecoder *dec, opus_int16 *pcm)
{
	int n;

	pthread_mutex_lock(&lock);
	while (have < STEP) {
		n = fill(dec, ready + have);
		have += n;
	}
	pthread_mutex_unlock(&lock);
	memcpy(pcm, ready, STEP * sizeof *pcm);
	have -= STEP;
	memmove(ready, ready + STEP, have * sizeof *ready);
}

void
jitter_count(unsigned long *all, unsigned long *gone)
{
	pthread_mutex_lock(&lock);
	*all = played;
	*gone = lost;
	pthread_mutex_unlock(&lock);
}
