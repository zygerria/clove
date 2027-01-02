#ifndef SRTP_H
#define SRTP_H

#include <stddef.h>
#include <stdint.h>

enum { SRTP_KEY = 16, SRTP_SALT = 14, SRTP_MORE = 14, SRTP_MAX = 1500, SRTP_VOICES = 4 };

struct srtp {
	unsigned char key[2][SRTP_KEY], salt[2][SRTP_SALT], sign[2][20];
	struct {
		uint64_t top[2], seen[2];
		uint32_t ssrc;
		int on[2];
	} from[SRTP_VOICES];
	uint32_t turns, reports;
	uint16_t last;
	int begun;
};

int srtp_keys(struct srtp *s, const unsigned char *key, const unsigned char *salt);
size_t srtp_head(const unsigned char *p, size_t n);
int srtp_seal(struct srtp *s, unsigned char *p, size_t *n);
int srtp_open(struct srtp *s, unsigned char *p, size_t *n);
int srtp_seal_report(struct srtp *s, unsigned char *p, size_t *n);
int srtp_open_report(struct srtp *s, unsigned char *p, size_t *n);

#endif
