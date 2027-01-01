#include <errno.h>
#include <poll.h>
#include <pulse/pulseaudio.h>
#include <pulse/simple.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "sound.h"

enum { RATE = 48000, BOTH = 2, FRAME = RATE / 50 * BOTH, HELD = 10 * FRAME, FIRST = 2 * FRAME, TAPS = 16,
	WAIT = 3000 };

struct tap {
	pa_stream *s;
	uint32_t number;
	int16_t held[HELD];
	size_t n;
	int going, seen;
};

static const pa_sample_spec spec = { PA_SAMPLE_S16NE, RATE, BOTH };
static struct tap taps[TAPS];
static const char *wanted;
static pa_context *context;
static int asking, stale;

static long long
clock_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static const char *
owner(const pa_sink_input_info *i)
{
	const char *name = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME);

	return name && *name && strcmp(name, "clove") ? name : NULL;
}

static void
heard(pa_stream *s, size_t bytes, void *which)
{
	struct tap *t = which;
	const void *data;
	size_t n;

	(void)bytes;
	while (pa_stream_readable_size(s) > 0) {
		if (pa_stream_peek(s, &data, &n) < 0 || !n)
			return;
		n /= sizeof *t->held;
		if (n > HELD) {
			data = data ? (const int16_t *)data + (n - HELD) : NULL;
			n = HELD;
		}
		if (t->n + n > HELD) {
			memmove(t->held, t->held + (t->n + n - HELD), (HELD - n) * sizeof *t->held);
			t->n = HELD - n;
		}
		if (data)
			memcpy(t->held + t->n, data, n * sizeof *t->held);
		else
			memset(t->held + t->n, 0, n * sizeof *t->held);
		t->n += n;
		(void)pa_stream_drop(s);
	}
}

static void
drop(struct tap *t)
{
	if (t->s) {
		pa_stream_set_read_callback(t->s, NULL, NULL);
		(void)pa_stream_disconnect(t->s);
		pa_stream_unref(t->s);
	}
	t->s = NULL;
	t->n = t->going = 0;
}

static void
attach(uint32_t number)
{
	pa_buffer_attr attr = { (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, FRAME * sizeof(int16_t) };
	int i, spare = -1;

	for (i = 0; i < TAPS; i++) {
		if (taps[i].s && taps[i].number == number) {
			taps[i].seen = 1;
			return;
		}
		if (!taps[i].s)
			spare = i;
	}
	if (spare < 0 || !(taps[spare].s = pa_stream_new(context, "shown with the screen", &spec, NULL)))
		return;
	taps[spare].number = number;
	taps[spare].seen = 1;
	pa_stream_set_read_callback(taps[spare].s, heard, &taps[spare]);
	if (pa_stream_set_monitor_stream(taps[spare].s, number) < 0 ||
	    pa_stream_connect_record(taps[spare].s, NULL, &attr, PA_STREAM_ADJUST_LATENCY) < 0)
		drop(&taps[spare]);
}

static void
playing(pa_context *c, const pa_sink_input_info *i, int end, void *data)
{
	const char *name;
	int n;

	(void)c;
	(void)data;
	if (!end) {
		if ((name = owner(i)) && (!strcmp(wanted, "*") || !strcmp(wanted, name)))
			attach(i->index);
		return;
	}
	asking = 0;
	for (n = 0; n < TAPS; n++) {
		if (taps[n].s && !taps[n].seen)
			drop(&taps[n]);
		taps[n].seen = 0;
	}
}

static void
changed(pa_context *c, pa_subscription_event_type_t what, uint32_t number, void *data)
{
	(void)c;
	(void)what;
	(void)number;
	(void)data;
	stale = 1;
}

static int
ready(pa_mainloop *m, long long end)
{
	while (PA_CONTEXT_IS_GOOD(pa_context_get_state(context)) && clock_ms() < end) {
		if (pa_context_get_state(context) == PA_CONTEXT_READY)
			return 1;
		if (pa_mainloop_prepare(m, 100000) < 0 || pa_mainloop_poll(m) < 0 || pa_mainloop_dispatch(m) < 0)
			return 0;
	}
	return 0;
}

static pa_mainloop *
join(void)
{
	pa_mainloop *m = pa_mainloop_new();

	if (!m || !(context = pa_context_new(pa_mainloop_get_api(m), "clove")) ||
	    pa_context_connect(context, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0 || !ready(m, clock_ms() + WAIT))
		return NULL;
	return m;
}

static void
mix(int16_t *out)
{
	int32_t sum;
	int i, k;

	for (i = 0; i < TAPS; i++)
		if (taps[i].n >= FIRST)
			taps[i].going = 1;
		else if (taps[i].n < FRAME)
			taps[i].going = 0;
	for (k = 0; k < FRAME; k++) {
		for (sum = i = 0; i < TAPS; i++)
			if (taps[i].going)
				sum += taps[i].held[k];
		out[k] = sum > INT16_MAX ? INT16_MAX : sum < INT16_MIN ? INT16_MIN : sum;
	}
	for (i = 0; i < TAPS; i++)
		if (taps[i].going) {
			taps[i].n -= FRAME;
			memmove(taps[i].held, taps[i].held + FRAME, taps[i].n * sizeof *taps[i].held);
		}
}

void
sound_tap(int out, const char *name)
{
	int16_t pcm[FRAME];
	pa_mainloop *m = join();
	pa_operation *o;
	long long due;

	wanted = name;
	if (!m)
		return;
	pa_context_set_subscribe_callback(context, changed, NULL);
	if ((o = pa_context_subscribe(context, PA_SUBSCRIPTION_MASK_SINK_INPUT, NULL, NULL)))
		pa_operation_unref(o);
	stale = 1;
	for (due = clock_ms() + 20;;) {
		if (stale && !asking && (o = pa_context_get_sink_input_info_list(context, playing, NULL))) {
			pa_operation_unref(o);
			asking = 1;
			stale = 0;
		}
		if (pa_mainloop_prepare(m, due > clock_ms() ? (due - clock_ms()) * 1000 : 0) < 0 ||
		    pa_mainloop_poll(m) < 0 || pa_mainloop_dispatch(m) < 0 ||
		    !PA_CONTEXT_IS_GOOD(pa_context_get_state(context)))
			return;
		for (; clock_ms() >= due; due += 20) {
			mix(pcm);
			if (write(out, pcm, sizeof pcm) < 0 && errno != EAGAIN && errno != EINTR)
				return;
		}
	}
}

void
sound_play(int in, int slow)
{
	uint32_t held = (slow ? 25 : 4) * FRAME * sizeof(int16_t);
	pa_buffer_attr attr = { (uint32_t)-1, held, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1 };
	int16_t pcm[FRAME];
	size_t n;
	ssize_t r;
	pa_simple *s = pa_simple_new(NULL, "clove", PA_STREAM_PLAYBACK, NULL, "sound of a shown screen",
	    &spec, NULL, &attr, NULL);

	if (!s)
		return;
	for (;;) {
		for (n = 0; n < sizeof pcm; n += r)
			if ((r = read(in, (char *)pcm + n, sizeof pcm - n)) <= 0)
				return;
		if (pa_simple_write(s, pcm, sizeof pcm, NULL) < 0)
			return;
	}
}

static void
named(pa_context *c, const pa_sink_input_info *i, int end, void *data)
{
	const char *name = end ? NULL : owner(i);

	(void)c;
	if (end)
		*(int *)data = 0;
	else if (name && !strchr(name, '\n'))
		printf("%s\n", name);
}

int
sound_list(char *out, size_t size)
{
	struct pollfd f = { .events = POLLIN };
	pa_mainloop *m;
	pa_operation *o;
	size_t n = 0;
	ssize_t r;
	pid_t pid;
	int p[2], left = 1, status = 0;
	long long end = clock_ms() + WAIT;

	*out = 0;
	if (pipe(p))
		return 0;
	fflush(stdout);
	if ((pid = fork()) < 0) {
		close(p[0]);
		close(p[1]);
		return 0;
	}
	if (!pid) {
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (dup2(p[1], 1) != 1 || !(m = join()) ||
		    !(o = pa_context_get_sink_input_info_list(context, named, &left)))
			_exit(1);
		pa_operation_unref(o);
		while (left && clock_ms() < end)
			if (pa_mainloop_prepare(m, 100000) < 0 || pa_mainloop_poll(m) < 0 || pa_mainloop_dispatch(m) < 0)
				_exit(1);
		_exit(fflush(stdout) || left);
	}
	close(p[1]);
	f.fd = p[0];
	while (n < size - 1 && clock_ms() < end + 500 && poll(&f, 1, 100) >= 0) {
		if (!f.revents)
			continue;
		if ((r = read(p[0], out + n, size - 1 - n)) <= 0)
			break;
		n += r;
	}
	close(p[0]);
	kill(pid, SIGKILL);
	out[n] = 0;
	return waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status);
}
