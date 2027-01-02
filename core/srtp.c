#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <string.h>

#include "srtp.h"

enum { TAG = 10, WINDOW = 64 };

static int
stream(const unsigned char *key, const unsigned char *iv, unsigned char *p, size_t n)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int got, ok = c && EVP_EncryptInit_ex(c, EVP_aes_128_ctr(), NULL, key, iv) == 1 &&
	    EVP_EncryptUpdate(c, p, &got, p, n) == 1;

	EVP_CIPHER_CTX_free(c);
	return ok;
}

static int
derive(const unsigned char *key, const unsigned char *salt, int label, unsigned char *out,
    size_t n)
{
	unsigned char iv[16] = { 0 };

	memcpy(iv, salt, SRTP_SALT);
	iv[7] ^= label;
	memset(out, 0, n);
	return stream(key, iv, out, n);
}

int
srtp_keys(struct srtp *s, const unsigned char *key, const unsigned char *salt)
{
	int i, ok = 1;

	memset(s, 0, sizeof *s);
	for (i = 0; i < 2; i++)
		ok = ok && derive(key, salt, 3 * i, s->key[i], SRTP_KEY) &&
		    derive(key, salt, 3 * i + 1, s->sign[i], sizeof s->sign[i]) &&
		    derive(key, salt, 3 * i + 2, s->salt[i], SRTP_SALT);
	return ok;
}

static uint32_t
word(const unsigned char *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void
store(unsigned char *p, uint32_t v)
{
	p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = v;
}

size_t
srtp_head(const unsigned char *p, size_t n)
{
	size_t head;

	if (n < 12 || p[0] >> 6 != 2)
		return 0;
	head = 12 + 4 * (p[0] & 15);
	if (p[0] & 16) {
		if (head + 4 > n)
			return 0;
		head += 4 + 4 * (size_t)(p[head + 2] << 8 | p[head + 3]);
	}
	return head > n ? 0 : head;
}

static int
scramble(const struct srtp *s, int report, uint32_t ssrc, uint64_t index, unsigned char *p,
    size_t n)
{
	unsigned char iv[16] = { 0 };
	int i;

	memcpy(iv, s->salt[report], SRTP_SALT);
	for (i = 0; i < 4; i++)
		iv[4 + i] ^= ssrc >> (24 - 8 * i);
	for (i = 0; i < 6; i++)
		iv[8 + i] ^= index >> (40 - 8 * i);
	return stream(s->key[report], iv, p, n);
}

static int
sign(const struct srtp *s, int report, unsigned char *p, size_t n, uint32_t turns,
    unsigned char *out)
{
	unsigned char hold[4], full[20];
	unsigned len = 0;
	int ok;

	memcpy(hold, p + n, 4);
	if (!report)
		store(p + n, turns);
	ok = HMAC(EVP_sha1(), s->sign[report], sizeof s->sign[report], p, n + 4 * !report,
	    full, &len) && len == sizeof full;
	memcpy(p + n, hold, 4);
	memcpy(out, full, TAG);
	return ok;
}

static int
voice(struct srtp *s, uint32_t ssrc)
{
	int i;

	for (i = 0; i < SRTP_VOICES && (s->from[i].on[0] || s->from[i].on[1]); i++)
		if (s->from[i].ssrc == ssrc)
			return i;
	return i < SRTP_VOICES ? i : -1;
}

static int
repeated(const struct srtp *s, int i, int report, uint64_t index)
{
	uint64_t top = s->from[i].top[report];

	return s->from[i].on[report] && index <= top && (top - index >= WINDOW ||
	    s->from[i].seen[report] >> (top - index) & 1);
}

static void
saw(struct srtp *s, int i, int report, uint32_t ssrc, uint64_t index)
{
	uint64_t *top = &s->from[i].top[report], *seen = &s->from[i].seen[report];

	s->from[i].ssrc = ssrc;
	if (!s->from[i].on[report]) {
		s->from[i].on[report] = 1;
		*top = index;
		*seen = 1;
	} else if (index > *top) {
		*seen = index - *top >= WINDOW ? 1 : *seen << (index - *top) | 1;
		*top = index;
	} else {
		*seen |= (uint64_t)1 << (*top - index);
	}
}

int
srtp_seal(struct srtp *s, unsigned char *p, size_t *n)
{
	size_t head = srtp_head(p, *n);
	uint16_t seq = p[2] << 8 | p[3];

	if (!head || *n + SRTP_MORE > SRTP_MAX)
		return 0;
	if (s->begun && seq != (uint16_t)(s->last + 1))
		return 0;
	s->turns += s->begun && !seq;
	s->begun = 1;
	s->last = seq;
	if (!scramble(s, 0, word(p + 8), (uint64_t)s->turns << 16 | seq, p + head, *n - head) ||
	    !sign(s, 0, p, *n, s->turns, p + *n))
		return 0;
	*n += TAG;
	return 1;
}

int
srtp_open(struct srtp *s, unsigned char *p, size_t *n)
{
	unsigned char tag[TAG], theirs[TAG];
	size_t head, len;
	uint64_t index, top;
	uint16_t seq;
	uint32_t turns;
	int i;

	if (*n < 12 + TAG || *n > SRTP_MAX || !(head = srtp_head(p, len = *n - TAG)) ||
	    (i = voice(s, word(p + 8))) < 0)
		return 0;
	seq = p[2] << 8 | p[3];
	index = seq;
	if (s->from[i].on[0]) {
		top = s->from[i].top[0];
		index |= top & ~(uint64_t)0xffff;
		if (index > top + 0x8000) {
			if (index < 0x10000)
				return 0;
			index -= 0x10000;
		} else if (index + 0x8000 < top) {
			index += 0x10000;
		}
	}
	turns = index >> 16;
	memcpy(theirs, p + len, TAG);
	if (repeated(s, i, 0, index) || !sign(s, 0, p, len, turns, tag) ||
	    CRYPTO_memcmp(tag, theirs, TAG) ||
	    !scramble(s, 0, word(p + 8), index, p + head, len - head))
		return 0;
	saw(s, i, 0, word(p + 8), index);
	*n = len;
	return 1;
}

int
srtp_seal_report(struct srtp *s, unsigned char *p, size_t *n)
{
	uint32_t index = s->reports;

	if (*n < 8 || *n + SRTP_MORE > SRTP_MAX || index >> 31)
		return 0;
	s->reports++;
	if (!scramble(s, 1, word(p + 4), index, p + 8, *n - 8))
		return 0;
	store(p + *n, index | 0x80000000);
	if (!sign(s, 1, p, *n + 4, 0, p + *n + 4))
		return 0;
	*n += SRTP_MORE;
	return 1;
}

int
srtp_open_report(struct srtp *s, unsigned char *p, size_t *n)
{
	unsigned char tag[TAG], theirs[TAG];
	uint32_t index;
	size_t len;
	int i;

	if (*n < 8 + SRTP_MORE || *n > SRTP_MAX || p[0] >> 6 != 2 ||
	    (i = voice(s, word(p + 4))) < 0)
		return 0;
	len = *n - SRTP_MORE;
	index = word(p + len);
	memcpy(theirs, p + len + 4, TAG);
	if (repeated(s, i, 1, index & 0x7fffffff) || !sign(s, 1, p, len + 4, 0, tag) ||
	    CRYPTO_memcmp(tag, theirs, TAG) || (index >> 31 &&
	    !scramble(s, 1, word(p + 4), index & 0x7fffffff, p + 8, len - 8)))
		return 0;
	saw(s, i, 1, word(p + 4), index & 0x7fffffff);
	*n = len;
	return 1;
}
