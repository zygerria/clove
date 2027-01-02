#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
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
#include <strings.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "call.h"
#include "jingle.h"
#include "jitter.h"
#include "net.h"
#include "omemo.h"
#include "rtc.h"
#include "share.h"
#include "store.h"

#define NS "urn:clove:call:0"

enum { KEY = 32, TAG = 16, RATE = 48000, FRAME = RATE * 60 / 1000, MAXDATA = 400,
	SLOTS = 128, SPARE = 5, BEHIND = 10, WINDOW = 100, HUSH = 300, SILENCE = 45, RING = 90, SETUP = 180, REACH = 45, RINGS = 60, SEEK = 10, PROVE = 15,
	LINES = 4, ONE = 700, ADDRESS = LINES * ONE };
enum { NOTHING, START, ANSWER };
enum { IDLE, CALLING, RINGING, ANSWERED, TALKING };
enum { UNKNOWN, NONE, FOUND };
enum { I2P, STRAIGHT, RELAY, LOOKING };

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
static int way;

static char peer[256], id[JINGLE_ID], far[3072], address[ADDRESS], theirs[ADDRESS];
static unsigned char mykey[KEY], theirkey[KEY];
static int state, wire = -1;
static size_t waiting;
static int asking, live, muted, silenced, you, them, bad;
static unsigned long was, missing;
static char wanted[256];
static unsigned long partner;
static time_t since;
static pid_t worker;
static struct offer mine, other;
static struct relay relay;
static char proof[100];
static unsigned char sealkey[KEY], theirseal[KEY];
static int caller, quantum, seeking, offered, joined, hurry, sealed, rang, ending, relayed;
static time_t heard_offer;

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
	for (i = 0; i < LINES; i++) {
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
			next = seq - SPARE;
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
	if (!playing && depth > SPARE)
		for (; depth > 0 && (!held(next) || (!played && depth > SPARE + 1)); depth--)
			next++;
	if (!playing && depth <= SPARE) {
		pthread_mutex_unlock(&lock);
		return;
	}
	playing = 1;
	for (; depth > BEHIND && !held(next); depth--, next++, played++)
		lost++;
	if (depth < low)
		low = depth;
	if (++count == WINDOW) {
		extra = low - SPARE - 1;
		if (extra > BEHIND) {
			next += extra;
			depth -= extra;
			extra = 0;
		}
		low = SLOTS;
		count = 0;
	}
	dry = decode(dec, pcm, depth) ? 0 : dry + 1;
	if (extra > 0 && depth > SPARE + 1 && quiet(pcm)) {
		decode(dec, pcm, depth - 1);
		extra--;
	}
	if (dry == SPARE) {
		playing = dry = extra = count = 0;
		low = SLOTS;
	}
	pthread_mutex_unlock(&lock);
}

static void
loud(volatile int *peak, const opus_int16 *pcm, int n)
{
	int i, most = *peak;

	for (i = 0; i < n; i++)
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
sound(pa_stream_direction_t flow, const char *what, uint32_t size)
{
	pa_sample_spec spec = { PA_SAMPLE_S16NE, RATE, 1 };
	pa_buffer_attr attr = { (uint32_t)-1, size * 2 * 2, (uint32_t)-1, (uint32_t)-1,
		size * 2 };
	const char *kind = flow == PA_STREAM_RECORD ? "microphone" : "speakers",
	    *dev = store_text(kind);
	pa_simple *s;
	char why[100];
	int e;

	s = pa_simple_new(NULL, "clove", flow, *dev ? dev : NULL, what, &spec, NULL,
	    &attr, &e);
	if (!s && *dev) {
		dprintf(line, "!the %s you chose can't be used, taking the default\n",
		    kind);
		s = pa_simple_new(NULL, "clove", flow, NULL, what, &spec, NULL, &attr, &e);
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
	pa_simple *in = sound(PA_STREAM_RECORD, "call, microphone", FRAME);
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
		loud(&spoken, pcm, FRAME);
		if ((n = opus_encode(enc, pcm, FRAME, data, sizeof data)) > 0)
			transmit(data, n);
	}
	quit("the microphone stopped");
	return arg;
}

static void *
listen_in(void *arg)
{
	pa_simple *out = sound(PA_STREAM_PLAYBACK, "call", FRAME);
	OpusDecoder *dec = opus_decoder_create(RATE, 1, NULL);
	opus_int16 pcm[FRAME];

	if (!dec)
		quit("no sound decoder");
	do {
		frame(dec, pcm);
		loud(&heard, pcm, FRAME);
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
	for (i = 0; i < LINES; i++, next_one = strtok(NULL, ",")) {
		if (!next_one || strlen(next_one) >= ONE)
			quit("they sent a broken address");
		headlen[i] = snprintf(head[i], sizeof head[i], "%s %s\n", name[i], next_one);
	}
	OPENSSL_cleanse(s, sizeof s);
	n = 0;
	return 1;
}

static void *
dial(void *arg)
{
	int i = (char (*)[ONE])arg - own;

	net[i] = net_packets(i, name[i], sizeof name[i], own[i], ONE);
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

	for (i = 0; i < LINES; i++)
		if (pthread_create(&dials[i], NULL, dial, own[i]))
			quit("could not start the call");
	for (i = 0; i < LINES; i++)
		pthread_join(dials[i], NULL);
	for (i = 0; i < LINES; i++) {
		to[i].sin_family = AF_INET;
		to[i].sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		to[i].sin_port = htons(net_packet_port());
	}
	for (i = 0; i < LINES; i++)
		dprintf(line, "%c%s", i ? ',' : '=', own[i]);
	dprintf(line, "\n");
	for (;;) {
		p[0].fd = line;
		for (i = 0; i <= LINES; i++) {
			if (i)
				p[i].fd = net[i - 1];
			p[i].events = POLLIN;
			p[i].revents = 0;
		}
		if (poll(p, 1 + LINES, 200) < 0 && errno != EINTR)
			quit("the call broke");
		now = time(NULL);
		if (p[0].revents && told()) {
			ready = 1;
			limit = now + SETUP;
		}
		for (got = 0, i = 1; i <= LINES; i++) {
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
			quit("no connection");
		if (begun && now - last > SILENCE)
			quit("the other side went silent");
	}
}

static void *
speak(void *arg)
{
	pa_simple *in = sound(PA_STREAM_RECORD, "call, microphone", JITTER_STEP);
	OpusEncoder *enc = opus_encoder_create(RATE, 1, OPUS_APPLICATION_VOIP, NULL);
	opus_int16 pcm[JITTER_STEP];
	unsigned char data[MAXDATA];
	uint32_t at;
	int n;

	if (!enc || RAND_bytes((unsigned char *)&at, sizeof at) != 1)
		quit("no sound encoder");
	opus_encoder_ctl(enc, OPUS_SET_BITRATE(48000));
	opus_encoder_ctl(enc, OPUS_SET_VBR(0));
	opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
	opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
	while (pa_simple_read(in, pcm, sizeof pcm, NULL) >= 0) {
		if (hush)
			memset(pcm, 0, sizeof pcm);
		loud(&spoken, pcm, JITTER_STEP);
		if ((n = opus_encode(enc, pcm, JITTER_STEP, data, sizeof data)) > 0)
			(void)rtc_send(data, n, at);
		at += JITTER_STEP;
	}
	quit("the microphone stopped");
	return arg;
}

static void *
hear(void *arg)
{
	pa_simple *out = sound(PA_STREAM_PLAYBACK, "call", JITTER_STEP);
	OpusDecoder *dec = opus_decoder_create(RATE, 1, NULL);
	opus_int16 pcm[JITTER_STEP];

	if (!dec)
		quit("no sound decoder");
	do {
		jitter_get(dec, pcm);
		loud(&heard, pcm, JITTER_STEP);
		if (deaf)
			memset(pcm, 0, sizeof pcm);
	} while (pa_simple_write(out, pcm, sizeof pcm, NULL) >= 0);
	quit("the speakers stopped");
	return arg;
}

static int
order(const char *s)
{
	static struct offer o;
	unsigned char mix[RTC_MIX];
	char key[2 * RTC_MIX + 1], at[32];
	unsigned long rank;

	if (!strncmp(s, "mic ", 4)) {
		hush = s[4] == '0';
	} else if (!strncmp(s, "ear ", 4)) {
		deaf = s[4] == '0';
	} else if (sscanf(s, "way %31s %lu", at, &rank) == 2) {
		(void)rtc_candidate(at, rank);
	} else if (sscanf(s, "peer %259s %259s %11s %99s %d %64s", o.name, o.pass, o.setup,
	    o.print, &o.kind, key) == 6) {
		if (!rtc_peer(o.name, o.pass, o.setup, o.print, o.kind,
		    unhex(mix, key, sizeof mix) ? mix : NULL))
			quit(rtc_error);
		OPENSSL_cleanse(mix, sizeof mix);
		OPENSSL_cleanse(key, sizeof key);
		return 1;
	} else {
		rtc_close();
		jitter_count(&played, &lost);
		finish();
	}
	return 0;
}

static int
orders(void)
{
	static char s[4000];
	static size_t n;
	char *end;
	int met = 0;
	ssize_t got = read(line, s + n, sizeof s - 1 - n);

	if (got <= 0) {
		rtc_close();
		_exit(0);
	}
	s[n += got] = 0;
	while ((end = strchr(s, '\n'))) {
		*end++ = 0;
		met |= order(s);
		n -= end - s;
		memmove(s, end, n + 1);
	}
	OPENSSL_cleanse(s + n, sizeof s - n);
	return met;
}

static void
chat(void)
{
	struct sockaddr_in to_relay;
	struct pollfd p[2];
	struct timespec t;
	long long ms, said = 0, limit = 0;
	pthread_t both[2];
	char self[700], at[32] = "";
	int fd, r, met = 0, told_self = 0;

	if (way == RELAY && !net_relay(&to_relay, relay.host, relay.port))
		quit(net_error);
	fd = way == RELAY ? socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0) : net_direct(at, sizeof at);
	if (fd < 0)
		quit(way == RELAY ? "no packet socket" : net_error);
	rtc_sound = jitter_put;
	if (!rtc_open(fd, way == RELAY ? &to_relay : NULL, relay.user, relay.pass, caller))
		quit(rtc_error);
	OPENSSL_cleanse(&relay, sizeof relay);
	for (;;) {
		p[0].fd = line;
		p[1].fd = fd;
		p[0].events = p[1].events = POLLIN;
		p[0].revents = p[1].revents = 0;
		if (poll(p, 2, 20) < 0 && errno != EINTR)
			quit("the call broke");
		if (p[0].revents)
			met |= orders();
		while (p[1].revents && rtc_read())
			;
		clock_gettime(CLOCK_MONOTONIC, &t);
		ms = t.tv_sec * 1000LL + t.tv_nsec / 1000000;
		if (!limit)
			limit = ms + REACH * 1000;
		if (!told_self && (r = rtc_gathered())) {
			if (r < 0 || !rtc_self(self, sizeof self, at))
				quit(rtc_error);
			dprintf(line, "=%s\n", self);
			told_self = 1;
		}
		if ((r = rtc_tick()) < 0) {
			rtc_close();
			jitter_count(&played, &lost);
			if (r == -2 && begun)
				finish();
			quit(rtc_error);
		}
		if (r && !begun) {
			begun = 1;
			dprintf(line, "+\n");
			setenv("PULSE_PROP", "media.role=phone", 1);
			if (pthread_create(&both[0], NULL, speak, NULL) ||
			    pthread_create(&both[1], NULL, hear, NULL))
				quit("could not start the sound");
		}
		if (!begun && ms > limit)
			quit(!met ? "their app did not answer" : way == STRAIGHT ?
			    "no direct connection, your routers may not allow it" :
			    "no connection");
		if (ms - said < (begun ? 200 : 500))
			continue;
		said = ms;
		jitter_count(&played, &lost);
		rtc_lost(played, lost);
		if (begun)
			dprintf(line, "~%d %d %lu %lu\n", level(&spoken), level(&heard), played,
			    lost);
		else if (!met)
			dprintf(line, ".\n");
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
	way == I2P ? work() : chat();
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
call_live(int *direct)
{
	*direct = way == STRAIGHT;
	return state == TALKING && live && quantum && way != RELAY ? peer : NULL;
}

const char *
call_screenless(void)
{
	return state != TALKING || !live ? "you can only show your screen in a call" :
	    !quantum ? "a screen can only be shown between two cloves" :
	    "a screen can't go over the relay. it needs a call over i2p or directly";
}

static void
show(void)
{
	static const char *const names[] = { "", "calling", "ringing", "connecting",
		"connecting" };
	int open = state == RINGING && way != I2P;

	ui_call(asking == START ? wanted : peer, asking ? "asking" : live ? "talking" :
	    names[state], asking || (open && relayed == NONE) ? STRAIGHT :
	    open && relayed == UNKNOWN ? LOOKING : way, live ? (long)(time(NULL) - since) : 0,
	    !muted, !silenced, you, them, bad);
}

static void
stop(void)
{
	const struct timespec nap = { 0, 10000000 };
	int i;

	if (wire >= 0)
		close(wire);
	wire = -1;
	for (i = 0; worker && way != I2P && i < 30 && waitpid(worker, NULL, WNOHANG) != worker; i++)
		nanosleep(&nap, NULL);
	if (worker && (way == I2P || i == 30)) {
		kill(worker, SIGKILL);
		waitpid(worker, NULL, 0);
	}
	worker = 0;
}

static void
over(const char *why)
{
	share_ended();
	(void)net_warm(0);
	if (*why)
		ui_note(peer, why);
	stop();
	waiting = 0;
	state = IDLE;
	asking = NOTHING;
	live = muted = silenced = you = them = bad = 0;
	was = missing = 0;
	way = caller = quantum = seeking = offered = joined = hurry = sealed = rang = ending = 0;
	relayed = UNKNOWN;
	partner = 0;
	show();
	*address = *theirs = *far = *proof = 0;
	OPENSSL_cleanse(mykey, KEY);
	OPENSSL_cleanse(theirkey, KEY);
	OPENSSL_cleanse(sealkey, KEY);
	OPENSSL_cleanse(theirseal, KEY);
	OPENSSL_cleanse(&mine, sizeof mine);
	OPENSSL_cleanse(&other, sizeof other);
	OPENSSL_cleanse(&relay, sizeof relay);
}

static void
leave(const char *why)
{
	if (way == I2P) {
		signal_peer("end", "");
	} else if (state == CALLING && !seeking) {
		jingle_say(peer, "retract", id, "cancel", 0);
	} else if (state == RINGING) {
		jingle_say(far, "reject", id, "busy", 0);
	} else if (state > RINGING) {
		if (offered || *other.name)
			jingle_end(far, id, why);
		jingle_say(far, "finish", id, "success", 0);
	}
}

static void
refuse(const char *why)
{
	leave("security-error");
	over(why);
}

static void
timer(int seconds)
{
	const struct itimerspec t = { .it_value.tv_sec = seconds };

	if (wire >= 0)
		close(wire);
	if ((wire = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC)) >= 0)
		(void)timerfd_settime(wire, 0, &t, NULL);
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
	snprintf(more, sizeof more, " way='i2p' key='%s'", k);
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
	ui_note(peer, "calling over i2p, /hangup to stop");
}

static void
propose(void)
{
	seeking = 0;
	jingle_say(peer, "propose", id, NULL, 0);
	timer(RINGS);
	ui_note(peer, way == STRAIGHT ? "calling directly, /hangup to stop" :
	    "calling over the relay of your server, /hangup to stop");
}

static void
seek(void)
{
	char domain[256];
	const char *at = strchr(xmpp_jid, '@');

	snprintf(domain, sizeof domain, "%.*s", at ? (int)strcspn(at + 1, "/") : 0,
	    at ? at + 1 : "");
	relayed = UNKNOWN;
	jingle_ask(domain);
}

static void
ring(const char *who, int how)
{
	unsigned char r[16];
	char h[33];

	if (RAND_bytes(r, sizeof r) != 1 || RAND_bytes(sealkey, KEY) != 1)
		return;
	r[6] = (r[6] & 15) | 64;
	r[8] = (r[8] & 63) | 128;
	hex(h, r, sizeof r);
	snprintf(id, sizeof id, "%.8s-%.4s-%.4s-%.4s-%s", h, h + 8, h + 12, h + 16, h + 20);
	strcpy(peer, who);
	quantum = omemo_caller(who, 1) == 2;
	way = how;
	caller = 1;
	state = CALLING;
	if (way == RELAY) {
		seeking = 1;
		seek();
		timer(SEEK);
	} else {
		propose();
	}
	show();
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
call_start(const char *who, const char *how)
{
	if (state) {
		ui_note(peer, "you already have a call, /hangup ends it");
		return;
	}
	if ((strcmp(how, "i2p") && strcmp(how, "relay") && strcmp(how, "direct")) ||
	    strlen(who) >= sizeof peer) {
		ui_note(who, "use: /call name@server i2p, /call name@server relay, or "
		    "/call name@server direct");
		return;
	}
	if (!strcmp(how, "i2p")) {
		way = I2P;
		quantum = 1;
		begin(who);
	} else if (!omemo_caller(who, 1)) {
		ui_note(who, "can't call, no device of theirs is verified. verify them first, "
		    "/verify shows how");
	} else if (!strcmp(how, "direct")) {
		if (warn(who, START)) {
			strcpy(wanted, who);
			show();
		}
	} else if (!omemo_voices()) {
		ui_note(who, "a relay only works with a server on the normal internet, and "
		    "without tor. call over i2p instead");
	} else {
		ring(who, RELAY);
	}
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
	if (RAND_bytes(mykey, KEY) != 1 || RAND_bytes(sealkey, KEY) != 1 || !spawn()) {
		leave("success");
		over("could not start the call");
		return;
	}
	if (way != I2P)
		jingle_say(far, "proceed", id, NULL, omemo_device());
	state = ANSWERED;
	show();
	ui_note(peer, way == I2P ? "answered, connecting can take a minute" :
	    "answered, connecting");
}

void
call_answer(const char *how)
{
	if (!ringing())
		return;
	if (way == I2P) {
		answer();
	} else if (!strcmp(how, "direct") || relayed == NONE) {
		if (relayed == NONE)
			ui_note(peer, "your server has no relay, so this call only works directly");
		if (warn(peer, ANSWER))
			show();
	} else if (relayed == UNKNOWN) {
		hurry = 1;
		ui_note(peer, "asking your server for a relay, one moment");
	} else {
		way = RELAY;
		answer();
	}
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
		if (ringing()) {
			way = STRAIGHT;
			answer();
		}
	} else if (state) {
		ui_note(peer, "you already have a call, /hangup ends it");
	} else {
		ring(wanted, STRAIGHT);
	}
	return 1;
}

void
call_end(void)
{
	if (!state || ending)
		return;
	leave(state == TALKING ? "success" : "cancel");
	if (state != TALKING) {
		over(state == RINGING ? "you said no" : "call ended");
		return;
	}
	dprintf(wire, "bye\n");
	ending = way != I2P;
	state = ANSWERED;
}

static int
give(void)
{
	char a[2 * KEY + 1], more[300], *locked = NULL;

	if (quantum) {
		hex(a, sealkey, KEY);
		snprintf(more, sizeof more, " print='%s' key='%s'", mine.print, a);
		offered = signal_peer("seal", more);
		OPENSSL_cleanse(a, sizeof a);
		OPENSSL_cleanse(more, sizeof more);
	} else {
		locked = omemo_wrap(peer, partner, mine.print);
		offered = locked != NULL;
	}
	if (offered)
		jingle_offer(far, id, !caller, &mine, locked);
	free(locked);
	return offered;
}

static void
ways(const struct offer *o)
{
	int i;

	for (i = 0; i < o->ways; i++)
		dprintf(wire, "way %s %lu\n", o->way[i].at, o->way[i].rank);
}

static void
progress(void)
{
	unsigned char mix[EVP_MAX_MD_SIZE];
	char key[2 * KEY + 1] = "-";
	unsigned n = 0;

	if (way == I2P || state != ANSWERED || ending || joined || !*mine.name)
		return;
	if (!caller) {
		if (!*other.name)
			return;
		strcpy(mine.part, other.part);
		strcpy(mine.setup, !strcmp(other.setup, "active") ? "passive" : "active");
		mine.kind = other.kind;
		mine.grouped = other.grouped;
	}
	if (*other.name && !*proof) {
		if (time(NULL) - heard_offer > PROVE)
			refuse("their app can't make post-quantum calls, so nothing was started. "
			    "/older allows the older encryption with them");
		return;
	}
	if (*other.name && quantum && strcasecmp(proof, other.print)) {
		refuse("the keys of this call are not the ones they sent. somebody in between "
		    "tried to listen, nothing was started");
		return;
	}
	if ((!offered && !give()) || !*other.name)
		return;
	if (quantum && (!HMAC(EVP_sha256(), caller ? sealkey : theirseal, KEY,
	    caller ? theirseal : sealkey, KEY, mix, &n) || n != KEY)) {
		refuse("the keys could not be made");
		return;
	}
	if (quantum)
		hex(key, mix, KEY);
	dprintf(wire, "peer %s %s %s %s %d %s\n", other.name, other.pass,
	    caller ? other.setup : !strcmp(mine.setup, "active") ? "passive" : "active", proof,
	    other.kind, key);
	OPENSSL_cleanse(mix, sizeof mix);
	OPENSSL_cleanse(key, sizeof key);
	joined = 1;
	state = TALKING;
	ways(&other);
	show();
}

static void
hungup(int broken)
{
	if (ending)
		return;
	jingle_say(far, "finish", id, "success", 0);
	if (!live) {
		over(!broken ? "they hung up" : way == STRAIGHT ?
		    "no direct connection, your routers may not allow it" : "no connection");
		return;
	}
	ending = 1;
	dprintf(wire, "bye\n");
}

static void
proposed(const char *from, const char *full, struct node *c, const char *sid, time_t stamp)
{
	static time_t noted;
	int video, voice = jingle_voice(c, &video), kind = omemo_caller(from, 0);

	if (!kind) {
		if (omemo_friend(from) && time(NULL) - noted > RINGS) {
			noted = time(NULL);
			ui_note(from, "tried to call you. that only works once you verified a "
			    "device of theirs, /verify shows how");
		}
		return;
	}
	if (stamp && time(NULL) - stamp > RINGS) {
		ui_note(from, "missed call");
		return;
	}
	if (!voice || video) {
		jingle_say(full, "reject", sid, "busy", 0);
		ui_note(from, "tried to make a video call, clove only has voice");
		return;
	}
	if (way != I2P && state == CALLING && !strcmp(from, peer)) {
		if (!seeking && strcmp(sid, id) > 0) {
			jingle_say(full, "reject", sid, "expired", 0);
			return;
		}
		if (!seeking)
			jingle_say(peer, "retract", id, "expired", 0);
		over("");
	}
	if (state) {
		jingle_say(full, "reject", sid, "busy", 0);
		ui_note(from, "tried to call you");
		return;
	}
	strcpy(peer, from);
	strcpy(far, full);
	strcpy(id, sid);
	(void)omemo_caller(from, 1);
	quantum = kind == 2;
	caller = 0;
	way = RELAY;
	asking = NOTHING;
	state = RINGING;
	timer(RINGS);
	jingle_say(far, "ringing", id, NULL, 0);
	if (omemo_voices())
		seek();
	else
		relayed = NONE;
	show();
	ui_note(from, "is calling you, /answer or /hangup");
}

void
call_told(const char *from, const char *full, struct node *c, time_t stamp, int old)
{
	const char *what = strchr(c->name, ' ') + 1, *sid = node_attr(c, "id");
	int ours = state && way != I2P && !strcmp(sid, id);

	if (!jingle_id(sid) || strlen(from) >= sizeof peer || strlen(full) >= sizeof far ||
	    (!strchr(full, '/') && strcmp(what, "retract")))
		return;
	if (old) {
		if (!omemo_mine(from) && !strcmp(what, "retract") && omemo_caller(from, 0) &&
		    !node_get(c, PROPOSE " tie-break"))
			ui_note(from, "missed call");
	} else if (omemo_mine(from)) {
		if (ours && state == RINGING && (!strcmp(what, "proceed") ||
		    !strcmp(what, "accept") || !strcmp(what, "reject")))
			over(*what == 'r' ? "you said no on another device" :
			    "answered on another device");
	} else if (!strcmp(what, "propose")) {
		proposed(from, full, c, sid, stamp);
	} else if (!ours || strcmp(from, peer)) {
		return;
	} else if (!strcmp(what, "ringing") && state == CALLING && !rang) {
		rang = 1;
		ui_note(peer, "it rings on their side");
	} else if (!strcmp(what, "proceed") && state == CALLING && !seeking) {
		strcpy(far, full);
		state = ANSWERED;
		partner = strtoul(node_attr(node_get(c, JINGLE_DEVICE), "id"), NULL, 10);
		if (!quantum && !omemo_checked(peer, partner)) {
			refuse(partner ? "they answered on a device you did not verify, so nothing "
			    "was started. /verify shows how" : "their app did not say which device "
			    "it is, so nothing was started. turn encryption on in the chat there");
			return;
		}
		if (wire >= 0)
			close(wire);
		wire = -1;
		if (!spawn()) {
			leave("success");
			over("could not start the call");
			return;
		}
		ui_note(peer, "they answered, connecting");
		show();
	} else if (!strcmp(what, "reject") && state == CALLING) {
		over(node_get(c, PROPOSE " tie-break") ? "they are calling you too" : "they said no");
	} else if (!strcmp(what, "retract") && state == RINGING) {
		over("missed call");
	} else if (!strcmp(what, "finish") && state > RINGING && !strcmp(full, far)) {
		hungup(0);
	}
}

void
call_failed(const char *from, struct node *c)
{
	if (state == CALLING && way != I2P && !strcmp(from, peer) &&
	    !strcmp(node_attr(c, "id"), id) && !strcmp(c->name, PROPOSE " propose"))
		over("could not reach them");
}

static void
opened(struct node *j)
{
	struct node *locked;
	unsigned long device = 0;

	if (!jingle_read(j, &other, &locked)) {
		memset(&other, 0, sizeof other);
		offered = 1;
		refuse("their app wants a kind of call that clove doesn't know");
	} else if (quantum && locked) {
		refuse("their app can't make post-quantum calls, so nothing was started. "
		    "/older allows the older encryption with them");
	} else if (!quantum && !locked) {
		refuse("their app did not prove that it is the device you verified, so nothing was "
		    "started. turn encryption on in the chat there");
	} else if (locked && (!omemo_unwrap(peer, locked, proof, sizeof proof, &device) ||
	    (caller && device != partner))) {
		refuse("this call is not from a device you verified, so nothing was started");
	} else {
		if (locked)
			partner = device;
		heard_offer = time(NULL);
		progress();
	}
}

static void
found(int yes)
{
	relayed = yes ? FOUND : NONE;
	if (state == CALLING && seeking) {
		if (yes) {
			propose();
		} else {
			over("your server has no relay for calls. over i2p or directly still "
			    "works, but calls will reveal ip when they are direct");
		}
	} else if (state == RINGING && way != I2P) {
		show();
		if (hurry) {
			hurry = 0;
			call_answer("");
		}
	}
}

int
call_iq(struct node *n)
{
	struct node *j = node_get(n, JINGLE " jingle");
	const char *type = node_attr(n, "type"), *what = node_attr(j, "action");
	struct offer more;
	int r = jingle_answer(n, &relay);

	if (r >= 0) {
		found(r);
		return 1;
	}
	if (way == I2P || state <= RINGING || strcmp(node_attr(n, "from"), far))
		return 0;
	if (!strcmp(type, "error") && !strncmp(node_attr(n, "id"), "call-", 5) && !joined && !ending) {
		leave("success");
		over("their app refused the call");
		return 1;
	}
	if (!j || strcmp(type, "set") || strcmp(node_attr(j, "sid"), id))
		return 0;
	jingle_ack(n);
	if (ending)
		return 1;
	if (!*other.name && (caller ? offered && !strcmp(what, "session-accept") :
	    !strcmp(what, "session-initiate"))) {
		opened(j);
	} else if (!strcmp(what, "transport-info") && jingle_ways(j, &more)) {
		if (joined)
			ways(&more);
		for (r = 0; !joined && *other.name && r < more.ways && other.ways < JINGLE_WAYS; r++)
			other.way[other.ways++] = more.way[r];
	} else if (!strcmp(what, "session-terminate")) {
		hungup(node_get(node_get(j, JINGLE " reason"), JINGLE " connectivity-error") != NULL);
	} else if (!strcmp(what, "content-add")) {
		jingle_refuse(far, id, j);
	}
	return 1;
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
		if (strcmp(a, "i2p") || !unhex(theirkey, node_attr(n, "key"), KEY)) {
			ui_note(from, "tried to call you in a way this version can't do");
			return;
		}
		strcpy(peer, from);
		strcpy(id, node_attr(n, "id"));
		partner = device;
		state = RINGING;
		way = I2P;
		quantum = 1;
		asking = NOTHING;
		timer(RING);
		show();
		ui_note(from, "is calling you over i2p, /answer or /hangup");
		return;
	}
	if (!state || strcmp(from, peer) || strcmp(node_attr(n, "id"), id))
		return;
	if (!strcmp(what, "seal")) {
		a = node_attr(n, "print");
		if (way != I2P && quantum && state == ANSWERED && !sealed && !ending &&
		    strlen(a) == 95 && !a[strspn(a, "0123456789ABCDEF:")] &&
		    unhex(theirseal, node_attr(n, "key"), KEY)) {
			sealed = 1;
			partner = device;
			strcpy(proof, a);
			progress();
		}
	} else if (way != I2P && (state != TALKING || device != partner || !quantum ||
	    !strcmp(what, "end"))) {
		return;
	} else if (!strcmp(what, "accept") && state == CALLING && !*theirs && plain(a) &&
	    unhex(theirkey, node_attr(n, "key"), KEY)) {
		partner = device;
		strcpy(theirs, a);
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
	char text[200], *end;
	unsigned long all, gone;
	ssize_t got;
	long seconds;

	if (state == RINGING) {
		over("missed call");
		return;
	}
	if (state == CALLING && way != I2P) {
		if (seeking) {
			found(0);
		} else {
			leave("");
			over("they did not answer");
		}
		return;
	}
	got = read(wire, s + waiting, sizeof s - 1 - waiting);
	if (got <= 0) {
		leave("connectivity-error");
		over("the call broke");
		return;
	}
	s[waiting += got] = 0;
	while ((end = strchr(s, '\n'))) {
		*end++ = 0;
		if (*s == '=' && way != I2P) {
			mine.ways = mine.grouped = 1;
			mine.kind = 111;
			strcpy(mine.setup, "actpass");
			strcpy(mine.part, "0");
			if (sscanf(s + 1, "%259s %259s %99s %31s %*s %lu %lu", mine.name, mine.pass,
			    mine.print, mine.way[0].at, &mine.way[0].rank, &mine.voice) == 6)
				progress();
		} else if (*s == '.') {
			progress();
		} else if (*s == '=' && plain(s + 1)) {
			strcpy(address, s + 1);
			introduce();
		} else if (*s == '+') {
			since = time(NULL);
			live = 1;
			if (way == I2P)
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
				if (way != I2P && !ending)
					leave("success");
				seconds = time(NULL) - since;
				if (all)
					snprintf(text, sizeof text, "call ended, %ld:%02ld, "
					    "%lu%% of the sound was lost", seconds / 60,
					    seconds % 60, 100 * gone / all);
				else
					snprintf(text, sizeof text, "call ended before it "
					    "connected");
			} else {
				if (!ending)
					leave("connectivity-error");
				snprintf(text, sizeof text, "call ended: %.160s", s + 1);
			}
			over(text);
			return;
		}
		waiting -= end - s;
		memmove(s, end, waiting + 1);
	}
}
