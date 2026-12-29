#ifndef CLASSIC_H
#define CLASSIC_H

#include <stddef.h>
#include <stdint.h>

enum { CLASSIC_KEYS = 100, CLASSIC_OUT = 256, CLASSIC_KEY = 48, CLASSIC_IV = 12 };
enum { CLASSIC_CHANGED = -3, CLASSIC_AGAIN, CLASSIC_BAD, CLASSIC_FAIL, CLASSIC_OK,
	CLASSIC_ANSWER };

struct classic_bundle {
	unsigned char ik[32], spk[32], sig[64], pk[CLASSIC_KEYS][32];
	uint32_t spkid, pkid[CLASSIC_KEYS];
};

struct classic {
	int (*open)(void);
	void (*bundle)(struct classic_bundle *b);
	int (*build)(const char *jid, uint32_t id, const struct classic_bundle *b);
	int (*encrypt)(const char *jid, uint32_t id, const unsigned char *key,
	    size_t len, unsigned char *out, size_t *size, int *kex);
	int (*decrypt)(const char *jid, uint32_t id, int kex,
	    const unsigned char *in, size_t len, const unsigned char *pinned,
	    unsigned char *identity, unsigned char *key, size_t *size);
	int (*seal)(unsigned char *out, size_t *size, unsigned char *key,
	    size_t *keylen, unsigned char *iv, const unsigned char *text, size_t len);
	int (*unseal)(unsigned char *out, size_t *size, const unsigned char *key,
	    size_t keylen, const unsigned char *iv, size_t ivlen,
	    const unsigned char *in, size_t len);
	void (*print)(char out[65], const unsigned char *ik);
};

extern const struct classic classic0, classic2;

#endif
