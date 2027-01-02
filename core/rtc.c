#include <arpa/inet.h>
#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/srtp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "net.h"
#include "rtc.h"
#include "srtp.h"
#include "stun.h"

enum { PAIRS = 24, PACE = 50, RTO = 500, TRIES = 7, GATHER = 8000, PATIENCE = 600, FRESH = 5000,
	GONE = 30000, KEEP = 240, ROOM = 1200, REPORT = 5000, MASTER = SRTP_KEY + SRTP_SALT,
	PROMPT = 110, REFLEX = 100, FIRST_NUMBER = 0x4000 };
enum { WAITING, ASKED, WORKS, FAILED };

struct task {
	struct sockaddr_in to;
	unsigned char id[12];
	long long due;
	int what, tries, number, refused, done;
};

struct pair {
	struct sockaddr_in to;
	unsigned long rank;
	unsigned char id[12];
	long long due, heard;
	int state, tries, pick, wanted, soon;
	struct task permit, channel;
};

char rtc_error[160];
void (*rtc_sound)(const unsigned char *p, size_t n, uint32_t at, uint32_t who);

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct pair pairs[PAIRS];
static struct task home;
static struct sockaddr_in server, relayed, out;
static struct srtp sending, receiving;
static SSL_CTX *ctx;
static SSL *ssl;
static unsigned char tie[8], realkey[16], mixing[RTC_MIX], wantprint[32];
static char name[9], pass[25], theirname[260], theirpass[260], user[520], userpass[520],
    realm[768], nonce[768], ownprint[100];
static long long begun, paced, first, reported, heardreport;
static int sock = -1, relaying, calling, serving, met, picked = -1, ready, dead, left, mixed, number,
    forged, kind;
static uint32_t ssrc, lastreport;
static uint16_t seq;
static unsigned long sentpackets, sentbytes, want, gone, wantbefore, gonebefore;
static uint32_t theirssrc, highest, jitter, arrival, sentat;

static long long
now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static int
over(const char *why)
{
	if (!dead)
		snprintf(rtc_error, sizeof rtc_error, "%s", why);
	dead = 1;
	return 0;
}

static int
same(const struct sockaddr_in *a, const struct sockaddr_in *b)
{
	return a->sin_addr.s_addr == b->sin_addr.s_addr && a->sin_port == b->sin_port;
}

static void
post(const void *p, size_t n, const struct sockaddr_in *to)
{
	(void)sendto(sock, p, n, 0, (const struct sockaddr *)to, sizeof *to);
}

static void
carry(const unsigned char *p, size_t n, const struct sockaddr_in *to, int channel)
{
	unsigned char q[STUN_MAX], id[12];
	size_t len;

	if (!relaying) {
		post(p, n, to);
	} else if (channel && n + 4 <= sizeof q) {
		q[0] = channel >> 8, q[1] = channel, q[2] = n >> 8, q[3] = n;
		memcpy(q + 4, p, n);
		post(q, n + 4, &server);
	} else if (RAND_bytes(id, sizeof id) == 1) {
		len = stun_begin(q, STUN_SEND | STUN_SAY, id);
		len = stun_address(q, len, STUN_PEER, to);
		if ((len = stun_add(q, len, STUN_BYTES, p, n)))
			post(q, len, &server);
	}
}

static int
channel(const struct pair *p)
{
	return p->channel.done ? p->channel.number : 0;
}

static void
deliver(const unsigned char *p, size_t n)
{
	struct sockaddr_in to;
	int via;

	pthread_mutex_lock(&lock);
	to = out;
	via = number;
	pthread_mutex_unlock(&lock);
	if (picked >= 0)
		carry(p, n, &to, via);
}

static void
request(struct task *t, int what, long long when)
{
	t->what = what;
	t->due = when;
	t->tries = 0;
	if (RAND_bytes(t->id, sizeof t->id) != 1)
		over("no random numbers");
}

static void
ask(struct task *t, int close)
{
	static const unsigned char udp[4] = { 17 };
	unsigned char p[STUN_MAX], c[4] = { t->number >> 8, t->number };
	size_t n = stun_begin(p, t->what, t->id);

	if (t->what == STUN_ALLOCATE)
		n = stun_add(p, n, STUN_TRANSPORT, udp, sizeof udp);
	else if (t->what == STUN_REFRESH)
		n = stun_number(p, n, STUN_LIFETIME, close ? 0 : 600);
	else
		n = stun_address(p, t->what == STUN_CHANNEL ?
		    stun_add(p, n, STUN_NUMBER, c, sizeof c) : n, STUN_PEER, &t->to);
	if (*nonce) {
		n = stun_add(p, n, STUN_USER, user, strlen(user));
		n = stun_add(p, n, STUN_REALM, realm, strlen(realm));
		n = stun_add(p, n, STUN_NONCE, nonce, strlen(nonce));
		n = stun_sign(p, n, realkey, sizeof realkey);
	}
	if (n)
		post(p, n, &server);
}

static int
text(const unsigned char *p, size_t n, int what, char *to, size_t size)
{
	size_t len;
	const unsigned char *v = stun_get(p, n, what, &len);

	if (!v || !len || len >= size || memchr(v, 0, len))
		return 0;
	memcpy(to, v, len);
	to[len] = 0;
	return 1;
}

static int
newrealm(const unsigned char *p, size_t n)
{
	EVP_MD_CTX *c;
	int ok;

	if (!text(p, n, STUN_NONCE, nonce, sizeof nonce) ||
	    (!text(p, n, STUN_REALM, realm, sizeof realm) && !*realm))
		return 0;
	c = EVP_MD_CTX_new();
	ok = c && EVP_DigestInit_ex(c, EVP_md5(), NULL) == 1 &&
	    EVP_DigestUpdate(c, user, strlen(user)) == 1 && EVP_DigestUpdate(c, ":", 1) == 1 &&
	    EVP_DigestUpdate(c, realm, strlen(realm)) == 1 && EVP_DigestUpdate(c, ":", 1) == 1 &&
	    EVP_DigestUpdate(c, userpass, strlen(userpass)) == 1 &&
	    EVP_DigestFinal_ex(c, realkey, NULL) == 1;
	EVP_MD_CTX_free(c);
	return ok;
}

static void
allowed(struct pair *p)
{
	struct pair *o;

	for (o = pairs; o < pairs + PAIRS && o->rank; o++)
		if (o->to.sin_addr.s_addr == p->to.sin_addr.s_addr)
			o->permit.done = 1;
}

static void
settled(struct task *t, const unsigned char *p, size_t n, struct pair *pair)
{
	size_t len;
	const unsigned char *v = stun_get(p, n, STUN_LIFETIME, &len);
	unsigned long life = v && len == 4 ? (unsigned long)v[0] << 24 | v[1] << 16 |
	    v[2] << 8 | v[3] : 600;

	t->refused = 0;
	if (t == &home) {
		if (t->what == STUN_ALLOCATE && !stun_where(p, n, STUN_RELAYED, &relayed)) {
			over("the relay of your server gave no address");
			return;
		}
		life = life > 3600 ? 3600 : life;
		t->done = 1;
		request(t, STUN_REFRESH, now() + 1000LL * (life > 120 ? life - 60 : life / 2 + 1));
		return;
	}
	t->done = 1;
	if (t == &pair->permit)
		allowed(pair);
	else if (picked == pair - pairs) {
		pthread_mutex_lock(&lock);
		number = channel(pair);
		pthread_mutex_unlock(&lock);
	}
	request(t, t->what, now() + KEEP * 1000);
}

static int
answered(struct task *t, const unsigned char *p, size_t n, int type, struct pair *pair)
{
	char why[80];
	int code;

	if (!t->what || memcmp(t->id, p + 8, sizeof t->id) || (type & 0xf) != t->what)
		return 0;
	if (type & STUN_OK && (type & STUN_NO) != STUN_NO) {
		if (stun_signed(p, n, realkey, sizeof realkey))
			settled(t, p, n, pair);
		return 1;
	}
	code = stun_error(p, n);
	if ((code == 438 || (code == 401 && !*nonce)) && t->refused++ < 4 && newrealm(p, n)) {
		request(t, t->what, now());
	} else if (t == &home) {
		snprintf(why, sizeof why, "the relay of your server said no (%d)", code);
		over(why);
	} else {
		t->what = 0;
		if (t == &pair->permit && !t->done)
			pair->state = FAILED;
	}
	return 1;
}

static unsigned long long
rank(const struct pair *p)
{
	unsigned long long mine = (relaying ? 0UL : (unsigned long)REFLEX << 24) | 0xffffff,
	    theirs = p->rank;

	return (mine < theirs ? mine : theirs) << 32 | (mine > theirs ? mine : theirs) << 1 |
	    (calling ? mine > theirs : theirs > mine);
}

static struct pair *
find(const struct sockaddr_in *a)
{
	struct pair *p;

	for (p = pairs; p < pairs + PAIRS && p->rank; p++)
		if (same(&p->to, a))
			return p;
	return NULL;
}

static struct pair *
meet(const struct sockaddr_in *a, unsigned long priority)
{
	struct pair *p = find(a), *o;

	if (p)
		return p;
	for (p = pairs; p < pairs + PAIRS && p->rank; p++)
		;
	if (p == pairs + PAIRS || !priority || priority > 0x7fffffff)
		return NULL;
	memset(p, 0, sizeof *p);
	p->to = *a;
	p->rank = priority;
	p->permit.to = p->channel.to = *a;
	p->channel.number = FIRST_NUMBER + (p - pairs);
	if (relaying) {
		for (o = pairs; o < p; o++)
			p->permit.done |= o->permit.done &&
			    o->to.sin_addr.s_addr == a->sin_addr.s_addr;
		if (!p->permit.done)
			request(&p->permit, STUN_PERMIT, now());
	} else {
		p->permit.done = 1;
	}
	return p;
}

static void
check(struct pair *p)
{
	unsigned char q[STUN_MAX];
	char who[sizeof theirname + sizeof name + 1];
	size_t n = stun_begin(q, STUN_BIND, p->id);

	snprintf(who, sizeof who, "%s:%s", theirname, name);
	n = stun_add(q, n, STUN_USER, who, strlen(who));
	n = stun_number(q, n, STUN_PRIORITY, (unsigned long)PROMPT << 24 | 0xffffff);
	n = stun_add(q, n, calling ? STUN_CONTROLLING : STUN_CONTROLLED, tie, sizeof tie);
	if (calling && p->pick)
		n = stun_add(q, n, STUN_USE, NULL, 0);
	n = stun_mark(q, stun_sign(q, n, theirpass, strlen(theirpass)));
	if (n)
		carry(q, n, &p->to, channel(p));
}

static void
again(struct pair *p)
{
	p->state = WAITING;
	p->tries = 0;
	p->soon = 1;
}

static void
choose(struct pair *p)
{
	struct pair *was = picked >= 0 ? &pairs[picked] : NULL;

	if (was == p || (was && rank(was) >= rank(p) && now() - was->heard < 3 * FRESH))
		return;
	p->due = now() + FRESH;
	if (relaying && !p->channel.what)
		request(&p->channel, STUN_CHANNEL, now());
	pthread_mutex_lock(&lock);
	out = p->to;
	number = channel(p);
	picked = p - pairs;
	pthread_mutex_unlock(&lock);
}

static void
shake(void)
{
	unsigned char p[STUN_MAX], keys[2 * MASTER], full[64];
	const unsigned char *c = keys, *s = keys + SRTP_KEY, *cs = s + SRTP_KEY,
	    *ss = cs + SRTP_SALT;
	unsigned len;
	int n, r;

	if (!ssl || picked < 0 || dead)
		return;
	ERR_clear_error();
	if (!ready && (r = SSL_do_handshake(ssl)) == 1) {
		if (!SSL_get_selected_srtp_profile(ssl) || SSL_export_keying_material(ssl, keys,
		    sizeof keys, "EXTRACTOR-dtls_srtp", 19, NULL, 0, 0) != 1)
			over("their app can't encrypt sound the way clove does");
		else if (mixed && (!HMAC(EVP_sha512(), mixing, sizeof mixing, keys, sizeof keys,
		    full, &len) || len < sizeof keys))
			over("the keys could not be made");
		if (mixed)
			memcpy(keys, full, sizeof keys);
		if (!dead && (!srtp_keys(&sending, serving ? s : c, serving ? ss : cs) ||
		    !srtp_keys(&receiving, serving ? c : s, serving ? cs : ss)))
			over("the keys could not be made");
		OPENSSL_cleanse(keys, sizeof keys);
		OPENSSL_cleanse(full, sizeof full);
		reported = now();
		ready = !dead;
	} else if (!ready) {
		r = SSL_get_error(ssl, r);
		if (r != SSL_ERROR_WANT_READ && r != SSL_ERROR_WANT_WRITE)
			over(forged ? "the call was not with the device you verified, stopped. "
			    "somebody in between tried to listen" : "the keys could not be agreed on");
	} else if (SSL_read(ssl, p, sizeof p) <= 0 && SSL_get_shutdown(ssl) & SSL_RECEIVED_SHUTDOWN) {
		left = 1;
		over("they hung up");
	}
	while ((n = BIO_read(SSL_get_wbio(ssl), p, sizeof p)) > 0)
		deliver(p, n);
}

static int
judge(X509_STORE_CTX *c, void *arg)
{
	unsigned char print[EVP_MAX_MD_SIZE];
	X509 *x = X509_STORE_CTX_get0_cert(c);
	unsigned n = 0;

	(void)arg;
	forged = !x || X509_digest(x, EVP_sha256(), print, &n) != 1 || n != sizeof wantprint ||
	    CRYPTO_memcmp(print, wantprint, n);
	X509_STORE_CTX_set_error(c, forged ? X509_V_ERR_CERT_REJECTED : X509_V_OK);
	return !forged;
}

static void
secure(void)
{
	BIO *in, *back;

	if (ssl || !met || picked < 0)
		return;
	in = BIO_new(BIO_s_dgram_mem());
	back = BIO_new(BIO_s_dgram_mem());
	if (!in || !back || !(ssl = SSL_new(ctx))) {
		BIO_free(in);
		BIO_free(back);
		over("no memory");
		return;
	}
	SSL_set_bio(ssl, in, back);
	SSL_set_options(ssl, SSL_OP_NO_QUERY_MTU | SSL_OP_NO_RENEGOTIATION);
	(void)DTLS_set_link_mtu(ssl, ROOM);
	serving ? SSL_set_accept_state(ssl) : SSL_set_connect_state(ssl);
	shake();
}

static void
checked(struct pair *p, const struct sockaddr_in *from, const unsigned char *q, size_t n, int ok)
{
	int code = ok ? 0 : stun_error(q, n);

	if (!same(&p->to, from) || !stun_signed(q, n, theirpass, strlen(theirpass)))
		return;
	if (ok) {
		p->heard = now();
		if (p->state != WORKS && !first)
			first = now();
		p->state = WORKS;
		if (calling ? p->pick : p->wanted)
			choose(p);
		return;
	}
	if (code == 487) {
		calling = !calling;
		if (RAND_bytes(tie, sizeof tie) != 1)
			over("no random numbers");
		again(p);
	} else if (p - pairs != picked) {
		p->state = FAILED;
	}
}

static void
greeted(const struct sockaddr_in *from, const unsigned char *q, size_t n)
{
	unsigned char r[STUN_MAX];
	const unsigned char *v, *theirs;
	struct pair *p;
	unsigned long priority;
	size_t len, size = strlen(name);
	int clash, lower;

	v = stun_get(q, n, STUN_USER, &len);
	if (!v || len <= size || memcmp(v, name, size) || v[size] != ':' ||
	    !stun_signed(q, n, pass, strlen(pass)) || (met && (len - size - 1 !=
	    strlen(theirname) || memcmp(v + size + 1, theirname, strlen(theirname)))))
		return;
	theirs = stun_get(q, n, calling ? STUN_CONTROLLING : STUN_CONTROLLED, &len);
	clash = theirs && len == sizeof tie;
	if (clash) {
		lower = memcmp(tie, theirs, sizeof tie) < 0;
		if (calling != lower) {
			len = stun_begin(r, STUN_BIND | STUN_NO, q + 8);
			len = stun_add(r, len, STUN_ERROR, "\0\0\4\x57role conflict", 17);
			len = stun_mark(r, stun_sign(r, len, pass, strlen(pass)));
			carry(r, len, from, 0);
			return;
		}
		calling = !calling;
	}
	len = stun_begin(r, STUN_BIND | STUN_OK, q + 8);
	len = stun_address(r, len, STUN_MAPPED, from);
	len = stun_mark(r, stun_sign(r, len, pass, strlen(pass)));
	carry(r, len, from, 0);
	v = stun_get(q, n, STUN_PRIORITY, &len);
	priority = v && len == 4 ? (unsigned long)v[0] << 24 | v[1] << 16 | v[2] << 8 | v[3] : 1;
	if (!(p = meet(from, priority)))
		return;
	if (!calling && stun_get(q, n, STUN_USE, &len))
		p->wanted = 1;
	if (p->state == ASKED) {
		p->due = 0;
		p->tries = 1;
	} else if (p->state != WORKS) {
		again(p);
	} else if (p->wanted) {
		choose(p);
	}
}

static void
take(unsigned char *p, size_t n, const struct sockaddr_in *from)
{
	struct sockaddr_in peer;
	struct pair *o;
	size_t head, size;
	const unsigned char *v;
	uint32_t at, came, who;
	int32_t skew;
	int type, i;

	if (!n)
		return;
	if (*p < 4) {
		if ((type = stun_type(p, n)) < 0)
			return;
		if (relaying && same(from, &server)) {
			if (type == (STUN_DATA | STUN_SAY)) {
				v = stun_get(p, n, STUN_BYTES, &size);
				if (v && size && stun_where(p, n, STUN_PEER, &peer) &&
				    !same(&peer, &server))
					take(p + (v - p), size, &peer);
				return;
			}
			if (answered(&home, p, n, type, NULL))
				return;
			for (o = pairs; o < pairs + PAIRS && o->rank; o++)
				if (answered(&o->permit, p, n, type, o) ||
				    answered(&o->channel, p, n, type, o))
					return;
			return;
		}
		if (!stun_marked(p, n))
			return;
		if (type == STUN_BIND)
			greeted(from, p, n);
		for (o = pairs; met && o < pairs + PAIRS && o->rank; o++)
			if ((type == (STUN_BIND | STUN_OK) || type == (STUN_BIND | STUN_NO)) &&
			    o->tries && !memcmp(o->id, p + 8, sizeof o->id))
				checked(o, from, p, n, type == (STUN_BIND | STUN_OK));
	} else if (*p >= 64 && *p < 80 && relaying && same(from, &server)) {
		type = (p[0] << 8 | p[1]) - FIRST_NUMBER;
		if (n > 4 && type < PAIRS && pairs[type].rank && pairs[type].channel.what &&
		    (size = p[2] << 8 | p[3]) <= n - 4)
			take(p + 4, size, &pairs[type].to);
	} else if (relaying && same(from, &server)) {
		return;
	} else if (*p >= 20 && *p < 64) {
		if (find(from) && ssl) {
			(void)BIO_write(SSL_get_rbio(ssl), p, n);
			shake();
		}
	} else if (*p >= 128 && *p < 192 && ready && n > 2 && p[1] >= 192 && p[1] < 224) {
		if (srtp_open_report(&receiving, p, &n) && p[1] == 200 && n >= 28) {
			lastreport = (uint32_t)p[10] << 24 | p[11] << 16 | p[12] << 8 | p[13];
			heardreport = now();
		}
	} else if (*p >= 128 && *p < 192 && ready && srtp_open(&receiving, p, &n)) {
		head = srtp_head(p, n);
		if ((p[1] & 127) != kind)
			return;
		if (*p & 32) {
			if (!p[n - 1] || p[n - 1] > n - head)
				return;
			n -= p[n - 1];
		}
		at = (uint32_t)p[4] << 24 | p[5] << 16 | p[6] << 8 | p[7];
		who = (uint32_t)p[8] << 24 | p[9] << 16 | p[10] << 8 | p[11];
		came = (uint32_t)(now() * 48);
		if (who == theirssrc) {
			skew = (int32_t)((came - arrival) - (at - sentat));
			jitter += ((skew < 0 ? -skew : skew) - (int32_t)jitter) / 16;
		} else {
			jitter = 0;
			theirssrc = who;
		}
		arrival = came;
		sentat = at;
		for (i = 0; i < SRTP_VOICES; i++)
			if (receiving.from[i].on[0] && receiving.from[i].ssrc == who)
				highest = receiving.from[i].top[0];
		if (n > head)
			rtc_sound(p + head, n - head, at, who);
	}
}

int
rtc_read(void)
{
	unsigned char p[STUN_MAX + 1];
	struct sockaddr_in from;
	socklen_t size = sizeof from;
	ssize_t n = recvfrom(sock, p, sizeof p, MSG_DONTWAIT, (struct sockaddr *)&from, &size);

	if (n > 0 && n <= STUN_MAX && from.sin_family == AF_INET &&
	    (!relaying || same(&from, &server)))
		take(p, n, &from);
	return n >= 0;
}

static int
push(struct task *t, struct pair *p)
{
	if (!t->what || now() < t->due)
		return 0;
	if (t->tries >= TRIES) {
		t->what = 0;
		if (t == &home)
			return over("the relay of your server does not answer");
		if (t == &p->permit && !t->done)
			p->state = FAILED;
		return 0;
	}
	ask(t, 0);
	t->due = now() + (RTO << t->tries++);
	return 1;
}

static struct pair *
next(void)
{
	struct pair *p, *best = NULL;

	for (p = pairs; p < pairs + PAIRS && p->rank; p++)
		if (p->permit.done && p->state == ASKED && now() >= p->due)
			return p;
	for (p = pairs; p < pairs + PAIRS && p->rank; p++)
		if (p->permit.done && p->state == WAITING && (!best || p->soon > best->soon ||
		    (p->soon == best->soon && rank(p) > rank(best))))
			best = p;
	return best;
}

static void
nominate(void)
{
	struct pair *p, *best = NULL;
	int open = 0;

	if (!calling || picked >= 0 || !first)
		return;
	for (p = pairs; p < pairs + PAIRS && p->rank; p++) {
		if (p->pick && p->state != FAILED)
			return;
		if (p->state == WORKS && (!best || rank(p) > rank(best)))
			best = p;
	}
	for (p = pairs; best && p < pairs + PAIRS && p->rank; p++)
		open |= (p->state == WAITING || p->state == ASKED) && rank(p) > rank(best);
	if (!best || (open && now() - first < PATIENCE))
		return;
	best->pick = 1;
	again(best);
}

static void
report(void)
{
	unsigned char p[SRTP_MAX] = { 0x81, 200, 0, 12 };
	unsigned long long t = now() - begun;
	uint32_t v[12];
	unsigned long new = want - wantbefore, off = gone - gonebefore;
	size_t n = 52, i;

	pthread_mutex_lock(&lock);
	v[0] = ssrc;
	v[1] = t / 1000;
	v[2] = (t % 1000) * 4294967ULL;
	v[3] = (uint32_t)(now() * 48);
	v[4] = sentpackets;
	v[5] = sentbytes;
	pthread_mutex_unlock(&lock);
	v[6] = theirssrc;
	v[7] = (new ? (off > new ? 255 : off * 255 / new) : 0) << 24 | (gone & 0x7fffff);
	v[8] = highest;
	v[9] = jitter;
	v[10] = lastreport;
	v[11] = lastreport ? (now() - heardreport) * 65536 / 1000 : 0;
	wantbefore = want;
	gonebefore = gone;
	for (i = 0; i < 12; i++) {
		p[4 + 4 * i] = v[i] >> 24, p[5 + 4 * i] = v[i] >> 16;
		p[6 + 4 * i] = v[i] >> 8, p[7 + 4 * i] = v[i];
	}
	if (!theirssrc) {
		p[0] = 0x80;
		p[3] = 6;
		n = 28;
	}
	memcpy(p + n, "\x81\xca\0\4", 4);
	memcpy(p + n + 4, p + 4, 4);
	p[n + 8] = 1;
	p[n + 9] = 8;
	memcpy(p + n + 10, name, 8);
	n += 20;
	if (srtp_seal_report(&sending, p, &n))
		deliver(p, n);
}

int
rtc_tick(void)
{
	struct pair *p;
	struct timeval t;

	if (dead)
		return left ? -2 : -1;
	(void)push(&home, NULL);
	for (p = pairs; (!relaying || home.done) && p < pairs + PAIRS && p->rank; p++)
		if (push(&p->permit, p) || push(&p->channel, p))
			break;
	if (met && now() - paced >= PACE && (p = next())) {
		paced = now();
		if (p->state == WAITING && RAND_bytes(p->id, sizeof p->id) != 1)
			over("no random numbers");
		p->state = ASKED;
		p->soon = 0;
		if (p->tries >= TRIES) {
			p->state = FAILED;
		} else {
			check(p);
			p->due = now() + (RTO << p->tries++);
		}
	}
	nominate();
	if (picked >= 0) {
		p = &pairs[picked];
		if (now() - p->heard > GONE)
			over("the other side went silent");
		if (p->state == WORKS && now() >= p->due && RAND_bytes(p->id, sizeof p->id) == 1) {
			check(p);
			p->due = now() + FRESH * 4 / 5 + p->id[0] * (FRESH * 2 / 5) / 256;
		}
		secure();
	}
	if (ssl && DTLSv1_get_timeout(ssl, &t) && !t.tv_sec && !t.tv_usec) {
		if (DTLSv1_handle_timeout(ssl) < 0)
			over("the keys could not be agreed on");
		shake();
	}
	if (ready && now() - reported >= REPORT) {
		reported = now();
		report();
	}
	return left ? -2 : dead ? -1 : ready;
}

int
rtc_send(const unsigned char *data, size_t n, uint32_t at)
{
	unsigned char p[SRTP_MAX] = { 0x80, kind };
	size_t len = 12 + n;

	if (!ready || n > RTC_VOICE)
		return 0;
	pthread_mutex_lock(&lock);
	p[1] |= sentpackets ? 0 : 128;
	sentpackets++;
	sentbytes += n;
	pthread_mutex_unlock(&lock);
	p[2] = seq >> 8, p[3] = seq;
	seq++;
	p[4] = at >> 24, p[5] = at >> 16, p[6] = at >> 8, p[7] = at;
	p[8] = ssrc >> 24, p[9] = ssrc >> 16, p[10] = ssrc >> 8, p[11] = ssrc;
	memcpy(p + 12, data, n);
	if (!srtp_seal(&sending, p, &len))
		return 0;
	deliver(p, len);
	return 1;
}

void
rtc_lost(unsigned long expected, unsigned long missing)
{
	want = expected;
	gone = missing;
}

static int
identity(void)
{
	unsigned char print[EVP_MAX_MD_SIZE], serial[8];
	EVP_PKEY *key = EVP_EC_gen("P-256");
	X509 *x = X509_new();
	X509_NAME *who = X509_NAME_new();
	BIGNUM *big = NULL;
	unsigned n = 0, i;
	int ok;

	ok = key && x && who && RAND_bytes(serial, sizeof serial) == 1;
	serial[0] &= 0x7f;
	ok = ok && (big = BN_bin2bn(serial, sizeof serial, NULL)) &&
	    X509_set_version(x, X509_VERSION_3) == 1 &&
	    BN_to_ASN1_INTEGER(big, X509_get_serialNumber(x)) &&
	    X509_gmtime_adj(X509_getm_notBefore(x), -86400L) &&
	    X509_gmtime_adj(X509_getm_notAfter(x), 30 * 86400L) &&
	    X509_NAME_add_entry_by_txt(who, "CN", MBSTRING_ASC,
	    (const unsigned char *)"WebRTC", -1, -1, 0) == 1 &&
	    X509_set_subject_name(x, who) == 1 && X509_set_issuer_name(x, who) == 1 &&
	    X509_set_pubkey(x, key) == 1 && X509_sign(x, key, EVP_sha256()) &&
	    X509_digest(x, EVP_sha256(), print, &n) == 1 && n == 32 &&
	    (ctx = SSL_CTX_new(DTLS_method())) &&
	    SSL_CTX_set_min_proto_version(ctx, DTLS1_2_VERSION) == 1 &&
	    SSL_CTX_set_tlsext_use_srtp(ctx, "SRTP_AES128_CM_SHA1_80") == 0 &&
	    SSL_CTX_use_certificate(ctx, x) == 1 && SSL_CTX_use_PrivateKey(ctx, key) == 1;
	if (ok) {
		SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
		SSL_CTX_set_cert_verify_callback(ctx, judge, NULL);
		(void)SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
		for (i = 0; i < n; i++)
			snprintf(ownprint + 3 * i, 4, "%02X%s", print[i], i + 1 < n ? ":" : "");
	}
	BN_free(big);
	X509_NAME_free(who);
	X509_free(x);
	EVP_PKEY_free(key);
	return ok;
}

static int
letters(char *to, size_t n)
{
	static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned char r[32];
	size_t i;

	if (RAND_bytes(r, sizeof r) != 1)
		return 0;
	for (i = 0; i < n; i++)
		to[i] = set[r[i] & 63];
	to[n] = 0;
	return 1;
}

int
rtc_open(int fd, const struct sockaddr_in *relay, const char *login, const char *secret,
    int caller)
{
	unsigned char r[8];

	sock = fd;
	calling = caller;
	begun = now();
	if (!letters(name, 8) || !letters(pass, 24) || RAND_bytes(tie, sizeof tie) != 1 ||
	    RAND_bytes(r, sizeof r) != 1 || !identity())
		return over("the keys could not be made");
	memcpy(&ssrc, r, 4);
	ssrc |= 1;
	seq = (r[4] << 8 | r[5]) & 0x7fff;
	if (!relay)
		return 1;
	if (strlen(login) >= sizeof user || strlen(secret) >= sizeof userpass)
		return over("the relay of your server has a broken password");
	relaying = 1;
	server = *relay;
	strcpy(user, login);
	strcpy(userpass, secret);
	request(&home, STUN_ALLOCATE, now());
	return 1;
}

int
rtc_gathered(void)
{
	if (relaying && !home.done && now() - begun > GATHER)
		over("the relay of your server does not answer");
	return dead ? -1 : !relaying || home.done;
}

int
rtc_self(char *out_text, size_t size, const char *address)
{
	char ip[INET_ADDRSTRLEN], own[32];

	if (relaying) {
		if (!inet_ntop(AF_INET, &relayed.sin_addr, ip, sizeof ip))
			return 0;
		snprintf(own, sizeof own, "%s:%d", ip, ntohs(relayed.sin_port));
		address = own;
	}
	return (size_t)snprintf(out_text, size, "%s %s %s %s %s %lu %lu", name, pass, ownprint, address,
	    relaying ? "relay" : "srflx", (relaying ? 0UL : (unsigned long)REFLEX << 24) |
	    0xffffff, (unsigned long)ssrc) < size;
}

int
rtc_peer(const char *who, const char *secret, const char *setup, const char *print, int type,
    const unsigned char *mix)
{
	unsigned v;
	int i, used;

	if (met || strlen(who) >= sizeof theirname || strlen(secret) >= sizeof theirpass)
		return over("they sent a broken answer");
	for (i = 0; i < 32; i++, print += used) {
		used = 0;
		if (sscanf(print, "%2x%n", &v, &used) != 1 || used != 2)
			return over("they sent a broken key");
		wantprint[i] = v;
		used += print[2] == ':' && i < 31;
	}
	if (*print)
		return over("they sent a broken key");
	strcpy(theirname, who);
	strcpy(theirpass, secret);
	serving = !strcmp(setup, "active");
	kind = type;
	if ((mixed = mix != NULL))
		memcpy(mixing, mix, sizeof mixing);
	met = 1;
	return 1;
}

int
rtc_candidate(const char *address, unsigned long priority)
{
	struct sockaddr_in a;

	return net_address(&a, address) && meet(&a, priority) != NULL;
}

void
rtc_close(void)
{
	if (ssl && ready) {
		(void)SSL_shutdown(ssl);
		ready = 0;
		shake();
	}
	if (relaying && home.done && RAND_bytes(home.id, sizeof home.id) == 1)
		ask(&home, 1);
}
