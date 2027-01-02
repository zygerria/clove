#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <stdint.h>
#include <string.h>

#include "stun.h"

enum { HASH = 20, MARK = 8 };

static const unsigned char cookie[4] = { 0x21, 0x12, 0xa4, 0x42 };

static void
length(unsigned char *p, size_t n)
{
	p[2] = (n - STUN_HEAD) >> 8;
	p[3] = n - STUN_HEAD;
}

size_t
stun_begin(unsigned char *p, int type, const unsigned char *id)
{
	p[0] = type >> 8;
	p[1] = type;
	memcpy(p + 4, cookie, 4);
	memcpy(p + 8, id, 12);
	length(p, STUN_HEAD);
	return STUN_HEAD;
}

size_t
stun_add(unsigned char *p, size_t n, int what, const void *v, size_t len)
{
	size_t whole = (len + 3) & ~(size_t)3;

	if (!n || len > STUN_MAX || n + 4 + whole > STUN_MAX)
		return 0;
	p[n] = what >> 8;
	p[n + 1] = what;
	p[n + 2] = len >> 8;
	p[n + 3] = len;
	memset(p + n + 4, 0, whole);
	if (len)
		memcpy(p + n + 4, v, len);
	length(p, n + 4 + whole);
	return n + 4 + whole;
}

size_t
stun_number(unsigned char *p, size_t n, int what, unsigned long v)
{
	unsigned char b[4] = { v >> 24, v >> 16, v >> 8, v };

	return stun_add(p, n, what, b, sizeof b);
}

static void
blur(unsigned char *at)
{
	int i;

	for (i = 0; i < 6; i++)
		at[i] ^= cookie[i < 2 ? i : i - 2];
}

size_t
stun_address(unsigned char *p, size_t n, int what, const struct sockaddr_in *a)
{
	unsigned char b[8] = { 0, 1 };

	memcpy(b + 2, &a->sin_port, 2);
	memcpy(b + 4, &a->sin_addr, 4);
	blur(b + 2);
	return stun_add(p, n, what, b, sizeof b);
}

static int
digest(const unsigned char *p, size_t n, const void *key, size_t len, unsigned char *out)
{
	unsigned char copy[STUN_MAX];
	unsigned got = 0;

	memcpy(copy, p, n);
	length(copy, n + 4 + HASH);
	return HMAC(EVP_sha1(), key, len, copy, n, out, &got) && got == HASH;
}

size_t
stun_sign(unsigned char *p, size_t n, const void *key, size_t len)
{
	unsigned char hash[HASH];

	return n && digest(p, n, key, len, hash) ?
	    stun_add(p, n, STUN_SIGNED, hash, HASH) : 0;
}

static uint32_t
check(const unsigned char *p, size_t n)
{
	uint32_t c = 0xffffffff;
	int i;

	for (; n--; p++)
		for (c ^= *p, i = 0; i < 8; i++)
			c = c & 1 ? c >> 1 ^ 0xedb88320 : c >> 1;
	return ~c ^ 0x5354554e;
}

size_t
stun_mark(unsigned char *p, size_t n)
{
	if (!n || n + MARK > STUN_MAX)
		return 0;
	length(p, n + MARK);
	return stun_number(p, n, STUN_MARK, check(p, n));
}

int
stun_type(const unsigned char *p, size_t n)
{
	size_t at, len;

	if (n < STUN_HEAD || n > STUN_MAX || n % 4 || p[0] > 0x3f || memcmp(p + 4, cookie, 4) ||
	    (size_t)(p[2] << 8 | p[3]) != n - STUN_HEAD)
		return -1;
	for (at = STUN_HEAD; at < n; at += 4 + ((len + 3) & ~(size_t)3))
		if ((len = p[at + 2] << 8 | p[at + 3]) > n - at - 4)
			return -1;
	return p[0] << 8 | p[1];
}

const unsigned char *
stun_get(const unsigned char *p, size_t n, int what, size_t *len)
{
	size_t at, size;
	int type, over = 0;

	for (at = STUN_HEAD; at < n; at += 4 + ((size + 3) & ~(size_t)3)) {
		type = p[at] << 8 | p[at + 1];
		size = p[at + 2] << 8 | p[at + 3];
		if (type == what && (!over || what == STUN_MARK)) {
			*len = size;
			return p + at + 4;
		}
		over |= type == STUN_SIGNED;
	}
	return NULL;
}

int
stun_marked(const unsigned char *p, size_t n)
{
	size_t len;
	const unsigned char *v = stun_get(p, n, STUN_MARK, &len);

	return v && len == 4 && v + 4 == p + n && check(p, n - MARK) ==
	    ((uint32_t)v[0] << 24 | v[1] << 16 | v[2] << 8 | v[3]);
}

int
stun_signed(const unsigned char *p, size_t n, const void *key, size_t len)
{
	unsigned char hash[HASH];
	size_t size;
	const unsigned char *v = stun_get(p, n, STUN_SIGNED, &size);

	return v && size == HASH && digest(p, v - 4 - p, key, len, hash) &&
	    !CRYPTO_memcmp(hash, v, HASH);
}

int
stun_where(const unsigned char *p, size_t n, int what, struct sockaddr_in *out)
{
	unsigned char b[6];
	size_t len;
	const unsigned char *v = stun_get(p, n, what, &len);

	if (!v || len != 8 || v[1] != 1)
		return 0;
	memcpy(b, v + 2, sizeof b);
	blur(b);
	memset(out, 0, sizeof *out);
	out->sin_family = AF_INET;
	memcpy(&out->sin_port, b, 2);
	memcpy(&out->sin_addr, b + 2, 4);
	return 1;
}

int
stun_error(const unsigned char *p, size_t n)
{
	size_t len;
	const unsigned char *v = stun_get(p, n, STUN_ERROR, &len);

	return v && len >= 4 ? (v[2] & 7) * 100 + v[3] : 0;
}
