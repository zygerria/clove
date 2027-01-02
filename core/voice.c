#define _GNU_SOURCE
#include <errno.h>
#include <openssl/rand.h>
#include <opus.h>
#include <poll.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "call.h"
#include "file.h"
#include "omemo.h"
#include "store.h"
#include "voice.h"

enum { RATE = 48000, FRAME = RATE / 50, SPEED = 32000, PACKET = 400, GROUP = 50, SHOWN = 10,
	BEHIND = 100, MOST = 600, LEAST = 500, HUSH = 300 };
enum { IDLE, RECORDING, ENDING, KEPT, WAITING, SENDING };

static int state, then, open, wire = -1, film = -1, level;
static long seconds;
static pid_t worker;
static char to[256], name[64], news[256];
static size_t pending;

static int line;
static uint32_t serial, number;
static unsigned char laces[255], body[(GROUP + 1) * PACKET];
static size_t laced, filled;

static void
quit(const char *why)
{
	dprintf(line, "-%s\n", why);
	_exit(0);
}

static void
little(unsigned char *out, uint64_t n, int bytes)
{
	for (; bytes--; n >>= 8)
		*out++ = n;
}

static void
page(int flags, uint64_t at)
{
	static unsigned char p[27 + sizeof laces + sizeof body];
	size_t len = 27 + laced + filled, i;
	uint32_t sum = 0;
	ssize_t n;
	int k;

	memcpy(p, "OggS", 5);
	p[5] = flags;
	little(p + 6, at, 8);
	little(p + 14, serial, 4);
	little(p + 18, number++, 4);
	little(p + 22, 0, 4);
	p[26] = laced;
	memcpy(p + 27, laces, laced);
	memcpy(p + 27 + laced, body, filled);
	for (i = 0; i < len; i++) {
		sum ^= (uint32_t)p[i] << 24;
		for (k = 0; k < 8; k++)
			sum = sum << 1 ^ (sum >> 31 ? 0x04c11db7 : 0);
	}
	little(p + 22, sum, 4);
	for (i = 0; i < len; i += n)
		if ((n = write(film, p + i, len - i)) <= 0)
			quit("no memory for the recording");
	laced = filled = 0;
}

static void
packet(const void *data, size_t len)
{
	memcpy(body + filled, data, len);
	filled += len;
	for (; len >= 255; len -= 255)
		laces[laced++] = 255;
	laces[laced++] = len;
}

static void
start(int skip)
{
	unsigned char s[20] = "OpusHead\1\1";

	little(s + 10, skip, 2);
	little(s + 12, RATE, 4);
	little(s + 16, 0, 3);
	packet(s, 19);
	page(2, 0);
	packet("OpusTags\4\0\0\0opus\0\0\0", 20);
	page(0, 0);
}

static pa_simple *
microphone(void)
{
	static const pa_sample_spec spec = { PA_SAMPLE_S16NE, RATE, 1 };
	static const pa_buffer_attr attr = { (uint32_t)-1, (uint32_t)-1, (uint32_t)-1, (uint32_t)-1,
		FRAME * 2 };
	const char *dev = store_text("microphone");
	char why[128];
	pa_simple *s;
	int e;

	s = pa_simple_new(NULL, "clove", PA_STREAM_RECORD, *dev ? dev : NULL, "voice message", &spec,
	    NULL, &attr, &e);
	if (!s && *dev) {
		dprintf(line, "!the microphone you chose can't be used, taking the default\n");
		s = pa_simple_new(NULL, "clove", PA_STREAM_RECORD, NULL, "voice message", &spec, NULL,
		    &attr, &e);
	}
	if (!s) {
		snprintf(why, sizeof why, "no microphone: %s", pa_strerror(e));
		quit(why);
	}
	return s;
}

static int
loud(int peak)
{
	int n = 0;

	for (; peak > HUSH; peak /= 2)
		n++;
	return n;
}

static void
record(void)
{
	OpusEncoder *enc = opus_encoder_create(RATE, 1, OPUS_APPLICATION_VOIP, NULL);
	opus_int16 pcm[FRAME];
	unsigned char out[PACKET];
	struct pollfd p = { line, POLLIN, 0 };
	pa_simple *in;
	pa_usec_t behind;
	opus_int32 skip;
	long n = 0, end = MOST * 50L;
	int i, len, peak = 0, done = 0, whole = 0;
	char c;

	if (!enc || opus_encoder_ctl(enc, OPUS_SET_BITRATE(SPEED)) != OPUS_OK ||
	    opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE)) != OPUS_OK ||
	    opus_encoder_ctl(enc, OPUS_GET_LOOKAHEAD(&skip)) != OPUS_OK ||
	    RAND_bytes((unsigned char *)&serial, sizeof serial) != 1)
		quit("no sound encoder");
	in = microphone();
	start(skip);
	while (!done) {
		if (poll(&p, 1, 0) > 0) {
			if (read(line, &c, 1) != 1)
				_exit(0);
			whole = 1;
			behind = pa_simple_get_latency(in, NULL);
			behind = behind == (pa_usec_t)-1 ? 0 : behind / 20000;
			end = n + (behind < BEHIND ? (long)behind : BEHIND);
		}
		if ((done = n >= end || pa_simple_read(in, pcm, sizeof pcm, NULL) < 0))
			memset(pcm, 0, sizeof pcm);
		if ((len = opus_encode(enc, pcm, FRAME, out, sizeof out)) < 1)
			quit("the sound could not be packed");
		packet(out, len);
		if (done)
			break;
		if (!n++)
			dprintf(line, "~0 0\n");
		for (i = 0; i < FRAME; i++)
			if (abs(pcm[i]) > peak)
				peak = abs(pcm[i]);
		if (n % SHOWN == 0) {
			dprintf(line, "~%d %ld\n", loud(peak), n / 50);
			peak = 0;
		}
		if (n % GROUP == 0)
			page(0, (uint64_t)n * FRAME);
	}
	page(4, (uint64_t)n * FRAME + skip);
	dprintf(line, "%c%ld\n", whole ? '=' : '+', n * 20);
	_exit(0);
}

static void
show(void)
{
	ui_voice(to, state == RECORDING ? open ? "recording" : "starting" : state == KEPT ? "kept" : "", seconds, level);
}

static void
hang(void)
{
	if (wire >= 0)
		close(wire);
	wire = -1;
	pending = 0;
	level = open = 0;
	if (worker > 0) {
		kill(worker, SIGKILL);
		waitpid(worker, NULL, 0);
	}
	worker = 0;
}

static void
drop(void)
{
	voice_stop();
	seconds = 0;
	show();
}

static void
keep(void)
{
	state = KEPT;
	show();
	ui_note(to, "your voice message was not sent, it is still here. /record sends it, /record off "
	    "throws it away");
}

void
voice_start(const char *who)
{
	int p[2], fd;

	if (state) {
		ui_note(to, state == SENDING || state == WAITING ? "your last voice message is still on "
		    "its way" : "you have a voice message here already. /record sends it, /record off "
		    "throws it away");
		return;
	}
	if (call_fd() >= 0) {
		ui_note(who, "there is a call, hang up first");
		return;
	}
	if (strlen(who) >= sizeof to)
		return;
	strcpy(to, who);
	if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, p)) {
		ui_note(to, "could not record");
		return;
	}
	film = memfd_create("voice", MFD_CLOEXEC);
	fflush(stdout);
	if (film < 0 || (worker = fork()) < 0) {
		close(p[0]);
		close(p[1]);
		drop();
		ui_note(to, "could not record");
		return;
	}
	if (!worker) {
		for (fd = 3; fd < 1024; fd++)
			if (fd != p[1] && fd != film)
				close(fd);
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		signal(SIGPIPE, SIG_IGN);
		line = p[1];
		record();
	}
	close(p[1]);
	wire = p[0];
	state = RECORDING;
	show();
}

static void
stop(int what)
{
	then = what;
	if (state == RECORDING && write(wire, "s", 1) != 1)
		then = KEPT;
	state = ENDING;
}

const char *
voice_end(int send)
{
	if (state != RECORDING && state != ENDING && state != KEPT) {
		ui_note("", state ? "your voice message is already on its way" : "nothing is being recorded, "
		    "/record in a chat starts it");
		return NULL;
	}
	if (!send) {
		drop();
		ui_note(to, "voice message thrown away");
		return NULL;
	}
	if (state == KEPT)
		state = WAITING;
	else
		stop(WAITING);
	show();
	return to;
}

int
voice_stop(void)
{
	int was = state;

	hang();
	if (film >= 0)
		close(film);
	film = -1;
	state = IDLE;
	return was != IDLE;
}

void
voice_keep(void)
{
	if (state == RECORDING)
		stop(KEPT);
}

int
voice_fd(void)
{
	return wire;
}

static void
finish(int whole, long ms)
{
	long n = (ms + 999) / 1000;

	hang();
	if (ms < LEAST) {
		drop();
		ui_note(to, "too short, nothing was sent");
		return;
	}
	seconds = ms / 1000;
	if (n < 60)
		snprintf(name, sizeof name, "voice-message-%lds.ogg", n);
	else
		snprintf(name, sizeof name, "voice-message-%ldm%02lds.ogg", n / 60, n % 60);
	if (whole && then == WAITING) {
		state = WAITING;
		show();
	} else {
		keep();
	}
}

void
voice_tick(void)
{
	ssize_t got = read(wire, news + pending, sizeof news - 1 - pending);
	char *end;
	long n;

	if (got <= 0) {
		drop();
		ui_note(to, "the recording broke, nothing was sent");
		return;
	}
	news[pending += got] = 0;
	while ((end = strchr(news, '\n'))) {
		*end++ = 0;
		if (*news == '~' && sscanf(news + 1, "%d %ld", &level, &n) == 2) {
			seconds = n;
			open = 1;
			if (state == RECORDING)
				show();
		} else if (*news == '!') {
			ui_note(to, news + 1);
		} else if (*news == '=' || *news == '+') {
			finish(*news == '=', strtol(news + 1, NULL, 10));
			return;
		} else if (*news == '-') {
			drop();
			ui_note(to, news + 1);
			return;
		}
		pending -= end - news;
		memmove(news, end, pending + 1);
	}
}

void
voice_flush(void)
{
	if ((state != WAITING && state != SENDING) || file_busy())
		return;
	if (state == SENDING && file_done()) {
		drop();
	} else if (omemo_room(to) == 2) {
		drop();
		ui_note(to, "voice message thrown away, this group is public now");
	} else if (state == WAITING && file_voice(to, film, name)) {
		state = SENDING;
	} else {
		keep();
	}
}
