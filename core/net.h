#ifndef NET_H
#define NET_H

#include <netinet/in.h>
#include <stddef.h>

enum { SAM, SOCKS, DIRECT };

struct place {
	char host[256], port[6];
	int tls, order;
};

extern char net_error[256];

int net_valid(const char *host);
int net_i2p(const char *host);
int net_onion(const char *host);
int net_tor(int on);
void net_patience(int fd, int seconds);
void net_forget(void);
int net_packets(int number, char *head, size_t max, char *dest, size_t size);
int net_packet_port(void);
int net_warm(int on);
int net_warmed(void);
int net_listen(char *out, size_t size);
int net_accept(void);
int net_meet(const char *dest);
int net_direct(char *out, size_t size);
int net_direct_ready(void);
int net_relay(struct sockaddr_in *out, const char *host, const char *port);
int net_stun(const char *addr);
const char *net_stun_now(void);
extern const char *notify, *opener, *copier, *player, *stopper, *windows, *recorder, *packer,
    *unpacker, *monitor;
extern const struct kind {
	const char *name, *ends, **run, *how;
} kinds[];
extern const struct tracker {
	const char *host, *names;
} trackers[];
int net_address(struct sockaddr_in *out, const char *s);
int net_places(const char *domain, struct place *out, int max);
int net_connect(const char *host, const char *port, int route);

#endif
