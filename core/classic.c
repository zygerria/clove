#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "classic.h"
#include "store.h"

#if VERSION == 0
#include "picomemo/omemo0.h"
#define O(name) omemo0##name
#define SPACE "o0"
#define KEYLEN 32
#define GONE OMEMO0_EKEYGONE
#else
#include "picomemo/omemo2.h"
#define O(name) omemo2##name
#define SPACE "o2"
#define KEYLEN 48
#define GONE OMEMO2_EKEYGONE
void omemoDriverEdPubToCvPub(unsigned char *cv, unsigned char *ed);
#endif

enum { SKIP = 1000, ROTATE = 30 * 86400, BEAT = 53, OLDER = 1, NAME = 256,
	HEAD = 3 };

typedef unsigned char uchar;

struct chain {
	struct O(Session) s;
	struct O(MessageKey) *skipped;
	size_t total;
	int second;
};

static struct O(Store) keys, mirror;
static struct chain *now;

static const char *
name(const char *jid, uint32_t id, int older)
{
	static char s[NAME];

	snprintf(s, sizeof s, SPACE "/%s/%s/%lu", older ? "older" : "session", jid,
	    (unsigned long)id);
	return s;
}

static int
find(struct O(Session) *s, struct O(MessageKey) *k)
{
	size_t i;

	(void)s;
	for (i = 0; i < now->total; i++)
		if (now->skipped[i].nr == k->nr && !memcmp(now->skipped[i].dh, k->dh, 32)) {
			memcpy(k->mk, now->skipped[i].mk, 32);
			now->total--;
			memmove(now->skipped + i, now->skipped + i + 1,
			    (now->total - i) * sizeof *k);
			return 0;
		}
	return 1;
}

static int
keep(struct O(Session) *s, const struct O(MessageKey) *k, uint64_t left)
{
	(void)s;
	if (left > SKIP)
		return -1;
	if (now->total == SKIP)
		memmove(now->skipped, now->skipped + 1, --now->total * sizeof *k);
	now->skipped[now->total++] = *k;
	return 0;
}

static int
entropy(void *p, size_t n)
{
	return RAND_bytes(p, n) != 1;
}

static void
turn(struct O(Session) *s)
{
	uchar t[32];

	memcpy(t, s->identity, 32);
	memcpy(s->identity, s->remoteidentity, 32);
	memcpy(s->remoteidentity, t, 32);
}

static int
load(struct chain *c, const char *key)
{
	size_t n, size;
	const uchar *p = key ? store_get(key, &n) : NULL;

	memset(&c->s, 0, sizeof c->s);
	c->total = 0;
	c->second = 1;
	if (!key)
		return 1;
	if (!p || n < HEAD || n < (size = HEAD + p[0] + 256 * p[1]) ||
	    (n - size) / sizeof *c->skipped > SKIP ||
	    O(DeserializeSession)(p + HEAD, size - HEAD, &c->s))
		return 0;
	c->second = p[2];
	c->total = (n - size) / sizeof *c->skipped;
	if (c->total)
		memcpy(c->skipped, p + size, c->total * sizeof *c->skipped);
	return 1;
}

static int
write(const struct chain *c, const char *key)
{
	size_t n = O(GetSerializedSessionSize)(&c->s),
	    more = c->total * sizeof *c->skipped;
	uchar *p = malloc(HEAD + n + more);
	int ok;

	if (!p)
		return 0;
	p[0] = n;
	p[1] = n >> 8;
	p[2] = c->second;
	O(SerializeSession)(p + HEAD, &c->s);
	if (more)
		memcpy(p + HEAD + n, c->skipped, more);
	ok = store_put(key, p, HEAD + n + more);
	OPENSSL_cleanse(p, HEAD + n + more);
	free(p);
	return ok;
}

static int
keepkeys(void)
{
	size_t n = O(GetSerializedStoreSize)(&keys);
	uchar *p = malloc(n);
	int ok;

	if (!p)
		return 0;
	O(SerializeStore)(p, &keys);
	ok = store_put(SPACE "/store", p, n) && store_put(SPACE "/dirty", "1", 1);
	OPENSSL_cleanse(p, n);
	free(p);
	return ok;
}

static int
start(void)
{
	size_t n;
	const void *p = store_get(SPACE "/store", &n);
	long long at = strtoll(store_text(SPACE "/now"), NULL, 10), t = time(NULL);
	char s[24];

	O(SetCallbacks)(find, keep, entropy);
	memset(&keys, 0, sizeof keys);
	if (p && O(DeserializeStore)(p, n, &keys))
		return 0;
	if (p && t >= at && t - at < ROTATE)
		return 1;
	if (p ? O(RotateSignedPreKey)(&keys) : O(SetupStore)(&keys))
		return 0;
	sprintf(s, "%lld", t);
	return store_put(SPACE "/now", s, strlen(s)) && keepkeys();
}

static void
bundle(struct classic_bundle *b)
{
	int i;

	memcpy(b->ik, keys.identity.pub, 32);
	memcpy(b->spk, keys.cursignedprekey.kp.pub, 32);
	memcpy(b->sig, keys.cursignedprekey.sig, 64);
	b->spkid = keys.cursignedprekey.id;
	for (i = 0; i < CLASSIC_KEYS; i++) {
		b->pkid[i] = keys.prekeys[i].id;
		memcpy(b->pk[i], keys.prekeys[i].kp.pub, 32);
	}
}

static int
build(const char *jid, uint32_t id, const struct classic_bundle *b)
{
	struct chain c = { 0 };
	O(SerializedKey) spk, ik, pk;
	char older[NAME];
	const void *p;
	size_t n;
	int ok;

	strcpy(older, name(jid, id, OLDER));
	p = store_get(name(jid, id, 0), &n);
	O(SerializeKey)(spk, b->spk);
	O(SerializeKey)(ik, b->ik);
	O(SerializeKey)(pk, b->pk[0]);
	ok = !O(InitiateSession)(&c.s, &keys, b->sig, spk, ik, pk, b->spkid,
	    b->pkid[0]) && (!p || store_put(older, p, n)) &&
	    write(&c, name(jid, id, 0));
	OPENSSL_cleanse(&c, sizeof c);
	return ok;
}

static int
encrypt(const char *jid, uint32_t id, const uchar *key, size_t len, uchar *out,
    size_t *size, int *kex)
{
	struct O(MessageKey) *room = malloc(SKIP * sizeof *room);
	struct O(KeyMessage) m;
	struct chain c = { { 0 }, room, 0, 0 };
	int ok;

	ok = room && load(&c, name(jid, id, 0));
	if (ok && VERSION == 2 && c.second)
		turn(&c.s);
	ok = ok && !O(EncryptKey)(&c.s, &m, key, len) && m.n <= CLASSIC_OUT;
	if (ok && VERSION == 2 && c.second)
		turn(&c.s);
	ok = ok && write(&c, name(jid, id, 0));
	if (ok) {
		memcpy(out, m.p, m.n);
		*size = m.n;
		*kex = m.isprekey;
	}
	if (room)
		OPENSSL_cleanse(room, SKIP * sizeof *room);
	free(room);
	OPENSSL_cleanse(&c, sizeof c);
	return ok;
}

static int
attempt(struct chain *c, int kex, const uchar *in, size_t len, uchar *key,
    size_t *size)
{
	static const uchar zero[32];
	uchar dhr[32];
	int quiet = !memcmp(c->s.state.ckr, zero, 32), r,
	    first = VERSION == 2 && !c->second;

	memcpy(dhr, c->s.state.dhr, 32);
	now = c;
	*size = CLASSIC_KEY;
	if (first) {
		turn(&c->s);
		mirror.init = 1;
		memcpy(mirror.identity.pub, c->s.identity, 32);
	}
	r = O(DecryptKey)(&c->s, first ? &mirror : &keys, key, size, kex, in, len);
	if (first)
		turn(&c->s);
	if (!r && quiet && !memcmp(dhr, c->s.state.dhr, 32))
		return CLASSIC_BAD;
	return !r ? CLASSIC_OK : r == GONE ? CLASSIC_AGAIN : CLASSIC_BAD;
}

static int
decrypt(const char *jid, uint32_t id, int kex, const uchar *in, size_t len,
    const uchar *pinned, uchar *identity, uchar *key, size_t *size)
{
	struct O(MessageKey) *room = malloc((SKIP + 1) * sizeof *room);
	struct chain c = { { 0 }, room, 0, 0 };
	int which, r = CLASSIC_FAIL, best = CLASSIC_BAD, i;
	const void *p;
	size_t n;
	char older[NAME];

	if (!room)
		return CLASSIC_FAIL;
	strcpy(older, name(jid, id, OLDER));
	for (which = 0; which < 2 + !!kex && r != CLASSIC_OK; which++) {
		if (!load(&c, which == 2 ? NULL : name(jid, id, which)))
			continue;
		r = attempt(&c, kex, in, len, key, size);
		if (r == CLASSIC_AGAIN)
			best = r;
	}
	if (r != CLASSIC_OK) {
		r = best;
		goto end;
	}
	memcpy(identity, c.s.remoteidentity, 32);
	if (pinned && memcmp(pinned, identity, 32)) {
		r = CLASSIC_CHANGED;
		goto end;
	}
	if (--which && (p = store_get(name(jid, id, 0), &n)) &&
	    !store_put(older, p, n))
		r = CLASSIC_FAIL;
	if (which == 2) {
		for (i = 0; i < CLASSIC_KEYS; i++)
			if (keys.prekeys[i].id == c.s.usedpk_id)
				memset(keys.prekeys + i, 0, sizeof *keys.prekeys);
		if (O(RefillPreKeys)(&keys) || !keepkeys())
			r = CLASSIC_FAIL;
	}
	if (r == CLASSIC_OK && !write(&c, name(jid, id, 0)))
		r = CLASSIC_FAIL;
	if (r == CLASSIC_OK && (which == 2 ||
	    (c.s.state.nr >= BEAT && c.s.state.nr % BEAT == 0)))
		r = CLASSIC_ANSWER;
end:
	if (r < CLASSIC_OK)
		OPENSSL_cleanse(key, CLASSIC_KEY);
	OPENSSL_cleanse(room, (SKIP + 1) * sizeof *room);
	free(room);
	OPENSSL_cleanse(&c, sizeof c);
	return r;
}

static int
seal(uchar *out, size_t *size, uchar *key, size_t *keylen, uchar *iv,
    const uchar *text, size_t len)
{
	*keylen = KEYLEN;
#if VERSION == 0
	*size = len;
	return !O(EncryptMessage)(out, key, iv, text, len);
#else
	uchar *padded;
	int ok;

	(void)iv;
	*size = 0;
	if (!len) {
		memset(key, 0, *keylen = 32);
		return 1;
	}
	if (!(padded = malloc(len + 16)))
		return 0;
	memcpy(padded, text, len);
	*size = len + 16 - len % 16;
	ok = !O(EncryptMessage)(out, key, padded, len);
	OPENSSL_cleanse(padded, len + 16);
	free(padded);
	return ok;
#endif
}

static int
unseal(uchar *out, size_t *size, const uchar *key, size_t keylen, const uchar *iv,
    size_t ivlen, const uchar *in, size_t len)
{
#if VERSION == 0
	*size = len;
	return ivlen == 12 ? !O(DecryptMessage)(out, key, keylen, iv, in, len) :
	    ivlen == 16 && !O(DecryptMessage16)(out, key, keylen, iv, in, len);
#else
	(void)iv;
	(void)ivlen;
	return !O(DecryptMessage)(out, size, key, keylen, in, len);
#endif
}

static void
print(char out[65], const uchar *ik)
{
	uchar k[32];
	int i;

	memcpy(k, ik, 32);
#if VERSION == 2
	uchar ed[32];

	memcpy(ed, ik, 32);
	ed[31] &= 0x7f;
	omemoDriverEdPubToCvPub(k, ed);
#endif
	for (i = 0; i < 32; i++)
		sprintf(out + 2 * i, "%02x", k[i]);
}

#if VERSION == 0
const struct classic classic0 =
#else
const struct classic classic2 =
#endif
	{ start, bundle, build, encrypt, decrypt, seal, unseal, print };
