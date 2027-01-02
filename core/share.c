#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <opus.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "call.h"
#include "net.h"
#include "omemo.h"
#include "screen.h"
#include "share.h"
#include "sound.h"

enum { KEY = 32, TAG = 16, WIDE = 1920, HIGH = 1080, PIECE = 1100, WINDOW = 1024, QUEUE = 1 << 20,
	RECORD = 16384, SEALED = 4 + RECORD + TAG, HEAD = 8, SETUP = 180, PUNCH = 30, SILENCE = 30,
	SPAN = 3000, ROOM = 64000, LONGEST = 1000, FAR = 4000, SPARE = 1500, IVF = 32, LEAST = 300, MIDDLE = 400, ADDRESS = 1100,
	FRAME = 960, STEREO = 2 * FRAME, PIPE = 1031 };
enum { IDLE, OFFERING, OFFERED, STARTING, SHOWING, LOOKING };

enum { SMOOTH, SHARP, LIGHT, KINDS };

static const struct {
	const char *name;
	int high, fps, most;
} modes[KINDS] = {
	{ "smooth", 720, 30, 2500 },
	{ "sharp", HIGH, 10, 3000 },
	{ "light", 360, 15, 600 },
};

struct child {
	pid_t pid;
	int in, out;
};

struct link {
	int fd, named;
	unsigned char in[2 + SEALED], out[2 + SEALED];
	size_t inlen, outlen, outpos;
	long long at;
};

struct chunk {
	unsigned char data[PIECE];
	size_t len;
	long long at;
	int again, done, lost;
};

static char peer[256], theirs[ADDRESS], source[32], wire_in[ADDRESS + 200];
static unsigned char mykey[KEY], theirkey[KEY];
static int state, wire = -1, line = -1, direct, volume = 100, muted;
static int numbers[6];
static char label[128], hear[128];
static size_t waiting;
static pid_t worker;

static struct child from = { 0, -1, -1 }, through = { 0, -1, -1 }, onto = { 0, -1, -1 }, ears = { 0, -1, -1 },
	mouth = { 0, -1, -1 };
static struct link link_now = { .fd = -1 }, link_next = { .fd = -1 };
static struct chunk window[WINDOW];
static struct sockaddr_in to;
static uint32_t sent, latest, base, next;
static unsigned char *queue, *raw, *fresh, *feed;
static size_t queued, wide, high, whole, filled, fed, headed;
static unsigned long long given, confirmed, got, probe;
static long long now, heard, told, trip, rto, counted, limit, probed, way, shortest[2] = { LONGEST, LONGEST };
static int passed, room = 16, pace, turning, seen, taking, drain;
static size_t skip;
static int full, feeding, udp = -1, fps, up, broken, filmed;
static char title[32], same[512], lead[128];
static size_t leadlen, led;
static int quality, wish = -1, loudly, tall, frames;
static long long due;
static unsigned char noise[8192];
static size_t noisy;
static uint32_t tone;

static long long
clock_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void
quit(const char *why)
{
	struct child *all[] = { &from, &through, &onto, &ears, &mouth };
	int i;

	for (i = 0; i < 5; i++)
		if (all[i]->pid > 0)
			kill(all[i]->pid, SIGKILL);
	dprintf(line, "-%s\n", why);
	_exit(0);
}

static void *
need(void *p)
{
	if (!p)
		quit("no memory for the pictures");
	return p;
}

static int
seal(int close_it, uint32_t seq, const unsigned char *in, int len, unsigned char *out, unsigned char *tag)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	unsigned char iv[12] = { 0 };
	int n, ok;

	iv[8] = seq >> 24, iv[9] = seq >> 16, iv[10] = seq >> 8, iv[11] = seq;
	ok = c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, close_it ? mykey : theirkey, iv, close_it) == 1 &&
	    EVP_CipherUpdate(c, out, &n, in, len) == 1 &&
	    (close_it || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, tag) == 1) &&
	    EVP_CipherFinal_ex(c, out + n, &n) == 1 &&
	    (!close_it || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, tag) == 1);
	EVP_CIPHER_CTX_free(c);
	return ok;
}

static size_t
pack(const unsigned char *data, size_t len, unsigned char *out)
{
	uint32_t seq = ++sent;

	if (!seq || !seal(1, seq, data, len, out + 4, out + 4 + len))
		quit("could not encrypt the pictures");
	out[0] = seq >> 24, out[1] = seq >> 16, out[2] = seq >> 8, out[3] = seq;
	return 4 + len + TAG;
}

static int
unpack(unsigned char *in, size_t size, unsigned char *out, uint32_t *seq)
{
	if (size < 5 + TAG || size > SEALED)
		return 0;
	*seq = (uint32_t)in[0] << 24 | in[1] << 16 | in[2] << 8 | in[3];
	return seal(0, *seq, in + 4, size - 4 - TAG, out, in + size - TAG) ? size - 4 - TAG : 0;
}

static void
stop(struct child *c)
{
	if (c->in >= 0)
		close(c->in);
	if (c->out >= 0)
		close(c->out);
	if (c->pid > 0) {
		kill(c->pid, SIGKILL);
		waitpid(c->pid, NULL, 0);
	}
	c->pid = 0;
	c->in = c->out = -1;
}

static int
split(struct child *c, int sealed, int size)
{
	int in[2], out[2], fd;

	if (pipe(in) || pipe(out) || (c->pid = fork()) < 0)
		quit("could not start a program for the pictures");
	if (!c->pid) {
		if (dup2(in[0], 0) || dup2(out[1], 1) != 1)
			_exit(1);
		for (fd = 2; fd < 1024; fd++)
			close(fd);
		if (open("/dev/null", O_RDWR) != 2)
			_exit(1);
		setsid();
		signal(SIGPIPE, SIG_DFL);
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (getppid() == 1 || (sealed && !screen_seal()))
			_exit(1);
		return 1;
	}
	close(in[0]);
	close(out[1]);
	c->in = in[1];
	c->out = out[0];
	(void)fcntl(c->in, PIPE, size);
	(void)fcntl(c->out, PIPE, size);
	fcntl(c->in, F_SETFL, O_NONBLOCK);
	fcntl(c->out, F_SETFL, O_NONBLOCK);
	return 0;
}

static void
start(struct child *c, const char *run, const char *a, const char *b, const char *d, int sealed)
{
	if (!split(c, sealed, QUEUE))
		return;
	execl("/bin/sh", "sh", "-c", run, "sh", a, b, d, (char *)NULL);
	_exit(1);
}

static void
hang(struct link *l)
{
	if (l->fd >= 0)
		close(l->fd);
	l->fd = -1;
	l->named = 0;
	l->inlen = l->outlen = l->outpos = 0;
}

static void
say(char kind, const unsigned char *data, size_t len)
{
	unsigned char p[1 + 4 + PIECE], q[SEALED];
	size_t n;

	p[0] = kind;
	memcpy(p + 1, data, len);
	n = pack(p, 1 + len, q);
	(void)!sendto(udp, q, n, 0, (struct sockaddr *)&to, sizeof to);
}

static void
put(struct link *l, char kind, const unsigned char *data, size_t len)
{
	unsigned char p[RECORD];
	size_t n;

	p[0] = kind;
	memcpy(p + 1, data, len);
	if (l->outpos == l->outlen)
		l->outpos = l->outlen = 0;
	if (l->fd < 0 || l->outlen)
		return;
	n = pack(p, 1 + len, l->out + 2);
	l->out[0] = n >> 8, l->out[1] = n;
	l->outlen = n + 2;
}

static int
flush(struct link *l)
{
	ssize_t n;

	while (l->outpos < l->outlen) {
		if ((n = send(l->fd, l->out + l->outpos, l->outlen - l->outpos, MSG_DONTWAIT | MSG_NOSIGNAL)) <= 0)
			return n < 0 && (errno == EAGAIN || errno == EINTR);
		l->outpos += n;
	}
	return 1;
}

static void
taken(size_t n)
{
	queued -= n;
	memmove(queue, queue + n, queued);
}

static void
send_chunk(struct chunk *c, uint32_t n)
{
	unsigned char p[4 + PIECE];

	p[0] = n >> 24, p[1] = n >> 16, p[2] = n >> 8, p[3] = n;
	memcpy(p + 4, c->data, c->len);
	c->again += c->at != 0;
	c->at = now;
	c->lost = 0;
	say('d', p, 4 + c->len);
}

static void
measure(void)
{
	static int speeds[SPAN / 100], at;
	static long long half;
	long long least;
	int i, best = 0;

	if (now - counted < 100)
		return;
	speeds[at++ % (SPAN / 100)] = passed * 100 / (now - counted);
	counted = now;
	passed = 0;
	if (now - half > 30000) {
		half = now;
		shortest[1] = shortest[0];
		shortest[0] = LONGEST;
	}
	for (i = 0; i < SPAN / 100; i++)
		if (speeds[i] > best)
			best = speeds[i];
	least = shortest[0] < shortest[1] ? shortest[0] : shortest[1];
	room = 16 + 2 * best * (least < 20 ? 20 : least) / 100;
	if (room > WINDOW / 2)
		room = WINDOW / 2;
}

static void
press(void)
{
	struct chunk *c;
	uint32_t i;
	int flying = 0, burst = 32;

	measure();
	for (i = base; i != next; i++) {
		c = &window[i % WINDOW];
		c->lost |= !c->done && now - c->at > rto;
		flying += !c->done && !c->lost;
	}
	for (i = base; i != next && flying < room && burst; i++) {
		c = &window[i % WINDOW];
		if (c->done || !c->lost)
			continue;
		send_chunk(c, i);
		flying++;
		burst--;
	}
	while (queued && next - base < WINDOW && flying < room && burst--) {
		c = &window[next % WINDOW];
		memset(c, 0, sizeof *c);
		c->len = queued < PIECE ? queued : PIECE;
		memcpy(c->data, queue, c->len);
		taken(c->len);
		given += c->len;
		send_chunk(c, next++);
		flying++;
	}
}

static void
settle(uint32_t i, uint32_t *top)
{
	struct chunk *c = &window[i % WINDOW];

	if (c->done)
		return;
	c->done = 1;
	if (!c->again) {
		trip = trip ? (7 * trip + now - c->at) / 8 : now - c->at;
		rto = trip * 2 + 100;
		if (now - c->at < shortest[0])
			shortest[0] = now - c->at;
	}
	passed++;
	confirmed += c->len;
	if ((int32_t)(i - *top) > 0)
		*top = i;
}

static void
acknowledged(const unsigned char *p, size_t len)
{
	uint32_t upto, i, top = base;
	struct chunk *c;

	if (len != 4 + WINDOW / 8)
		return;
	upto = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
	if (upto - base > next - base)
		return;
	for (i = base; i != upto; i++)
		settle(i, &top);
	for (i = 0; i < WINDOW && upto + i != next; i++)
		if (p[4 + i / 8] >> i % 8 & 1)
			settle(upto + i, &top);
	base = upto;
	for (i = base; i != next; i++) {
		c = &window[i % WINDOW];
		if (c->done || c->lost || (int32_t)(top - i) < 3 || now - c->at < trip)
			continue;
		c->lost = 1;
	}
}

static void
arrived(const unsigned char *data, size_t len)
{
	char size[24];
	unsigned w, h, r;

	got += len;
	for (; headed < HEAD && len; len--)
		fresh[headed++] = *data++;
	if (headed < HEAD)
		return;
	if (!whole) {
		w = fresh[2] << 8 | fresh[3], h = fresh[4] << 8 | fresh[5], r = fresh[6] << 8 | fresh[7];
		if (fresh[0] != 'c' || fresh[1] != 's' || w < 16 || h < 16 || w > WIDE || h > WIDE ||
		    w % 2 || h % 2 || !r || r > 60)
			quit("they sent pictures clove doesn't know");
		snprintf(size, sizeof size, "%u:%u", w, h);
		if (onto.pid && (w != wide || h != high)) {
			stop(&onto);
			feeding = 0;
		}
		wide = w, high = h, fps = r;
		whole = wide * high * 3 / 2;
		filled = full = 0;
		raw = need(realloc(raw, whole));
		feed = need(realloc(feed, whole));
		fresh = need(realloc(fresh, whole));
		start(&through, unpacker, size, "", "", 1);
	}
	if (queued + len > 2 * QUEUE)
		quit("the pictures came faster than they can be shown");
	memcpy(queue + queued, data, len);
	queued += len;
}

static void
again(void)
{
	stop(&through);
	queued = headed = whole = 0;
	full = 0;
	feeding = feeding && onto.pid;
	given = confirmed = got = probe = way = 0;
}

static void
lay(uint32_t n, const unsigned char *data, size_t len)
{
	struct chunk *c;

	if (n - base >= WINDOW || !len || len > PIECE)
		return;
	c = &window[n % WINDOW];
	if (c->done)
		return;
	memcpy(c->data, data, len);
	c->len = len;
	c->done = 1;
	for (; (c = &window[base % WINDOW])->done; base++) {
		c->done = 0;
		arrived(c->data, c->len);
	}
}

static void
answer(void)
{
	unsigned char p[4 + WINDOW / 8] = { 0 };
	int i;

	told = now;
	if (direct) {
		p[0] = base >> 24, p[1] = base >> 16, p[2] = base >> 8, p[3] = base;
		for (i = 0; i < WINDOW; i++)
			if (window[(base + i) % WINDOW].done)
				p[4 + i / 8] |= 1 << i % 8;
		say('a', p, sizeof p);
		return;
	}
	for (i = 0; i < 8; i++)
		p[i] = got >> (56 - 8 * i);
	put(&link_now, 'a', p, 8);
}

static void
connected(void)
{
	heard = now;
	if (!up)
		dprintf(line, "+\n");
	up = 1;
}

static void
told_about(const unsigned char *p, size_t len)
{
	if (len != 4 || p[0] >= KINDS)
		return;
	quality = p[0];
	loudly = p[1] == 1;
	tall = p[2] << 8 | p[3];
	if (wish == quality)
		wish = -1;
}

static void
choose(int kind)
{
	if (kind < 0 || kind >= KINDS || kind == quality)
		return;
	quality = kind;
	pace = direct || modes[quality].most < MIDDLE ? modes[quality].most : MIDDLE;
	turning = through.pid > 0;
}

static void
voice(const unsigned char *p, size_t len)
{
	static OpusDecoder *dec;
	static uint32_t after;
	static long long next_try;
	opus_int16 pcm[STEREO];
	uint32_t seq;
	size_t n;
	int i, k, lost;

	if (len < 4 || (!dec && !(dec = opus_decoder_create(48000, 2, NULL))))
		return;
	seq = (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
	if (mouth.pid && waitpid(mouth.pid, NULL, WNOHANG) == mouth.pid) {
		mouth.pid = 0;
		stop(&mouth);
	}
	if (!mouth.pid && now >= next_try) {
		next_try = now + 3000;
		if (split(&mouth, 0, direct ? 1 << 14 : 1 << 17)) {
			sound_play(0, !direct);
			_exit(0);
		}
	}
	for (p += 4, len -= 4; len > 2; p += n, len -= n, seq++) {
		n = p[0] << 8 | p[1];
		p += 2, len -= 2;
		if (!n || n > len)
			return;
		if (after && (int32_t)(seq - after) < 0)
			continue;
		lost = after && seq - after < 4 ? seq - after : 0;
		after = seq + 1;
		for (i = lost; i >= 0; i--) {
			if (opus_decode(dec, i ? NULL : p, i ? 0 : n, pcm, FRAME, 0) != FRAME)
				continue;
			for (k = 0; k < STEREO; k++)
				pcm[k] = pcm[k] * volume / 100;
			if (mouth.in >= 0 && !muted)
				(void)!write(mouth.in, pcm, sizeof pcm);
		}
	}
}

static void
listen_in(void)
{
	static OpusEncoder *enc;
	static opus_int16 pcm[STEREO];
	static size_t have;
	static long long next_try;
	static int still;
	unsigned char data[1000];
	ssize_t r = -1;
	int n, k;

	if (!*hear || muted || !up) {
		if (ears.pid)
			stop(&ears);
		have = noisy = 0;
		return;
	}
	if (!enc) {
		enc = need(opus_encoder_create(48000, 2, OPUS_APPLICATION_AUDIO, NULL));
		opus_encoder_ctl(enc, OPUS_SET_BITRATE(direct ? 96000 : 48000));
	}
	if (!ears.pid && now >= next_try) {
		next_try = now + 3000;
		have = 0;
		if (split(&ears, 0, 1 << 16)) {
			sound_tap(1, hear);
			_exit(0);
		}
	}
	while (ears.out >= 0 && (r = read(ears.out, (char *)pcm + have, sizeof pcm - have)) > 0) {
		if ((have += r) < sizeof pcm)
			continue;
		have = 0;
		for (k = 0; k < STEREO && !pcm[k]; k++)
			;
		still = k < STEREO ? 0 : still + 1;
		if (still > 10 || (n = opus_encode(enc, pcm, FRAME, data, sizeof data)) <= 0)
			continue;
		if (noisy + 6 + n > sizeof noise)
			noisy = 0;
		if (!noisy) {
			noise[0] = tone >> 24, noise[1] = tone >> 16, noise[2] = tone >> 8, noise[3] = tone;
			noisy = 4;
		}
		tone++;
		noise[noisy] = n >> 8, noise[noisy + 1] = n;
		memcpy(noise + noisy + 2, data, n);
		noisy += 2 + n;
		if (direct) {
			say('s', noise, noisy);
			noisy = 0;
		}
	}
	if (!r)
		stop(&ears);
}

static void
report(int show)
{
	static long long last;
	static unsigned long long then;
	unsigned long long all = show ? confirmed : got;
	unsigned char p[4] = { quality, *hear && !muted, tall >> 8, tall };
	int sound = !(show ? *hear : loudly) ? 0 : muted ? 2 : 1;

	if (now - last < 1000)
		return;
	if (up) {
		dprintf(line, "*%d %d %d %d %d %d\n", quality, tall, (int)((frames * 1000 + 500) / (now - last)),
		    all > then ? (int)((all - then) * 8 / (now - last)) : 0, sound, volume);
		if (show)
			direct ? say('p', p, sizeof p) : put(&link_now, 'p', p, sizeof p);
		else if (wish >= 0)
			*p = wish, direct ? say('q', p, 1) : put(&link_now, 'q', p, 1);
	}
	last = now;
	then = all;
	frames = 0;
}

static void
packets(int show)
{
	unsigned char p[SEALED], q[SEALED];
	struct sockaddr_in src;
	socklen_t size = sizeof src;
	uint32_t seq;
	ssize_t n;
	size_t len;
	int some = 0, i;

	for (i = 0; i < 256 && (n = recvfrom(udp, p, sizeof p, MSG_DONTWAIT, (struct sockaddr *)&src, &size)) >= 0; i++) {
		if (!(len = unpack(p, n, q, &seq)))
			continue;
		connected();
		if (seq > latest) {
			latest = seq;
			to = src;
			if (show && q[0] == 'a')
				acknowledged(q + 1, len - 1);
			else if (show && q[0] == 'q' && len == 2)
				choose(q[1]);
			else if (!show && q[0] == 'p')
				told_about(q + 1, len - 1);
		}
		if (!show && q[0] == 's')
			voice(q + 1, len - 1);
		if (!show && q[0] == 'd' && len > 5) {
			lay((uint32_t)q[1] << 24 | q[2] << 16 | q[3] << 8 | q[4], q + 5, len - 5);
			some = 1;
		}
	}
	if (some)
		answer();
}

static int
record(struct link *l, unsigned char *out, size_t *len)
{
	size_t want;
	uint32_t seq;
	ssize_t n;
	char c;

	while (!l->named) {
		if ((n = recv(l->fd, &c, 1, MSG_DONTWAIT)) <= 0)
			return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : -1;
		l->named = c == '\n';
		l->at = now;
	}
	for (;;) {
		want = l->inlen < 2 ? 2 : 2 + (l->in[0] << 8 | l->in[1]);
		if (want > 2 && (want < 2 + 5 + TAG || want > sizeof l->in))
			return -1;
		if (want > 2 && l->inlen == want)
			break;
		if ((n = recv(l->fd, l->in + l->inlen, want - l->inlen, MSG_DONTWAIT)) <= 0)
			return n < 0 && (errno == EAGAIN || errno == EINTR) ? 0 : -1;
		l->inlen += n;
		if (l->inlen == 2 && !l->in[0] && !l->in[1])
			return -1;
	}
	l->inlen = 0;
	if (!(*len = unpack(l->in + 2, want - 2, out, &seq)) || seq <= latest)
		return -1;
	latest = seq;
	return 1;
}

static void
meet(void)
{
	static long long next_try;
	unsigned char p[RECORD];
	size_t len;
	int n;

	if (now < next_try)
		return;
	hang(&link_now);
	again();
	if ((link_now.fd = net_meet(theirs)) < 0) {
		now = clock_ms();
		next_try = now + 3000;
		return;
	}
	now = heard = clock_ms();
	next_try = now + 1000;
	link_now.named = 1;
	put(&link_now, 'h', p, 0);
	if (flush(&link_now))
		while (clock_ms() < heard + 20000) {
			struct pollfd f = { link_now.fd, POLLIN, 0 };

			(void)poll(&f, 1, 1000);
			if ((n = record(&link_now, p, &len)) < 0)
				break;
			if (n && p[0] == 'h') {
				now = clock_ms();
				connected();
				return;
			}
		}
	hang(&link_now);
	now = clock_ms();
}

static void
stream(int show)
{
	unsigned char p[SEALED];
	size_t len;
	int n = 1, i, some = 0;

	if (!show && link_next.fd >= 0 && (n = record(&link_next, p, &len))) {
		if (n > 0 && p[0] == 'h') {
			hang(&link_now);
			link_now = link_next;
			link_next.fd = -1;
			hang(&link_next);
			again();
			put(&link_now, 'h', p, 0);
			connected();
		} else {
			hang(&link_next);
		}
	}
	if (link_next.fd >= 0 && link_next.named && now - link_next.at > 25000)
		hang(&link_next);
	for (i = 0; link_now.fd >= 0 && i < 64 && (n = record(&link_now, p, &len)); i++) {
		if (n < 0) {
			hang(&link_now);
			break;
		}
		heard = now;
		if (show && p[0] == 'a' && len == 9) {
			unsigned long long all = 0;

			for (n = 1; n < 9; n++)
				all = all << 8 | p[n];
			if (all >= confirmed && all <= given)
				confirmed = all;
			if (probe && confirmed >= probe) {
				probed = now - probed + 1;
				if (!way || probed < way)
					way = probed < FAR ? probed : FAR;
				probe = 0;
			}
		} else if (show && p[0] == 'q' && len == 2) {
			choose(p[1]);
		} else if (!show && p[0] == 'p') {
			told_about(p + 1, len - 1);
		} else if (!show && p[0] == 's') {
			voice(p + 1, len - 1);
		} else if (!show && p[0] == 'd') {
			arrived(p + 1, len - 1);
			some = 1;
		}
	}
	if (link_now.fd >= 0 && some && now - told > 200)
		answer();
	if (link_now.fd >= 0 && !flush(&link_now))
		hang(&link_now);
}

static void
pour(void)
{
	size_t n;

	while (link_now.fd >= 0 && (queued || noisy) && link_now.outpos == link_now.outlen) {
		if (noisy) {
			put(&link_now, 's', noise, noisy);
			noisy = 0;
			if (!flush(&link_now))
				hang(&link_now);
			continue;
		}
		n = queued < RECORD - 1 ? queued : RECORD - 1;
		put(&link_now, 'd', queue, n);
		taken(n);
		given += n;
		if (!probe) {
			probe = given;
			probed = now;
		}
		if (!flush(&link_now))
			hang(&link_now);
	}
}

static void
swap(unsigned char **a, unsigned char **b)
{
	unsigned char *c = *a;

	*a = *b;
	*b = c;
}

static void
film(void)
{
	char size[160], rate[12];

	fps = 30;
	snprintf(rate, sizeof rate, "%d", fps);
	if (wide)
		snprintf(size, sizeof size, "scale=%zu:%zu:force_original_aspect_ratio=decrease,"
		    "pad=%zu:%zu:(ow-iw)/2:(oh-ih)/2", wide, high, wide, high);
	else
		snprintf(size, sizeof size, "scale=w='min(%d,iw)':h='min(%d,ih)':"
		    "force_original_aspect_ratio=decrease:force_divisible_by=2", WIDE, HIGH);
	start(&from, recorder, source, size, rate, 0);
	close(from.in);
	from.in = -1;
	filled = 0;
	*title = 0;
	filmed = 1;
}

static void
refilm(void)
{
	static long long next_try;
	char s[sizeof same];

	stop(&from);
	if (*source != '0')
		quit(wide ? "your screen can't be recorded anymore" : "your screen can't be recorded. "
		    "that needs ffmpeg with x11grab");
	if (now < next_try)
		return;
	next_try = now + 1000;
	if (!screen_read(windows, source, s, sizeof s) || !*s || strcmp(s, same))
		quit("that window is closed");
	if (!broken)
		dprintf(line, "!that window can't be seen right now, so they don't see anything new\n");
	broken = 1;
	film();
}

static void
watch(void)
{
	static char top[256];
	static size_t n;
	static int body;
	unsigned w, h;
	ssize_t r;
	char *s;

	while (from.out >= 0) {
		if (!*title || !body) {
			if ((r = read(from.out, top + n, 1)) == 1) {
				if (top[n] != '\n' && ++n < sizeof top - 1)
					continue;
				top[n] = 0;
				n = 0;
				if (!*title) {
					w = (s = strstr(top, " W")) ? strtoul(s + 2, NULL, 10) : 0;
					h = (s = strstr(top, " H")) ? strtoul(s + 2, NULL, 10) : 0;
					if (strncmp(top, "YUV4MPEG2 ", 10) || w < 16 || h < 16 || w > WIDE ||
					    h > HIGH || w % 2 || h % 2 || (wide && (w != wide || h != high)))
						quit("your screen has a size clove can't show");
					if (!wide) {
						wide = w, high = h;
						raw = need(realloc(raw, w * h * 3 / 2));
						fresh = need(realloc(fresh, w * h * 3 / 2));
						feed = need(realloc(feed, w * h * 3 / 2));
					}
					strcpy(title, "on");
				} else {
					if (strncmp(top, "FRAME", 5))
						quit("the recorder said something odd");
					body = 1;
					filled = 0;
				}
				continue;
			}
		} else if ((r = read(from.out, raw + filled, wide * high * 3 / 2 - filled)) > 0) {
			if ((filled += r) < wide * high * 3 / 2)
				continue;
			body = 0;
			filled = 0;
			if (broken)
				dprintf(line, "!that window can be seen again\n");
			broken = 0;
			if (now < due)
				continue;
			due = now + 1000 / modes[quality].fps - 500 / fps;
			swap(&raw, &fresh);
			full = 1;
			seen++;
			return;
		}
		if (r < 0 && (errno == EAGAIN || errno == EINTR))
			return;
		n = body = 0;
		stop(&from);
	}
}

static void
adjust(void)
{
	static long long since, calm, patience = 30000;
	static unsigned long long then;
	int most = direct || modes[quality].most < MIDDLE ? modes[quality].most : MIDDLE;
	long long speed;

	if (now < since || !since || then > confirmed) {
		since = since && then <= confirmed ? since : now;
		then = confirmed;
		seen = taking = 0;
	}
	if (now - since < 2000)
		return;
	speed = (confirmed - then) * 8 / (now - since);
	if (taking < seen * 7 / 10 && pace > LEAST) {
		if (now - calm < 5000 && patience < 120000)
			patience *= 2;
		pace = (speed < pace ? speed * 8 : pace * 7LL) / 10;
		pace = pace < LEAST ? LEAST : pace;
		turning = 1;
	} else if (taking < seen * 9 / 10 || speed < pace / 2) {
		calm = calm + 2000 < now ? calm + 2000 : now;
	} else if (now - calm > patience && pace < most) {
		pace = pace * 13 / 10 < most ? pace * 13 / 10 : most;
		turning = 1;
	}
	calm = turning ? now : calm;
	since = turning ? now + 1000 : now;
	then = confirmed;
	seen = taking = 0;
}

static void
pack_in(void)
{
	char size[24], small[24], much[24];

	tall = high < (size_t)modes[quality].high ? (int)high : modes[quality].high;
	if (quality == SMOOTH && pace < MIDDLE)
		tall /= 2;
	tall = tall < 16 ? 16 : tall & ~1;
	snprintf(size, sizeof size, "%zux%zu", wide, high);
	snprintf(small, sizeof small, "%zu:%d", wide * tall / high < 16 ? 16 : wide * tall / high & ~(size_t)1, tall);
	snprintf(much, sizeof much, "%d %dk", modes[quality].fps, pace);
	start(&through, packer, size, small, much, 0);
	turning = feeding = 0;
	drain = 1;
}

static void
squeeze(void)
{
	unsigned char head[IVF];
	size_t all = wide * high * 3 / 2, may;
	ssize_t n = 1;

	if (!through.pid && wide) {
		pace = direct || modes[quality].most < MIDDLE ? modes[quality].most : MIDDLE;
		pack_in();
		queue[0] = 'c', queue[1] = 's', queue[2] = wide >> 8, queue[3] = wide,
		    queue[4] = high >> 8, queue[5] = high, queue[6] = 0, queue[7] = fps;
		queued = HEAD;
		skip = 0;
	}
	adjust();
	may = direct ? (size_t)room * PIECE : (size_t)(pace * ((way ? way : LONGEST) + SPARE) / 8);
	may = drain ? 1 : may < ROOM ? ROOM : may;
	if (!feeding && !turning && full && queued + given - confirmed < may) {
		swap(&fresh, &feed);
		full = 0;
		feeding = 1;
		fed = drain = 0;
		taking++;
		frames++;
	}
	while (feeding && (n = write(through.in, feed + fed, all - fed)) > 0)
		if ((fed += n) == all)
			feeding = 0;
	if (turning && !feeding && through.in >= 0) {
		close(through.in);
		through.in = -1;
	}
	while (skip && (n = read(through.out, head, skip)) > 0)
		skip -= n;
	while (!skip && queued < QUEUE && (n = read(through.out, queue + queued, QUEUE - queued)) > 0)
		queued += n;
	if (queued < QUEUE && !n) {
		if (!turning)
			quit("the pictures can't be made smaller. that needs ffmpeg with libvpx");
		stop(&through);
		pack_in();
		skip = IVF;
	}
}

static void
expand(void)
{
	size_t all = wide * high * 3 / 2;
	ssize_t n = 1;

	while (through.in >= 0 && queued && (n = write(through.in, queue, queued)) > 0)
		taken(n);
	while (through.out >= 0 && (n = read(through.out, raw + filled, whole - filled)) != 0) {
		if (n < 0)
			break;
		if ((filled += n) < whole)
			continue;
		filled = 0;
		swap(&raw, &fresh);
		full = 1;
	}
	if (through.out >= 0 && !n)
		quit("their pictures can't be read");
	if (full && !feeding) {
		leadlen = led = fed = 0;
		if (!onto.pid) {
			start(&onto, monitor, title, "", "", 0);
			leadlen = snprintf(lead, sizeof lead, "YUV4MPEG2 W%zu H%zu F%d:1 Ip A1:1 C420jpeg\n",
			    wide, high, fps);
		}
		leadlen += snprintf(lead + leadlen, sizeof lead - leadlen, "FRAME\n");
		swap(&fresh, &feed);
		full = 0;
		feeding = 1;
	}
	while (feeding) {
		n = led < leadlen ? write(onto.in, lead + led, leadlen - led) :
		    write(onto.in, feed + fed, all - fed);
		if (n < 0 && errno != EAGAIN && errno != EINTR)
			quit("");
		if (n < 0)
			break;
		if (led < leadlen)
			led += n;
		else if ((fed += n) == all)
			feeding = 0;
		frames += !feeding;
	}
	if (onto.pid && waitpid(onto.pid, NULL, WNOHANG) == onto.pid) {
		onto.pid = 0;
		quit("");
	}
}

static void
obey(const char *s, int show)
{
	int n = atoi(s + 1);

	if (*s == 'm')
		muted = n;
	else if (*s == 'v')
		volume = n;
	else if (*s == 'q' && show)
		choose(n);
	else if (*s == 'q' && n < KINDS)
		wish = n;
}

static void
meeting(char *s, int show)
{
	char *at = s;

	if (show) {
		if (!(at = strchr(s, ' ')))
			quit("they sent a broken key");
		*at++ = 0;
		if (!unhex(theirkey, s, KEY))
			quit("they sent a broken key");
	}
	if (strlen(at) >= sizeof theirs || (direct && !net_address(&to, at)))
		quit("they sent a broken address");
	strcpy(theirs, at);
}

static int
orders(int show)
{
	static char s[ADDRESS + 200];
	static size_t n;
	char *end;
	ssize_t r = read(line, s + n, sizeof s - 1 - n);
	int met = 0;

	if (r <= 0)
		quit("");
	s[n += r] = 0;
	while ((end = strchr(s, '\n'))) {
		*end++ = 0;
		if (*s == '!') {
			obey(s + 1, show);
		} else {
			meeting(s, show);
			met = 1;
		}
		n -= end - s;
		memmove(s, end, n + 1);
	}
	if (met)
		OPENSSL_cleanse(s + n + 1, sizeof s - n - 1);
	return met;
}

static void
prepare(int show)
{
	char own[ADDRESS];

	if (direct) {
		if ((udp = net_direct(own, sizeof own)) < 0)
			quit(net_error);
		(void)setsockopt(udp, SOL_SOCKET, SO_RCVBUF, &(int){ QUEUE }, sizeof(int));
	} else if (!net_listen(own, sizeof own) && !net_listen(own, sizeof own)) {
		quit(net_error);
	}
	if (direct || !show)
		dprintf(line, "=%s\n", own);
}

static void
work(int show)
{
	struct pollfd p[9];
	int n, ready = 0;

	signal(SIGPIPE, SIG_IGN);
	now = clock_ms();
	queue = need(malloc(3 * QUEUE));
	fresh = need(malloc(HEAD));
	rto = 1000;
	if (show && *source == '0')
		(void)screen_read(windows, source, same, sizeof same);
	if (show && *source == 'p')
		film();
	if (!show || !direct)
		prepare(show);
	limit = clock_ms() + SETUP * 1000LL;
	if (!show && !direct)
		ready = 1;
	for (;;) {
		n = 0;
		p[n++] = (struct pollfd){ line, POLLIN, 0 };
		if (from.out >= 0)
			p[n++] = (struct pollfd){ from.out, POLLIN, 0 };
		if (through.in >= 0 && (show ? feeding : queued > 0))
			p[n++] = (struct pollfd){ through.in, POLLOUT, 0 };
		if (through.out >= 0 && (!show || queued < QUEUE))
			p[n++] = (struct pollfd){ through.out, POLLIN, 0 };
		if (onto.in >= 0)
			p[n++] = (struct pollfd){ onto.in, feeding ? POLLOUT : 0, 0 };
		if (ears.out >= 0)
			p[n++] = (struct pollfd){ ears.out, POLLIN, 0 };
		if (udp >= 0)
			p[n++] = (struct pollfd){ udp, POLLIN, 0 };
		if (link_now.fd >= 0)
			p[n++] = (struct pollfd){ link_now.fd,
			    POLLIN | (link_now.outpos < link_now.outlen ? POLLOUT : 0), 0 };
		if (link_next.fd >= 0)
			p[n++] = (struct pollfd){ link_next.fd, POLLIN, 0 };
		if (poll(p, n, direct && up && (queued || base != next) ? 10 : 100) < 0 && errno != EINTR)
			quit("the connection for the pictures broke");
		now = clock_ms();
		if (p[0].revents && orders(show)) {
			ready = 1;
			if (show && direct)
				prepare(show);
			now = clock_ms();
			limit = now + (direct ? PUNCH : SETUP) * 1000LL;
		}
		if (show)
			watch();
		if (!up && (!show || ready) && now > limit)
			quit(direct ? "no direct connection for the pictures" : "no connection for the pictures");
		if (!ready)
			continue;
		if (show && !from.pid && (up || *source != 'p'))
			filmed ? refilm() : film();
		if (direct) {
			packets(show);
			if (now - told >= (up ? 1000 : 200)) {
				told = now;
				if (!up)
					say('p', (const unsigned char *)"", 0);
				else if (!show)
					answer();
			}
		} else {
			if (show && link_now.fd < 0)
				meet();
			if (!show && link_next.fd < 0 && (link_next.fd = net_accept()) < 0)
				quit(net_error);
			stream(show);
			if (!show && link_now.fd >= 0 && now - told > 200)
				answer();
			if (link_now.fd >= 0 && now - heard > SILENCE * 1000LL)
				hang(&link_now);
		}
		if (show && up && (direct || link_now.fd >= 0))
			squeeze();
		if (show)
			listen_in();
		report(show);
		if (show && !direct)
			pour();
		if (show && direct && up)
			press();
		if (!show && (whole || onto.pid))
			expand();
		if (up && now - heard > (direct ? 1 : 4) * SILENCE * 1000LL)
			quit("the connection for the pictures is gone");
	}
}

static int
spawn(int show)
{
	int p[2], fd;
	char *s;
	const char *c;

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
	line = p[1];
	prctl(PR_SET_PDEATHSIG, SIGKILL);
	for (fd = 3; fd < 1024; fd++)
		if (fd != line && fd != net_warmed())
			close(fd);
	if (show)
		OPENSSL_cleanse(theirkey, KEY);
	for (s = title, c = peer; *c && *c != '@' && s + 3 < title + sizeof title; c++) {
		if (*c == '$')
			*s++ = '$';
		*s++ = *c;
	}
	*s = 0;
	if (show)
		*title = 0;
	net_forget();
	work(show);
	return 0;
}

static void
show(int new)
{
	static const char *const names[] = { "", "offering", "offered", "starting", "showing", "looking" };

	state = new;
	ui_share(peer, state == STARTING && !*source ? "opening" : names[state], label, hear, numbers);
}

static void
over(const char *why)
{
	if (wire >= 0)
		close(wire);
	wire = -1;
	waiting = 0;
	if (worker) {
		kill(worker, SIGKILL);
		waitpid(worker, NULL, 0);
	}
	worker = 0;
	memset(numbers, 0, sizeof numbers);
	*label = *hear = muted = 0;
	if (state && *why)
		ui_note(peer, why);
	if (state)
		show(IDLE);
	OPENSSL_cleanse(mykey, KEY);
	OPENSSL_cleanse(theirkey, KEY);
	*source = *theirs = 0;
}

int
share_on(void)
{
	return state && *source;
}

static int
have(const char *program)
{
	return screen_run("command -v \"$1\"", program, "");
}

int
share_ready(void)
{
	const char *who = call_live(&direct);

	if (!who)
		ui_note("", call_screenless());
	else if (state == OFFERED)
		ui_note(who, "they want to show you theirs, /watch looks at it");
	else if (state)
		ui_note(who, "you are looking at their screen, /watch closes it first");
	else if (getenv("WAYLAND_DISPLAY") || !getenv("DISPLAY"))
		ui_note(who, "showing your screen only works on x11 for now");
	else if (!have("ffmpeg"))
		ui_note(who, "to show your screen you need ffmpeg");
	else
		return 1;
	return 0;
}

int
share_windows(char *out, size_t size)
{
	return screen_read(windows, NULL, out, size);
}

void
share_offer(const char *what, const char *name, const char *sound)
{
	char k[2 * KEY + 1], more[128];
	const char *who = call_live(&direct);

	if (!who || state) {
		ui_note("", who ? "one screen at a time" : "the call is over, nobody sees your screen");
		return;
	}
	if (strlen(what) >= sizeof source || (strcmp(what, "all") && strcmp(what, "part") &&
	    (strncmp(what, "0x", 2) || !what[2] || what[2 + strspn(what + 2, "0123456789abcdef")]))) {
		ui_note(who, "use: /screen all, /screen part, or /screen and the number of a window");
		return;
	}
	strcpy(source, what);
	snprintf(label, sizeof label, "%s", name);
	snprintf(hear, sizeof hear, "%s", sound);
	snprintf(peer, sizeof peer, "%s", who);
	*theirs = 0;
	if (RAND_bytes(mykey, KEY) != 1 || !spawn(1)) {
		over("could not start showing your screen");
		return;
	}
	state = OFFERING;
	hex(k, mykey, KEY);
	snprintf(more, sizeof more, " key='%s'", k);
	call_send("screen", more);
	OPENSSL_cleanse(k, sizeof k);
	OPENSSL_cleanse(more, sizeof more);
	show(OFFERING);
	ui_note(peer, "they are asked if they want to see your screen. /screen stops it");
}

void
share_watch(void)
{
	const char *who = call_live(&direct);

	if (state == STARTING || state == LOOKING) {
		share_stop("you don't look at their screen anymore");
		return;
	}
	if (!who || state != OFFERED) {
		ui_note("", "nobody shows you their screen");
		return;
	}
	if (!have("mpv") || !have("ffmpeg")) {
		ui_note(who, "to see their screen you need mpv and ffmpeg. install them, then /watch");
		return;
	}
	if (RAND_bytes(mykey, KEY) != 1 || !spawn(0)) {
		share_stop("could not open their screen");
		return;
	}
	show(STARTING);
	ui_note(peer, direct ? "opening their screen. /watch closes it" :
	    "opening their screen, over i2p this can take a minute. /watch closes it");
}

void
share_set(const char *what)
{
	int i, n = volume;

	if (state != SHOWING && state != LOOKING) {
		ui_note("", "nobody shows a screen right now");
		return;
	}
	for (i = 0; i < KINDS; i++)
		if (!strcmp(what, modes[i].name)) {
			dprintf(wire, "!q%d\n", i);
			return;
		}
	if (!strcmp(what, "mute")) {
		if (!numbers[4]) {
			ui_note(peer, *source ? "they only see it. to let them hear something, stop and show it again" :
			    "there is no sound with it");
			return;
		}
		muted = !muted;
		dprintf(wire, "!m%d\n", muted);
		numbers[4] = 1 + muted;
		show(state);
		return;
	}
	if (!strcmp(what, "louder"))
		n = volume + 10;
	else if (!strcmp(what, "quieter"))
		n = volume - 10;
	else if (*what && strlen(what) < 4 && !what[strspn(what, "0123456789")])
		n = atoi(what);
	else {
		ui_note("", "use: /stream smooth, sharp, light, mute, louder, quieter, or how loud from 0 to 100");
		return;
	}
	if (*source) {
		ui_note(peer, "how loud it is, they set on their side. /stream mute turns it off");
		return;
	}
	volume = n < 0 ? 0 : n > 100 ? 100 : n;
	dprintf(wire, "!v%d\n", volume);
	numbers[5] = volume;
	show(state);
}

void
share_stop(const char *why)
{
	if (!state)
		return;
	if (call_live(&direct))
		call_send("blind", "");
	over(why);
}

void
share_ended(void)
{
	over("");
}

void
share_heard(const char *from_who, const char *what, struct node *n)
{
	const char *a = node_attr(n, "address"), *k = node_attr(n, "key");

	if (!call_live(&direct)) {
		if (!strcmp(what, "screen"))
			call_send("blind", "");
		return;
	}
	if (!strcmp(what, "screen")) {
		if (state) {
			call_send("blind", "");
			ui_note(from_who, "wanted to show you their screen too");
			return;
		}
		if (!unhex(theirkey, k, KEY))
			return;
		snprintf(peer, sizeof peer, "%s", from_who);
		show(OFFERED);
		ui_note(peer, "wants to show you their screen, /watch opens it");
	} else if (!strcmp(what, "watch") && state == OFFERING && !*theirs && *a && strlen(a) < sizeof theirs &&
	    !strpbrk(a, " \n") && unhex(theirkey, k, KEY)) {
		strcpy(theirs, a);
		dprintf(wire, "%s %s\n", k, a);
		show(STARTING);
	} else if (!strcmp(what, "show") && state == STARTING && direct && !*theirs && *a &&
	    strlen(a) < sizeof theirs && !strpbrk(a, " \n")) {
		strcpy(theirs, a);
		dprintf(wire, "%s\n", a);
	} else if (!strcmp(what, "blind") && state) {
		over(state == OFFERING ? "they don't look at your screen" :
		    state == SHOWING ? "they stopped looking, nobody sees your screen now" :
		    "they don't show their screen anymore");
	}
}

int
share_fd(void)
{
	return wire;
}

void
share_tick(void)
{
	char k[2 * KEY + 1], more[ADDRESS + 200], text[200], *end;
	ssize_t r = read(wire, wire_in + waiting, sizeof wire_in - 1 - waiting);
	int mine = *source != 0;

	if (r <= 0) {
		share_stop("showing the screen broke");
		return;
	}
	wire_in[waiting += r] = 0;
	while ((end = strchr(wire_in, '\n'))) {
		*end++ = 0;
		if (*wire_in == '=' && !strpbrk(wire_in, " '<&\"")) {
			hex(k, mykey, KEY);
			snprintf(more, sizeof more, mine ? " address='%s'%s" : " address='%s' key='%s'",
			    wire_in + 1, mine ? "" : k);
			call_send(mine ? "show" : "watch", more);
			OPENSSL_cleanse(k, sizeof k);
			OPENSSL_cleanse(more, sizeof more);
		} else if (*wire_in == '*') {
			if (sscanf(wire_in + 1, "%d %d %d %d %d %d", &numbers[0], &numbers[1], &numbers[2],
			    &numbers[3], &numbers[4], &numbers[5]) == 6)
				show(state);
		} else if (*wire_in == '+') {
			show(mine ? SHOWING : LOOKING);
			ui_note(peer, mine ? "they see your screen now. /screen stops it" :
			    "here is their screen, press f in it for fullscreen. /watch closes it");
		} else if (*wire_in == '!') {
			ui_note(peer, wire_in + 1);
		} else if (*wire_in == '-') {
			snprintf(text, sizeof text, "%.190s", wire_in[1] ? wire_in + 1 : mine ?
			    "nobody sees your screen anymore" : "you don't look at their screen anymore");
			share_stop(text);
			return;
		}
		waiting -= end - wire_in;
		memmove(wire_in, end, waiting + 1);
	}
}
