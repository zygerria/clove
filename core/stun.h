#ifndef STUN_H
#define STUN_H

#include <netinet/in.h>
#include <stddef.h>

enum { STUN_MAX = 1500, STUN_HEAD = 20 };
enum { STUN_BIND = 1, STUN_ALLOCATE = 3, STUN_REFRESH, STUN_SEND = 6, STUN_DATA,
	STUN_PERMIT, STUN_CHANNEL };
enum { STUN_SAY = 0x10, STUN_OK = 0x100, STUN_NO = 0x110 };
enum { STUN_USER = 0x06, STUN_SIGNED = 0x08, STUN_ERROR = 0x09, STUN_NUMBER = 0x0c,
	STUN_LIFETIME = 0x0d, STUN_PEER = 0x12, STUN_BYTES = 0x13, STUN_REALM = 0x14,
	STUN_NONCE = 0x15, STUN_RELAYED = 0x16, STUN_TRANSPORT = 0x19, STUN_MAPPED = 0x20,
	STUN_PRIORITY = 0x24, STUN_USE = 0x25, STUN_MARK = 0x8028, STUN_CONTROLLED = 0x8029,
	STUN_CONTROLLING = 0x802a };

size_t stun_begin(unsigned char *p, int type, const unsigned char *id);
size_t stun_add(unsigned char *p, size_t n, int what, const void *v, size_t len);
size_t stun_number(unsigned char *p, size_t n, int what, unsigned long v);
size_t stun_address(unsigned char *p, size_t n, int what, const struct sockaddr_in *a);
size_t stun_sign(unsigned char *p, size_t n, const void *key, size_t len);
size_t stun_mark(unsigned char *p, size_t n);
int stun_type(const unsigned char *p, size_t n);
int stun_marked(const unsigned char *p, size_t n);
int stun_signed(const unsigned char *p, size_t n, const void *key, size_t len);
const unsigned char *stun_get(const unsigned char *p, size_t n, int what, size_t *len);
int stun_where(const unsigned char *p, size_t n, int what, struct sockaddr_in *out);
int stun_error(const unsigned char *p, size_t n);

#endif
