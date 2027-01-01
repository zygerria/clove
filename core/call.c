#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <opus.h>
#include <poll.h>
#include <pthread.h>
#include <pulse/pulseaudio.h>
#include <pulse/simple.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "call.h"
#include "net.h"
#include "omemo.h"
#include "share.h"
#include "store.h"

#define NS "urn:clove:call:0"

enum { KEY = 32, TAG = 16, RATE = 48000, FRAME = RATE * 60 / 1000, MAXDATA = 400,
	SLOTS = 128, SPARE = 5, CLOSE = 2, BEHIND = 10, WINDOW = 100, HUSH = 300, SILENCE = 45, RING = 90, SETUP = 180, PUNCH = 20,
	LINES = 4, ONE = 700, ADDRESS = LINES * ONE };
enum { NOTHING, START, ANSWER };
enum { IDLE, CALLING, RINGING, ANSWERED, TALKING };

struct slot {
	uint32_t seq;
	int len;
	unsigned char data[MAXDATA];
};

static struct slot slots[SLOTS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t next, high, sent;
static int started, playing, begun, line, net[LINES], headlen[LINES];
static unsigned long played, lost;
static volatile int hush, deaf, spoken, heard;
static unsigned char sendkey[KEY], recvkey[KEY];
static char head[LINES][ONE + 64], name[LINES][64], own[LINES][ONE];
static struct sockaddr_in to[LINES];
static int direct, lines = LINES, spare = SPARE;
static uint32_t latest;

static char peer[256], id[33], address[ADDRESS], theirs[ADDRESS];
static unsigned char mykey[KEY], theirkey[KEY];
static int state, wire = -1;
static size_t waiting;
static int asking, live, muted, silenced, you, them, bad;
static unsigned long was, missing;
static char wanted[256];
static unsigned long partner;
static time_t since;
static pid_t worker;

void
hex(char *out, const unsigned char *in, size_t n)
{
	for (; n--; in++, out += 2)
		sprintf(out, "%02x", *in);
}

int
unhex(unsigned char *out, const char *s, size_t n)
{
	unsigned c;

	if (strlen(s) != 2 * n || s[strspn(s, "0123456789abcdef")])
		return 0;
	for (; n--; s += 2, out++) {
		sscanf(s, "%2x", &c);
		*out = c;
	}
	return 1;
}

static int
plain(const char *s)
{
	size_t n = strlen(s);

	return n > 0 && n < ADDRESS && !s[strspn(s, "abcdefghijklmnopqrstuvwxyz"
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-~=,.:")];
}

static void
quit(const char *why)
{
	dprintf(line, "-%s\n", why);
	_exit(0);
}

static int
scramble(int seal, const unsigned char *key, uint32_t seq, const unsigned char *in,
    int len, unsigned char *out, unsigned char *tag)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	unsigned char iv[12] = { 0 };
	int n, ok;

	iv[8] = seq >> 24, iv[9] = seq >> 16, iv[10] = seq >> 8, iv[11] = seq;
	ok = c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, iv, seal) == 1 &&
	    EVP_CipherUpdate(c, out, &n, in, len) == 1 &&
	    (seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, tag) == 1) &&
	    EVP_CipherFinal_ex(c, out + n, &n) == 1 &&
	    (!seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, tag) == 1);
	EVP_CIPHER_CTX_free(c);
	return ok;
}

static void
transmit(const unsigned char *data, int len)
{
	unsigned char p[sizeof *head + 4 + MAXDATA + TAG], q[4 + MAXDATA + TAG];
	struct sockaddr_in out[LINES];
	uint32_t seq = ++sent;
	int i;

	q[0] = seq >> 24, q[1] = seq >> 16, q[2] = seq >> 8, q[3] = seq;
	if (!scramble(1, sendkey, seq, data, len, q + 4, q + 4 + len))
		return;
	pthread_mutex_lock(&lock);
	memcpy(out, to, sizeof out);
	pthread_mutex_unlock(&lock);
	for (i = 0; i < lines; i++) {
		memcpy(p, head[i], headlen[i]);
		memcpy(p + headlen[i], q, 4 + len + TAG);
		sendto(net[i], p, headlen[i] + 4 + len + TAG, 0,
		    (struct sockaddr *)&out[i], sizeof out[i]);
	}
}

static int
receive(int from)
{
	unsigned char p[4 + MAXDATA + TAG + 1], data[MAXDATA];
	struct sockaddr_in src;
	socklen_t size = sizeof src;
	ssize_t n = recvfrom(from, p, sizeof p, 0, (struct sockaddr *)&src, &size);
	struct slot *s;
	uint32_t seq;
	int len = n - 4 - TAG;

	if (len < 0 || len > MAXDATA)
		return 0;
	seq = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
	if (!scramble(0, recvkey, seq, p + 4, len, data, p + 4 + len))
		return 0;
	pthread_mutex_lock(&lock);
	if (direct && seq > latest) {
		latest = seq;
		to[0] = src;
	}
	if (!len) {
		pthread_mutex_unlock(&lock);
		return 1;
	}
	if (!started) {
		started = 1;
		next = high = seq;
	}
	if ((int32_t)(seq - next) >= 0) {
		if (seq - next >= SLOTS) {
			next = seq - spare;
			high = seq;
		}
		if ((int32_t)(seq - high) > 0)
			high = seq;
		s = &slots[seq % SLOTS];
		s->seq = seq;
		s->len = len;
		memcpy(s->data, data, len);
	}
	pthread_mutex_unlock(&lock);
	return 1;
}

static struct slot *
held(uint32_t seq)
{
	struct slot *s = &slots[seq % SLOTS];

	return s->len && s->seq == seq ? s : NULL;
}

static int
quiet(const opus_int16 *pcm)
{
	int i;

	for (i = 0; i < FRAME; i++)
		if (abs(pcm[i]) > HUSH)
			return 0;
	return 1;
}

static int
decode(OpusDecoder *dec, opus_int16 *pcm, int depth)
{
	struct slot *s = held(next), *after = held(next + 1);
	int n;

	if (s) {
		n = opus_decode(dec, s->data, s->len, pcm, FRAME, 0);
		s->len = 0;
	} else {
		n = opus_decode(dec, after ? after->data : NULL, after ? after->len : 0,
		    pcm, FRAME, after != NULL);
	}
	if (n < 0)
		memset(pcm, 0, FRAME * sizeof *pcm);
	if (!s && depth <= 0)
		return 0;
	next++;
	played++;
	lost += !s;
	return 1;
}

static void
frame(OpusDecoder *dec, opus_int16 *pcm)
{
	static int low = SLOTS, count, extra, dry;
	int depth;

	memset(pcm, 0, FRAME * sizeof *pcm);
	pthread_mutex_lock(&lock);
	depth = started ? (int32_t)(high - next) + 1 : 0;
	if (!playing && depth > spare)
		for (; depth > 0 && (!held(next) || (!played && depth > spare + 1)); depth--)
			next++;
	if (!playing && depth <= spare) {
		pthread_mutex_unlock(&lock);
		return;
	}
	playing = 1;
	for (; depth > BEHIND && !held(next); depth--, next++, played++)
		lost++;
	if (depth < low)
		low = depth;
	if (++count == WINDOW) {
		extra = low - spare - 1;
		if (extra > BEHIND) {
			next += extra;
			depth -= extra;
			extra = 0;
		}
		low = SLOTS;
		count = 0;
	}
	dry = decode(dec, pcm, depth) ? 0 : dry + 1;
	if (extra > 0 && depth > spare + 1 && quiet(pcm)) {
		decode(dec, pcm, depth - 1);
		extra--;
	}
	if (dry == spare) {
		playing = dry = extra = count = 0;
		low = SLOTS;
	}
	pthread_mutex_unlock(&lock);
}

static void
loud(volatile int *peak, const opus_int16 *pcm)
{
	int i, most = *peak;

	for (i = 0; i < FRAME; i++)
		if (abs(pcm[i]) > most)
			most = abs(pcm[i]);
	*peak = most;
}

static int
level(volatile int *peak)
{
	int n = 0, left = *peak;

	*peak = 0;
	for (; left > HUSH; left /= 2)
		n++;
	return n;
}

static pa_simple *
sound(pa_stream_direction_t way, const char *what)
{
	pa_sample_spec spec = { PA_SAMPLE_S16NE, RATE, 1 };
	pa_buffer_attr attr = { (uint32_t)-1, FRAME * 2 * 2, (uint32_t)-1, (uint32_t)-1,
		FRAME * 2 };
	const char *kind = way == PA_STREAM_RECORD ? "microphone" : "speakers",
	    *dev = store_text(kind);
	pa_simple *s;
	char why[100];
	int e;

	s = pa_simple_new(NULL, "clove", way, *dev ? dev : NULL, what, &spec, NULL,
	    &attr, &e);
	if (!s && *dev) {
		dprintf(line, "!the %s you chose can't be used, taking the default\n",
		    kind);
		s = pa_simple_new(NULL, "clove", way, NULL, what, &spec, NULL, &attr, &e);
	}
	if (!s) {
		snprintf(why, sizeof why, "no %s: %s", kind, pa_strerror(e));
		quit(why);
	}
	return s;
}

static void *
talk(void *arg)
{
	pa_simple *in = sound(PA_STREAM_RECORD, "call, microphone");
	unsigned char data[MAXDATA];
	opus_int16 pcm[FRAME];
	OpusEncoder *enc = opus_encoder_create(RATE, 1, OPUS_APPLICATION_AUDIO, NULL);
	int n;

	if (!enc)
		quit("no sound encoder");
	opus_encoder_ctl(enc, OPUS_SET_BITRATE(48000));
	opus_encoder_ctl(enc, OPUS_SET_VBR(0));
	opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
	opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
	while (pa_simple_read(in, pcm, sizeof pcm, NULL) >= 0) {
		if (hush)
			memset(pcm, 0, sizeof pcm);
		loud(&spoken, pcm);
		if ((n = opus_encode(enc, pcm, FRAME, data, sizeof data)) > 0)
			transmit(data, n);
	}
	quit("the microphone stopped");
	return arg;
}

static void *
listen_in(void *arg)
{
	pa_simple *out = sound(PA_STREAM_PLAYBACK, "call");
	OpusDecoder *dec = opus_decoder_create(RATE, 1, NULL);
	opus_int16 pcm[FRAME];

	if (!dec)
		quit("no sound decoder");
	do {
		frame(dec, pcm);
		loud(&heard, pcm);
		if (deaf)
			memset(pcm, 0, sizeof pcm);
	} while (pa_simple_write(out, pcm, sizeof pcm, NULL) >= 0);
	quit("the speakers stopped");
	return arg;
}

static void
finish(void)
{
	char s[64];

	snprintf(s, sizeof s, "%lu %lu", played, lost);
	quit(s);
}

static int
told(void)
{
	static char s[ADDRESS + 200];
	static size_t n;
	char a[65], b[65], *end, *next_one;
	int i;
	ssize_t got = read(line, s + n, sizeof s - 1 - n);

	if (got <= 0)
		_exit(0);
	s[n += got] = 0;
	while ((!strncmp(s, "mic ", 4) || !strncmp(s, "ear ", 4)) && (end = strchr(s, '\n'))) {
		if (*s == 'm')
			hush = s[4] == '0';
		else
			deaf = s[4] == '0';
		n -= end + 1 - s;
		memmove(s, end + 1, n + 1);
	}
	if (!(end = strchr(s, '\n')))
		return 0;
	if (end[1])
		finish();
	*end = 0;
	if (strncmp(s, "peer ", 5) || sscanf(s + 5, "%64s %64s", a, b) != 2 ||
	    !unhex(sendkey, a, KEY) || !unhex(recvkey, b, KEY))
		finish();
	next_one = strtok(s + 5 + 130, ",");
	for (i = 0; i < lines; i++, next_one = strtok(NULL, ",")) {
		if (!next_one || strlen(next_one) >= ONE ||
		    (direct && !net_address(&to[i], next_one)))
			quit("they sent a broken address");
		if (!direct)
			headlen[i] = snprintf(head[i], sizeof head[i], "%s %s\n",
			    name[i], next_one);
	}
	OPENSSL_cleanse(s, sizeof s);
	n = 0;
	return 1;
}

static void *
dial(void *arg)
{
	int i = (char (*)[ONE])arg - own;

	net[i] = direct ? net_direct(own[i], ONE) :
	    net_packets(i, name[i], sizeof name[i], own[i], ONE);
	if (net[i] < 0)
		quit(net_error);
	return NULL;
}

static void
work(void)
{
	time_t now, last = time(NULL), limit = last + SETUP;
	struct timespec t0;
	long long ms, said = 0;
	unsigned long all, gone;
	struct pollfd p[1 + LINES];
	pthread_t t, dials[LINES];
	int ready = 0, i, got;
	char go[3];

	if (direct) {
		lines = 1;
		spare = CLOSE;
		p[0].fd = line;
		p[0].events = POLLIN;
		if (poll(p, 1, SETUP * 1000) <= 0)
			quit("no answer");
		if (read(line, go, sizeof go) != sizeof go)
			_exit(0);
		limit = time(NULL) + SETUP;
	}
	for (i = 0; i < lines; i++)
		if (pthread_create(&dials[i], NULL, dial, own[i]))
			quit("could not start the call");
	for (i = 0; i < lines; i++)
		pthread_join(dials[i], NULL);
	for (i = 0; i < lines && !direct; i++) {
		to[i].sin_family = AF_INET;
		to[i].sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		to[i].sin_port = htons(net_packet_port());
	}
	for (i = 0; i < lines; i++)
		dprintf(line, "%c%s", i ? ',' : '=', own[i]);
	dprintf(line, "\n");
	for (;;) {
		p[0].fd = line;
		for (i = 0; i <= lines; i++) {
			if (i)
				p[i].fd = net[i - 1];
			p[i].events = POLLIN;
			p[i].revents = 0;
		}
		if (poll(p, 1 + lines, 200) < 0 && errno != EINTR)
			quit("the call broke");
		now = time(NULL);
		if (p[0].revents && told()) {
			ready = 1;
			limit = now + (direct ? PUNCH : SETUP);
		}
		for (got = 0, i = 1; i <= lines; i++) {
			if (p[i].revents && ready)
				got |= receive(p[i].fd);
			else if (p[i].revents)
				recv(p[i].fd, NULL, 0, 0);
		}
		if (got) {
			last = now;
			if (!begun) {
				begun = 1;
				dprintf(line, "+\n");
				setenv("PULSE_PROP", "media.role=phone", 1);
				if (pthread_create(&t, NULL, talk, NULL) ||
				    pthread_create(&t, NULL, listen_in, NULL))
					quit("could not start the sound");
			}
		}
		if (ready && !begun)
			transmit(NULL, 0);
		clock_gettime(CLOCK_MONOTONIC, &t0);
		ms = t0.tv_sec * 1000LL + t0.tv_nsec / 1000000;
		if (begun && ms - said >= 200) {
			said = ms;
			pthread_mutex_lock(&lock);
			all = played;
			gone = lost;
			pthread_mutex_unlock(&lock);
			dprintf(line, "~%d %d %lu %lu\n", level(&spoken), level(&heard),
			    all, gone);
		}
		if (!begun && now > limit)
			quit(direct ? "no direct connection, your routers may not allow it. "
			    "a call over i2p still works" : "no connection");
		if (begun && now - last > SILENCE)
			quit("the other side went silent");
	}
}

static int
spawn(void)
{
	int p[2], fd;

	if (socketpair(AF_UNIX, SOCK_STREAM, 0, p))
		return 0;
	fflush(stdout);
	if ((worker = fork()) < 0) {
		worker = 0;
		close(p[0]);
		close(p[1]);
		return 0;
	}
	if (worker) {
		close(p[1]);
		wire = p[0];
		return 1;
	}
	for (fd = 3; fd < 1024; fd++)
		if (fd != p[1])
			close(fd);
	line = p[1];
	net_forget();
	work();
	return 0;
}

static int
signal_peer(const char *what, const char *more)
{
	char s[ADDRESS + 400];

	snprintf(s, sizeof s, "<call xmlns='" NS "' id='%s' do='%s'%s/>", id, what, more);
	return omemo_signal(peer, s);
}

int
call_send(const char *what, const char *more)
{
	return signal_peer(what, more);
}

const char *
call_live(int *way)
{
	*way = direct;
	return state == TALKING && live ? peer : NULL;
}

static void
show(void)
{
	static const char *const names[] = { "", "calling", "ringing", "connecting",
		"connecting" };

	ui_call(asking == START ? wanted : peer, asking ? "asking" : live ? "talking" :
	    names[state], direct || asking, live ? (long)(time(NULL) - since) : 0,
	    !muted, !silenced, you, them, bad);
}

static void
over(const char *why)
{
	share_ended();
	(void)net_warm(0);
	if (*why)
		ui_note(peer, why);
	if (wire >= 0)
		close(wire);
	wire = -1;
	waiting = 0;
	if (worker) {
		kill(worker, SIGKILL);
		waitpid(worker, NULL, 0);
	}
	worker = 0;
	state = IDLE;
	asking = NOTHING;
	live = muted = silenced = you = them = bad = 0;
	was = missing = 0;
	show();
	*address = *theirs = 0;
	OPENSSL_cleanse(mykey, KEY);
	OPENSSL_cleanse(theirkey, KEY);
}

static void
introduce(void)
{
	char a[65], b[65], more[ADDRESS + 200];

	if (!*address)
		return;
	hex(a, mykey, KEY);
	hex(b, theirkey, KEY);
	if (state == ANSWERED && !*theirs) {
		snprintf(more, sizeof more, " key='%s' address='%s'", a, address);
		signal_peer("accept", more);
	} else if (*theirs) {
		if (state == CALLING) {
			snprintf(more, sizeof more, " device='%lu' address='%s'", partner,
			    address);
			signal_peer("open", more);
		}
		dprintf(wire, "%speer %s %s %s\n", muted ? "mic 0\n" : "", a, b, theirs);
		state = TALKING;
	}
	OPENSSL_cleanse(a, sizeof a);
	OPENSSL_cleanse(b, sizeof b);
}

static void
begin(const char *who)
{
	unsigned char r[16];
	char k[65], more[128];

	if (RAND_bytes(r, sizeof r) != 1 ||
	    RAND_bytes(mykey, KEY) != 1)
		return;
	strcpy(peer, who);
	hex(id, r, sizeof r);
	hex(k, mykey, KEY);
	snprintf(more, sizeof more, " way='%s' key='%s'",
	    direct ? "direct" : "i2p", k);
	if (!signal_peer("ring", more)) {
		over("can't call, they need clove and a verified device. "
		    "verify them first, /verify shows how");
		return;
	}
	state = CALLING;
	if (!spawn()) {
		signal_peer("end", "");
		over("could not start the call");
		return;
	}
	show();
	ui_note(peer, direct ? "calling directly, /hangup to stop" :
	    "calling over i2p, /hangup to stop");
}

static int
warn(const char *who, int what)
{
	if (!net_direct_ready()) {
		ui_note(who, "direct calls need a stun server, set one with /stun 1.2.3.4:3478");
		return 0;
	}
	asking = what;
	ui_note(who, "calls will reveal ip");
	ui_note(who, what == START ? "/yes to call, anything else to stop" :
	    "/yes to answer, anything else to wait");
	return 1;
}

void
call_start(const char *who, const char *way)
{
	if (state) {
		ui_note(peer, "you already have a call, /hangup ends it");
		return;
	}
	if ((strcmp(way, "i2p") && strcmp(way, "direct")) || strlen(who) >= sizeof peer) {
		ui_note(who, "use: /call name@server i2p, or /call name@server direct");
		return;
	}
	if (!strcmp(way, "direct")) {
		if (warn(who, START)) {
			strcpy(wanted, who);
			show();
		}
		return;
	}
	direct = 0;
	begin(who);
}

static int
ringing(void)
{
	if (state == RINGING)
		return 1;
	ui_note("", "nobody is calling");
	return 0;
}

static void
answer(void)
{
	if (wire >= 0)
		close(wire);
	wire = -1;
	if (RAND_bytes(mykey, KEY) != 1 || !spawn()) {
		signal_peer("end", "");
		over("could not start the call");
		return;
	}
	state = ANSWERED;
	show();
	if (direct)
		dprintf(wire, "go\n");
	ui_note(peer, direct ? "answered, connecting" :
	    "answered, connecting can take a minute");
}

void
call_answer(void)
{
	if (!ringing())
		return;
	if (!direct)
		answer();
	else if (warn(peer, ANSWER))
		show();
}

int
call_sure(const char *typed)
{
	const char *rest;
	int what = asking;

	asking = NOTHING;
	if (!what)
		return 0;
	if (strcmp(typed, "/yes")) {
		ui_note(what == START ? wanted : peer, what == START ? "not calling" :
		    "not answered");
		show();
		rest = strchr(typed, ' ');
		return !strcmp(rest ? rest + 1 : typed, "no");
	}
	if (what == ANSWER) {
		if (ringing())
			answer();
	} else if (state) {
		ui_note(peer, "you already have a call, /hangup ends it");
	} else {
		direct = 1;
		begin(wanted);
	}
	return 1;
}

void
call_end(void)
{
	if (!state)
		return;
	signal_peer("end", "");
	if (state != TALKING) {
		over(state == RINGING ? "you said no" : "call ended");
		return;
	}
	dprintf(wire, "bye\n");
	state = ANSWERED;
}

static void
source(pa_context *c, const pa_source_info *i, int end, void *left)
{
	(void)c;
	if (end)
		--*(int *)left;
	else if (i->monitor_of_sink == PA_INVALID_INDEX)
		ui_sound("microphone", i->name, i->description);
}

static void
sink(pa_context *c, const pa_sink_info *i, int end, void *left)
{
	(void)c;
	if (end)
		--*(int *)left;
	else
		ui_sound("speakers", i->name, i->description);
}

static void
list(void)
{
	pa_mainloop *m = pa_mainloop_new();
	pa_context *c = m ? pa_context_new(pa_mainloop_get_api(m), "clove") : NULL;
	pa_operation *o;
	time_t end = time(NULL) + 3;
	int left = 2, asked = 0;

	if (c && pa_context_connect(c, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) >= 0)
		while (left > 0 && time(NULL) < end &&
		    PA_CONTEXT_IS_GOOD(pa_context_get_state(c))) {
			if (pa_context_get_state(c) == PA_CONTEXT_READY && !asked++) {
				if ((o = pa_context_get_source_info_list(c, source, &left)))
					pa_operation_unref(o);
				if ((o = pa_context_get_sink_info_list(c, sink, &left)))
					pa_operation_unref(o);
			}
			if (pa_mainloop_prepare(m, 100000) < 0 || pa_mainloop_poll(m) < 0 ||
			    pa_mainloop_dispatch(m) < 0)
				break;
		}
	if (c) {
		pa_context_disconnect(c);
		pa_context_unref(c);
	}
	if (m)
		pa_mainloop_free(m);
}

void
call_sounds(void)
{
	pid_t pid;

	fflush(stdout);
	if (!(pid = fork())) {
		list();
		fflush(stdout);
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

void
call_mic(void)
{
	if (!state || state == RINGING) {
		ui_note("", "there is no call");
		return;
	}
	muted = !muted;
	if (live)
		dprintf(wire, "mic %d\n", !muted);
	show();
}

void
call_voice(void)
{
	if (!live) {
		ui_note("", "there is no call");
		return;
	}
	silenced = !silenced;
	dprintf(wire, "ear %d\n", !silenced);
	show();
}

void
call_heard(const char *from, unsigned long device, struct node *n)
{
	const char *what = node_attr(n, "do"), *a = node_attr(n, "address");
	const struct itimerspec ring = { .it_value.tv_sec = RING };
	char s[128];

	if (!strcmp(what, "ring")) {
		if (strlen(node_attr(n, "id")) != 32 || strlen(from) >= sizeof peer ||
		    node_attr(n, "id")[strspn(node_attr(n, "id"), "0123456789abcdef")])
			return;
		if (state) {
			ui_note(from, "tried to call you");
			return;
		}
		a = node_attr(n, "way");
		if ((strcmp(a, "i2p") && strcmp(a, "direct")) ||
		    !unhex(theirkey, node_attr(n, "key"), KEY)) {
			ui_note(from, "tried to call you in a way this version can't do");
			return;
		}
		strcpy(peer, from);
		strcpy(id, node_attr(n, "id"));
		partner = device;
		state = RINGING;
		direct = !strcmp(a, "direct");
		asking = NOTHING;
		if ((wire = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC)) >= 0)
			timerfd_settime(wire, 0, &ring, NULL);
		show();
		ui_note(from, direct ? "is calling you directly, /answer or /hangup" :
		    "is calling you over i2p, /answer or /hangup");
		return;
	}
	if (!state || strcmp(from, peer) || strcmp(node_attr(n, "id"), id))
		return;
	if (!strcmp(what, "accept") && state == CALLING && !*theirs && plain(a) &&
	    unhex(theirkey, node_attr(n, "key"), KEY)) {
		partner = device;
		strcpy(theirs, a);
		if (direct)
			dprintf(wire, "go\n");
		ui_note(peer, "they answered, connecting");
		introduce();
		show();
	} else if (device != partner && state != CALLING) {
		return;
	} else if (state == TALKING && (!strcmp(what, "screen") || !strcmp(what, "watch") ||
	    !strcmp(what, "show") || !strcmp(what, "blind"))) {
		share_heard(from, what, n);
	} else if (!strcmp(what, "open") && state == RINGING) {
		over("answered on another device");
	} else if (!strcmp(what, "open") && state == ANSWERED && !*theirs) {
		snprintf(s, sizeof s, "%lu", omemo_device());
		if (strcmp(node_attr(n, "device"), s)) {
			over("another device answered first");
		} else if (plain(a)) {
			strcpy(theirs, a);
			introduce();
		}
	} else if (!strcmp(what, "end")) {
		if (state == TALKING)
			dprintf(wire, "bye\n");
		else
			over(state == CALLING ? "they said no" : state == RINGING ?
			    "missed call" : "they hung up");
	}
}

int
call_fd(void)
{
	return wire;
}

void
call_tick(void)
{
	static char s[ADDRESS + 100];
	char text[128], *end;
	unsigned long all, gone;
	ssize_t got;
	long seconds;

	if (state == RINGING) {
		over("missed call");
		return;
	}
	got = read(wire, s + waiting, sizeof s - 1 - waiting);
	if (got <= 0) {
		signal_peer("end", "");
		over("the call broke");
		return;
	}
	s[waiting += got] = 0;
	while ((end = strchr(s, '\n'))) {
		*end++ = 0;
		if (*s == '=' && plain(s + 1)) {
			strcpy(address, s + 1);
			introduce();
		} else if (*s == '+') {
			since = time(NULL);
			live = 1;
			if (!direct)
				(void)net_warm(1);
			dprintf(wire, "mic %d\n", !muted);
			show();
			ui_note(peer, "connected, you can talk. /hangup ends it");
		} else if (*s == '!') {
			ui_note(peer, s + 1);
		} else if (*s == '~') {
			if (sscanf(s + 1, "%d %d %lu %lu", &you, &them, &all, &gone) == 4 &&
			    all - was >= WINDOW) {
				bad = 100 * (gone - missing) / (all - was);
				was = all;
				missing = gone;
			}
			show();
		} else if (*s == '-') {
			if (sscanf(s + 1, "%lu %lu", &all, &gone) == 2) {
				seconds = time(NULL) - since;
				if (all)
					snprintf(text, sizeof text, "call ended, %ld:%02ld, "
					    "%lu%% of the sound was lost", seconds / 60,
					    seconds % 60, 100 * gone / all);
				else
					snprintf(text, sizeof text, "call ended before it "
					    "connected%s", direct ? ". a call over i2p still "
					    "works" : "");
			} else {
				signal_peer("end", "");
				snprintf(text, sizeof text, "call ended: %.100s", s + 1);
			}
			over(text);
			return;
		}
		waiting -= end - s;
		memmove(s, end, waiting + 1);
	}
}
