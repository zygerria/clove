#ifndef XMPP_H
#define XMPP_H

struct node {
	char *name, *text, **attr;
	struct node *child, *last, *next, *up;
	size_t len;
};

struct puzzle {
	const char *ask, *url;
	unsigned char *image;
	int len, wrong;
};

extern char xmpp_error[512], xmpp_jid[3072], xmpp_key[96];
extern int xmpp_route, xmpp_plain;
extern const char *xmpp_presence;

void xmpp_hangup(void);
int xmpp_connect(const char *domain, const char *host, int route, const char *key);
int xmpp_signup(const char *domain, const char *user, const char *pass,
    int (*solve)(const struct puzzle *p, char *out, size_t size));
int xmpp_bare(void);
int xmpp_login(const char *domain, const char *user, const char *pass);
int xmpp_send(const char *fmt, ...);
void xmpp_stanza(const char *fmt, ...);
char *xmpp_escape(const char *s);
struct node *xmpp_next(void);
struct node *xmpp_parse(const char *s, size_t len);
int xmpp_wait(int other, int file, int call, int share, int voice);
int xmpp_delete(void);
size_t xmpp_blur(size_t n, size_t step);
int xmpp_unbase64(const char *in, unsigned char *out, int size);
int xmpp_unsent(const char *id);
void xmpp_close(void);
void xmpp_end(void);

struct node *node_get(struct node *n, const char *name);
const char *node_attr(struct node *n, const char *key);
void node_free(struct node *n);

#endif
