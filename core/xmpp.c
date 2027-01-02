#include <errno.h>
#include <expat.h>
#include <fcntl.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#include "net.h"
#include "xmpp.h"

#define STREAM "http://etherx.jabber.org/streams "
#define TLS "urn:ietf:params:xml:ns:xmpp-tls"
#define SASL "urn:ietf:params:xml:ns:xmpp-sasl"
#define FORM "jabber:x:data"
#define MORE "this server wants more than a name and a password. sign up on its " \
    "website, then use that account here"
#define SM "urn:xmpp:sm:3"
#define TIES "urn:xmpp:sasl-cb:0"
#define BIND "urn:ietf:params:xml:ns:xmpp-bind"

enum { MAXSTANZA = 1 << 20, MAXDEPTH = 64, MAXTREE = 16 * MAXSTANZA, PLACES = 8 };

struct out {
	struct out *next;
	char *text;
};

char xmpp_error[512], xmpp_jid[3072], xmpp_key[96];
int xmpp_route, xmpp_plain;
const char *xmpp_presence = "<presence/>";

static int fd = -1, depth, client;
static size_t used, heavy;
static SSL_CTX *ctx;
static SSL *ssl;
static XML_Parser parser;
static struct node *cur, *queue, *tail, *features;
static struct out *unsent, **unsent_end = &unsent;
static uint32_t acked, seen;
static char resume[1024], refusal[64];
static int counting, handling, quiet;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static int
fail(const char *why)
{
	size_t i;

	snprintf(xmpp_error, sizeof xmpp_error, "%s", why);
	for (i = 0; xmpp_error[i]; i++)
		if (xmpp_error[i] < 32 || xmpp_error[i] > 126)
			xmpp_error[i] = ' ';
	return 0;
}

static void *
need(void *p)
{
	if (!p) {
		fputs("out of memory\n", stderr);
		exit(1);
	}
	return p;
}

void
node_free(struct node *n)
{
	struct node *next;
	size_t i;

	for (; n; n = next) {
		next = n->next;
		node_free(n->child);
		for (i = 0; n->attr[i]; i++)
			free(n->attr[i]);
		free(n->attr);
		free(n->name);
		free(n->text);
		free(n);
	}
}

struct node *
node_get(struct node *n, const char *name)
{
	for (n = n ? n->child : NULL; n && strcmp(n->name, name); n = n->next)
		;
	return n;
}

const char *
node_attr(struct node *n, const char *key)
{
	size_t i;

	for (i = 0; n && n->attr[i]; i += 2)
		if (!strcmp(n->attr[i], key))
			return n->attr[i + 1];
	return "";
}

static void
on_ns(void *data, const char *prefix, const char *uri)
{
	(void)data;
	if (!depth && !prefix && uri && !strcmp(uri, "jabber:client"))
		client = 1;
}

static void
on_start(void *data, const char *name, const char **attr)
{
	struct node *n;
	size_t i, count = 0;

	(void)data;
	if (!depth++)
		return;
	if (depth > MAXDEPTH)
		return;
	heavy += sizeof *n + strlen(name);
	while (attr[count])
		heavy += sizeof *n->attr + strlen(attr[count++]);
	if (heavy > MAXTREE) {
		XML_StopParser(parser, XML_FALSE);
		return;
	}
	n = need(calloc(1, sizeof *n));
	n->name = need(strdup(name));
	n->text = need(strdup(""));
	n->attr = need(calloc(count + 1, sizeof *n->attr));
	for (i = 0; i < count; i++)
		n->attr[i] = need(strdup(attr[i]));
	if ((n->up = cur)) {
		if (cur->last)
			cur->last->next = n;
		else
			cur->child = n;
		cur->last = n;
	}
	cur = n;
}

static void
on_text(void *data, const char *s, int len)
{
	(void)data;
	if (!cur || depth > MAXDEPTH)
		return;
	cur->text = need(realloc(cur->text, cur->len + len + 1));
	memcpy(cur->text + cur->len, s, len);
	cur->len += len;
	cur->text[cur->len] = 0;
}

static void
on_end(void *data, const char *name)
{
	struct node *n = cur;

	(void)data;
	(void)name;
	if (depth-- > MAXDEPTH || !n)
		return;
	if (!(cur = n->up)) {
		if (queue)
			tail->next = n;
		else
			queue = n;
		tail = n;
		used = heavy = 0;
	}
}

static void
on_doctype(void *data, const char *a, const char *b, const char *c, int d)
{
	(void)data, (void)a, (void)b, (void)c, (void)d;
	XML_StopParser(parser, XML_FALSE);
}

static void handled(void);

static void
reset(void)
{
	while (cur && cur->up)
		cur = cur->up;
	node_free(cur);
	node_free(queue);
	handled();
	counting = quiet = 0;
	cur = queue = NULL;
	depth = used = heavy = client = 0;
	if (parser)
		XML_ParserFree(parser);
	parser = NULL;
}

void
xmpp_close(void)
{
	reset();
	node_free(features);
	features = NULL;
	if (ssl)
		SSL_free(ssl);
	ssl = NULL;
	if (fd >= 0)
		close(fd);
	fd = -1;
}

void
xmpp_end(void)
{
	if (fd >= 0)
		xmpp_send("</stream:stream>");
	xmpp_close();
	*resume = 0;
}

static char *
format(const char *fmt, va_list ap)
{
	va_list again;
	char *s;
	int n;

	va_copy(again, ap);
	n = vsnprintf(NULL, 0, fmt, ap);
	s = need(malloc(n + 1));
	vsnprintf(s, n + 1, fmt, again);
	va_end(again);
	return s;
}

static int
emit(const char *s)
{
	size_t n = strlen(s);

	if (fd < 0 || (ssl ? SSL_write(ssl, s, n) : (int)write(fd, s, n)) != (int)n) {
		shutdown(fd, SHUT_RDWR);
		return fail("connection lost");
	}
	return 1;
}

int
xmpp_send(const char *fmt, ...)
{
	va_list ap;
	char *s;
	int ok;

	va_start(ap, fmt);
	s = format(fmt, ap);
	va_end(ap);
	ok = emit(s);
	OPENSSL_cleanse(s, strlen(s));
	free(s);
	return ok;
}

void
xmpp_stanza(const char *fmt, ...)
{
	struct out *o = need(calloc(1, sizeof *o));
	va_list ap;

	va_start(ap, fmt);
	o->text = format(fmt, ap);
	va_end(ap);
	pthread_mutex_lock(&lock);
	*unsent_end = o;
	unsent_end = &o->next;
	if (counting && emit(o->text))
		emit("<r xmlns='" SM "'/>");
	pthread_mutex_unlock(&lock);
}

static int
whole(const unsigned char *p)
{
	int n = *p < 0x80 ? 1 : *p < 0xc2 ? 0 : *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : *p < 0xf5 ? 4 : 0, i;
	unsigned long c = n > 1 ? *p & 0xff >> (n + 1) : *p;

	for (i = 1; i < n; i++) {
		if (p[i] >> 6 != 2)
			return 0;
		c = c << 6 | (p[i] & 63);
	}
	return (n == 3 && (c < 0x800 || c >> 11 == 0x1b || c > 0xfffd)) ||
	    (n == 4 && (c < 0x10000 || c > 0x10ffff)) ? 0 : n;
}

char *
xmpp_escape(const char *s)
{
	static const char *from = "&<>'\"", *to[] =
	    { "&amp;", "&lt;", "&gt;", "&apos;", "&quot;" };
	char *out = need(malloc(strlen(s) * 6 + 1)), *o = out;
	const char *p;
	int n;

	for (; *s; s += n ? n : 1)
		if (!(n = whole((const unsigned char *)s)))
			*o++ = '?';
		else if ((p = strchr(from, *s)))
			o += sprintf(o, "%s", to[p - from]);
		else if ((unsigned char)*s >= 32 || *s == '\n' || *s == '\t')
			o = (char *)memcpy(o, s, n) + n;
	*o = 0;
	return out;
}

static void
ack(const char *h)
{
	uint32_t now = strtoul(h, NULL, 10), left = now - acked;
	struct out *o;

	pthread_mutex_lock(&lock);
	for (o = unsent; o && left; o = o->next)
		left--;
	if (left) {
		pthread_mutex_unlock(&lock);
		return;
	}
	for (; acked != now && (o = unsent); acked++) {
		if (!(unsent = o->next))
			unsent_end = &unsent;
		free(o->text);
		free(o);
	}
	acked = now;
	pthread_mutex_unlock(&lock);
}

int
xmpp_unsent(const char *id)
{
	struct out *o;
	char s[64];

	snprintf(s, sizeof s, "id='%s'", id);
	pthread_mutex_lock(&lock);
	for (o = unsent; o && !strstr(o->text, s); o = o->next)
		;
	pthread_mutex_unlock(&lock);
	return o != NULL;
}

static void
handled(void)
{
	seen += handling;
	handling = 0;
}

static int
take(void)
{
	char buf[4096];
	int len;

	ERR_clear_error();
	len = ssl ? SSL_read(ssl, buf, sizeof buf) : (int)read(fd, buf, sizeof buf);
	if (len <= 0) {
		if (ssl && SSL_get_error(ssl, len) == SSL_ERROR_WANT_READ)
			return -1;
		return fail("no answer from the server");
	}
	quiet = 0;
	if ((used += len) > MAXSTANZA ||
	    XML_Parse(parser, buf, len, 0) != XML_STATUS_OK)
		return fail("the server sent something broken");
	return 1;
}

static int
nudge(void)
{
	return counting && ++quiet < 3 && emit("<r xmlns='" SM "'/>") ? 1 :
	    fail("no answer from the server");
}

static int
control(void)
{
	struct node *n = queue;
	int ask, ok = 1;

	if (!n || ((ask = strcmp(n->name, SM " a")) && strcmp(n->name, SM " r")))
		return 0;
	queue = n->next;
	n->next = NULL;
	if (ask)
		ok = xmpp_send("<a xmlns='" SM "' h='%lu'/>", (unsigned long)seen);
	else
		ack(node_attr(n, "h"));
	node_free(n);
	return ok ? 1 : -1;
}

struct node *
xmpp_next(void)
{
	struct node *n;
	int ok;

	handled();
	for (;;) {
		if ((ok = control()) < 0)
			return NULL;
		if (ok)
			continue;
		if (queue)
			break;
		if (!(ok = take()) || (ok < 0 && !nudge()))
			return NULL;
	}
	n = queue;
	queue = n->next;
	n->next = NULL;
	handling = counting && !strncmp(n->name, "jabber:client ", 14);
	return n;
}

static struct node *
expect(const char *name)
{
	struct node *n = xmpp_next(), *why;

	if (!n || !strcmp(n->name, name))
		return n;
	why = strcmp(n->name, "jabber:client iq") ? n : n->child;
	while (why && why->child)
		why = why->child;
	if (why && why->next && *why->next->text)
		fail(why->next->text);
	else
		fail(why && strchr(why->name, ' ') ? strchr(why->name, ' ') + 1 :
		    "unexpected answer");
	node_free(n);
	return NULL;
}

static void
listen_to(XML_Parser p)
{
	XML_SetNamespaceDeclHandler(p, on_ns, NULL);
	XML_SetElementHandler(p, on_start, on_end);
	XML_SetCharacterDataHandler(p, on_text);
	XML_SetStartDoctypeDeclHandler(p, on_doctype);
}

struct node *
xmpp_parse(const char *s, size_t len)
{
	XML_Parser old = parser;
	struct node *was_cur = cur, *was_queue = queue, *was_tail = tail, *n;
	size_t was_used = used, was_heavy = heavy;
	int was_depth = depth, ok;

	cur = queue = NULL;
	heavy = 0;
	depth = 1;
	parser = need(XML_ParserCreateNS("UTF-8", ' '));
	listen_to(parser);
	ok = XML_Parse(parser, s, len, 1) == XML_STATUS_OK;
	XML_ParserFree(parser);
	while (cur && cur->up)
		cur = cur->up;
	node_free(cur);
	n = queue;
	parser = old;
	cur = was_cur;
	queue = was_queue;
	tail = was_tail;
	used = was_used;
	heavy = was_heavy;
	depth = was_depth;
	if (!ok) {
		node_free(n);
		n = NULL;
	}
	return n;
}

int
xmpp_wait(int other, int file, int call, int share, int voice)
{
	struct pollfd p[6];
	int n, flags;

	handled();
	for (;;) {
		if ((n = control()) < 0)
			return 0;
		if (n)
			return 3;
		if (queue)
			return 1;
		p[0].fd = fd;
		p[1].fd = other;
		p[2].fd = file;
		p[3].fd = call;
		p[4].fd = share;
		p[5].fd = voice;
		for (n = 0; n < 6; n++) {
			p[n].events = POLLIN;
			p[n].revents = 0;
		}
		n = poll(p, 6, SSL_pending(ssl) ? 0 : 60000);
		if (n < 0 && errno == EINTR)
			continue;
		if (n > 0 && p[1].revents)
			return 2;
		if (n > 0 && p[2].revents)
			return 4;
		if (n > 0 && p[3].revents)
			return 5;
		if (n > 0 && p[4].revents)
			return 6;
		if (n > 0 && p[5].revents)
			return 7;
		if (n < 0 || (!n && !SSL_pending(ssl))) {
			if (n < 0 || !nudge())
				return fail("no answer from the server");
			return 3;
		}
		flags = fcntl(fd, F_GETFL);
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
		n = take();
		fcntl(fd, F_SETFL, flags);
		if (!n)
			return 0;
	}
}

static int
stream(const char *domain, const char *then)
{
	reset();
	parser = need(XML_ParserCreateNS("UTF-8", ' '));
	listen_to(parser);
	if (!xmpp_send("<?xml version='1.0'?><stream:stream to='%s' "
	    "version='1.0' xmlns='jabber:client' "
	    "xmlns:stream='http://etherx.jabber.org/streams'>%s", domain, then))
		return 0;
	node_free(features);
	return (features = expect(STREAM "features")) != NULL;
}

static int
secure(const char *domain, int i2p, const char *key, int first)
{
	static const unsigned char alpn[] = "\013xmpp-client";
	unsigned char md[32];
	X509 *cert;
	int i, valid;

	if (!ctx) {
		ctx = need(SSL_CTX_new(TLS_client_method()));
		SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
		SSL_CTX_set_default_verify_paths(ctx);
	}
	ssl = need(SSL_new(ctx));
	SSL_set_fd(ssl, fd);
	SSL_set_tlsext_host_name(ssl, domain);
	SSL_set1_host(ssl, domain);
	if (first)
		SSL_set_alpn_protos(ssl, alpn, sizeof alpn - 1);
	SSL_set_verify(ssl, i2p ? SSL_VERIFY_NONE : SSL_VERIFY_PEER, NULL);
	if (SSL_connect(ssl) != 1)
		return fail(SSL_get_verify_result(ssl) == X509_V_OK ?
		    "tls failed" : "the server's certificate is not valid");
	if (!(cert = SSL_get0_peer_certificate(ssl)) ||
	    !X509_pubkey_digest(cert, EVP_sha256(), md, NULL))
		return fail("no certificate");
	valid = SSL_get_verify_result(ssl) == X509_V_OK;
	for (i = 0; i < 32; i++)
		sprintf(xmpp_key + i * 2, "%02x", md[i]);
	if (valid)
		strcpy(xmpp_key, "valid");
	if (*key && !valid && strcmp(key, xmpp_key))
		return fail("the server's key changed, someone may be in the middle");
	return 1;
}

void
xmpp_hangup(void)
{
	if (fd >= 0)
		shutdown(fd, SHUT_RDWR);
}

static int
upgrade(const char *domain, int i2p, const char *key)
{
	struct node *n;

	if (!node_get(features, TLS " starttls"))
		return fail("the server has no tls");
	if (!(n = expect(TLS " proceed")))
		return 0;
	node_free(n);
	return secure(domain, i2p, key, 0) && stream(domain, "");
}

static int
outside(const char *domain, const char *host, const char *key)
{
	struct place all[PLACES];
	int onion = net_onion(host), i,
	    n = strcasecmp(domain, host) ? 0 : net_places(domain, all, PLACES);

	if (!n) {
		snprintf(all[0].host, sizeof all[0].host, "%s", host);
		strcpy(all[0].port, "5222");
		all[0].tls = 0;
		n = 1;
	}
	for (i = 0; i < n; i++) {
		xmpp_close();
		if ((fd = net_connect(all[i].host, all[i].port, DIRECT)) < 0) {
			fail(net_error);
			continue;
		}
		net_patience(fd, onion || net_tor(-1) ? 60 : 20);
		if (all[i].tls ? secure(domain, 0, "", 1) && stream(domain, "") :
		    stream(domain, "<starttls xmlns='" TLS "'/>") && upgrade(domain, onion, onion ? key : "")) {
			net_patience(fd, 0);
			xmpp_route = DIRECT;
			return 1;
		}
	}
	xmpp_close();
	return 0;
}

int
xmpp_connect(const char *domain, const char *host, int route, const char *key)
{
	if (!net_valid(domain))
		return fail("bad domain");
	if (!net_i2p(host))
		return outside(domain, host, key);
	for (; route <= SOCKS; route++) {
		xmpp_close();
		if ((fd = net_connect(host, "5222", route)) < 0) {
			fail(net_error);
			continue;
		}
		if (route == SAM)
			net_patience(fd, 15);
		if (!stream(domain, "<starttls xmlns='" TLS "'/>")) {
			if (client)
				break;
			fail("not the xmpp client port");
			continue;
		}
		if (!client) {
			fail("not the xmpp client port");
			continue;
		}
		net_patience(fd, 0);
		if (!upgrade(domain, 1, key))
			break;
		xmpp_route = route;
		return 1;
	}
	xmpp_close();
	return 0;
}

static struct node *
answer(const char *id)
{
	struct node *n, *e, *t;

	*refusal = 0;
	for (;;) {
		if (!(n = xmpp_next()))
			return NULL;
		if (!strcmp(n->name, "jabber:client iq") &&
		    !strcmp(node_attr(n, "id"), id))
			break;
		if (!strcmp(n->name, STREAM "error")) {
			fail("the server closed the connection");
			node_free(n);
			return NULL;
		}
		node_free(n);
	}
	if (!strcmp(node_attr(n, "type"), "result"))
		return n;
	e = node_get(n, "jabber:client error");
	snprintf(refusal, sizeof refusal, "%s", e && e->child && strchr(e->child->name, ' ') ?
	    strchr(e->child->name, ' ') + 1 : "refused");
	t = node_get(e, "urn:ietf:params:xml:ns:xmpp-stanzas text");
	if (t && *t->text)
		fail(t->text);
	else
		fail(refusal);
	node_free(n);
	return NULL;
}

static int
plain(const char *s)
{
	size_t n = strlen(s);

	return n && n < 256 && !s[strspn(s, "abcdefghijklmnopqrstuvwxyz"
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")];
}

static struct node *
field(struct node *form, const char *name)
{
	struct node *f;

	for (f = form ? form->child : NULL; f; f = f->next)
		if (!strcmp(f->name, FORM " field") && !strcmp(node_attr(f, "var"), name))
			return f;
	return NULL;
}

static unsigned char *
image(struct node *query, struct node *asked, int *len)
{
	struct node *u, *d;
	const char *cid = "", *s;
	unsigned char *out;
	char *text, *t;

	u = node_get(asked, "urn:xmpp:media-element media");
	for (u = u ? u->child : NULL; u; u = u->next)
		if (!strncmp(u->text, "cid:", 4))
			cid = u->text + 4;
	for (d = query->child; d && (strcmp(d->name, "urn:xmpp:bob data") ||
	    strcmp(node_attr(d, "cid"), cid)); d = d->next)
		;
	if (!d)
		return NULL;
	text = t = need(malloc(strlen(d->text) + 1));
	for (s = d->text; *s; s++)
		if (!strchr(" \t\r\n", *s))
			*t++ = *s;
	*t = 0;
	out = need(malloc(strlen(text) + 1));
	if ((*len = xmpp_unbase64(text, out, strlen(text))) <= 0) {
		free(out);
		out = NULL;
	}
	free(text);
	return out;
}

static int
fill(const char *domain, struct node *query, const char *user, const char *pass,
    int wrong, int (*solve)(const struct puzzle *, char *, size_t))
{
	struct node *form = node_get(query, FORM " x"), *f, *asked;
	struct puzzle p = { "", "", NULL, 0, 0 };
	char word[256], *var, *value, *all, *old;
	const char *name, *v;
	int ok;

	if (!(asked = field(form, "ocr")) && !(asked = field(form, "qa")))
		return -1;
	for (f = form->child; f; f = f->next) {
		name = node_attr(f, "var");
		if (f != asked && node_get(f, FORM " required") && strcmp(name, "username") &&
		    strcmp(name, "password") && strcmp(node_attr(f, "type"), "hidden"))
			return fail(MORE);
	}
	p.wrong = wrong;
	if (!strcmp(node_attr(asked, "var"), "qa"))
		p.ask = node_attr(asked, "label");
	else
		p.image = image(query, asked, &p.len);
	if ((f = node_get(field(form, "captcha-fallback-url"), FORM " value")) ||
	    (f = node_get(node_get(asked, "urn:xmpp:media-element media"),
	    "urn:xmpp:media-element uri")))
		p.url = f->text;
	if (strncmp(p.url, "http://", 7) && strncmp(p.url, "https://", 8))
		p.url = "";
	for (v = p.url; *v > 32 && *v < 127; v++)
		;
	if (*v)
		p.url = "";
	if (!*p.ask && !p.image && !*p.url)
		return fail(MORE);
	*word = 0;
	fail("nothing is saved");
	ok = solve(&p, word, sizeof word);
	free(p.image);
	if (!ok)
		return 0;
	if (!*word)
		return 2;
	all = need(strdup(""));
	for (f = form->child; f; f = f->next) {
		name = node_attr(f, "var");
		v = f == asked ? word : !strcmp(name, "username") ? user :
		    !strcmp(name, "password") ? pass :
		    !strcmp(node_attr(f, "type"), "hidden") && node_get(f, FORM " value") ?
		    node_get(f, FORM " value")->text : NULL;
		if (!v || strcmp(f->name, FORM " field"))
			continue;
		var = xmpp_escape(name);
		value = xmpp_escape(v);
		old = all;
		all = need(malloc(strlen(old) + strlen(var) + strlen(value) + 64));
		sprintf(all, "%s<field var='%s'><value>%s</value></field>", old, var, value);
		OPENSSL_cleanse(old, strlen(old));
		OPENSSL_cleanse(value, strlen(value));
		free(old);
		free(value);
		free(var);
	}
	ok = xmpp_send("<iq type='set' id='signup' to='%s'><query xmlns='jabber:iq:register'>"
	    "<x xmlns='" FORM "' type='submit'>%s</x></query></iq>", domain, all);
	OPENSSL_cleanse(all, strlen(all));
	free(all);
	return ok;
}

int
xmpp_signup(const char *domain, const char *user, const char *pass,
    int (*solve)(const struct puzzle *p, char *out, size_t size))
{
	struct node *n;
	int asked = 0, wrong = 0;

	if (!plain(user) || !plain(pass))
		return fail("use only a-z, 0-9, dot, dash and underscore");
	for (;;) {
		if (!xmpp_send("<iq type='get' id='form' to='%s'>"
		    "<query xmlns='jabber:iq:register'/></iq>", domain) ||
		    (!(n = answer("form")) && !*refusal))
			return 0;
		if (!n && asked)
			return 0;
		asked = n && node_get(n, "jabber:iq:register query") ? fill(domain,
		    node_get(n, "jabber:iq:register query"), user, pass, wrong, solve) : -1;
		node_free(n);
		if (!asked)
			return 0;
		wrong = asked == 1;
		if (asked == 2)
			continue;
		if (asked < 0 && !xmpp_send("<iq type='set' id='signup' to='%s'>"
		    "<query xmlns='jabber:iq:register'><username>%s</username>"
		    "<password>%s</password></query></iq>", domain, user, pass))
			return 0;
		if ((n = answer("signup")))
			break;
		if (!strcmp(refusal, "conflict"))
			return fail("that name is taken");
		if (wrong && !strcmp(refusal, "not-allowed"))
			continue;
		if (strcmp(xmpp_error, refusal))
			return 0;
		return !strcmp(refusal, "not-allowed") || !strcmp(refusal, "service-unavailable") ?
		    fail("this server does not let you sign up, ask its admin") :
		    !strcmp(refusal, "bad-request") || !strcmp(refusal, "not-acceptable") ?
		    fail(MORE) : 0;
	}
	node_free(n);
	return 1;
}

int
xmpp_delete(void)
{
	struct node *n;

	if (!xmpp_send("<iq type='set' id='delete'><query xmlns='jabber:iq:register'>"
	    "<remove/></query></iq>") || !(n = answer("delete")))
		return 0;
	node_free(n);
	return 1;
}

size_t
xmpp_blur(size_t n, size_t step)
{
	size_t e, bits, mask;

	for (e = 0; n >> (e + 1); e++)
		;
	for (bits = 0; e >> bits; bits++)
		;
	mask = ((size_t)1 << (e - bits)) - 1;
	return (((n + mask) & ~mask) + step - 1) / step * step;
}

int
xmpp_unbase64(const char *in, unsigned char *out, int size)
{
	int n = strlen(in), len;

	if (!n || n % 4 || n / 4 * 3 > size || (int)strcspn(in, "=") < n - 2 ||
	    (in[n - 2] == '=' && in[n - 1] != '=') ||
	    (len = EVP_DecodeBlock(out, (const unsigned char *)in, n)) < 0)
		return -1;
	return len - (in[n - 1] == '=') - (in[n - 2] == '=');
}

static int
offered(const char *mech)
{
	struct node *n = node_get(features, SASL " mechanisms");

	for (n = n ? n->child : NULL; n; n = n->next)
		if (!strcmp(n->text, mech))
			return 1;
	return 0;
}

int
xmpp_bare(void)
{
	return offered("PLAIN") && !offered("SCRAM-SHA-256") && !offered("SCRAM-SHA-1") &&
	    !offered("SCRAM-SHA-256-PLUS") && !offered("SCRAM-SHA-1-PLUS");
}

static int
ties(const char *type)
{
	struct node *n = node_get(features, TIES " sasl-channel-binding");

	for (n = n ? n->child : NULL; n; n = n->next)
		if (!*type || !strcmp(node_attr(n, "type"), type))
			return 1;
	return 0;
}

static int
tie(int plus, const char **head, unsigned char *out, unsigned *len)
{
	static const char label[] = "EXPORTER-Channel-Binding";
	X509 *cert;
	int nid;

	*len = 0;
	*head = plus || ties("") ? "n,," : "y,,";
	if (!ties(""))
		return 1;
	if (!plus)
		return fail("the server contradicts itself about its login, "
		    "someone may be in the middle");
	if (ties("tls-exporter") && SSL_version(ssl) == TLS1_3_VERSION) {
		if (SSL_export_keying_material(ssl, out, 32, label, sizeof label - 1,
		    (const unsigned char *)"", 0, 1) != 1)
			return fail("could not tie the login to this connection");
		*head = "p=tls-exporter,,";
		*len = 32;
		return 1;
	}
	if (!ties("tls-server-end-point") && ties("tls-unique") &&
	    SSL_version(ssl) == TLS1_2_VERSION && (*len = SSL_get_finished(ssl, out, EVP_MAX_MD_SIZE))) {
		*head = "p=tls-unique,,";
		return 1;
	}
	if (!ties("tls-server-end-point"))
		return fail("the server ties logins to the connection in a way clove doesn't know, "
		    "someone may be in the middle");
	if (!(cert = SSL_get0_peer_certificate(ssl)) ||
	    !X509_get_signature_info(cert, &nid, NULL, NULL, NULL))
		return fail("could not tie the login to this connection");
	if (nid == NID_undef || nid == NID_md5 || nid == NID_sha1)
		nid = NID_sha256;
	if (!EVP_get_digestbynid(nid) || !X509_digest(cert, EVP_get_digestbynid(nid), out, len))
		return fail("could not tie the login to this connection");
	*head = "p=tls-server-end-point,,";
	return 1;
}

static int
simple(const char *user, const char *pass)
{
	char in[600], b64[sizeof in / 3 * 4 + 5];
	struct node *a;
	int n;

	if (!xmpp_plain || strcmp(xmpp_key, "valid"))
		return fail("the server wants to read your password. clove only lets it if you said yes "
		    "when you added the account, and if its certificate is valid");
	n = snprintf(in, sizeof in, "%c%s%c%s", 0, user, 0, pass);
	if (n >= (int)sizeof in)
		return fail("bad name or password");
	EVP_EncodeBlock((unsigned char *)b64, (unsigned char *)in, n);
	n = xmpp_send("<auth xmlns='" SASL "' mechanism='PLAIN'>%s</auth>", b64);
	OPENSSL_cleanse(in, sizeof in);
	OPENSSL_cleanse(b64, sizeof b64);
	if (!n || !(a = expect(SASL " success")))
		return 0;
	node_free(a);
	return 1;
}

static int
scram(const char *user, const char *pass)
{
	int best = offered("SCRAM-SHA-256") || offered("SCRAM-SHA-256-PLUS"),
	    plus = offered(best ? "SCRAM-SHA-256-PLUS" : "SCRAM-SHA-1-PLUS");
	const EVP_MD *md = best ? EVP_sha256() : EVP_sha1();
	unsigned char rnd[18], salted[64], key[64], stored[64], sig[64], raw[1024],
	    bond[32 + EVP_MAX_MD_SIZE];
	char nonce[25], first[1400], last[1300], all[4096], b64[2048], tied[160], *r, *s, *i;
	const char *head;
	unsigned len, k, size;
	int n, iter;
	struct node *a;

	if (!best && !plus && !offered("SCRAM-SHA-1"))
		return fail("the server has no safe login method");
	if (!tie(plus, &head, bond + 32, &size))
		return 0;
	memcpy(bond + 32 - strlen(head), head, strlen(head));
	EVP_EncodeBlock((unsigned char *)tied, bond + 32 - strlen(head), strlen(head) + size);
	if (RAND_bytes(rnd, sizeof rnd) != 1)
		return fail("no randomness");
	EVP_EncodeBlock((unsigned char *)nonce, rnd, sizeof rnd);
	n = snprintf(first, sizeof first, "%sn=%s,r=%s", head, user, nonce);
	EVP_EncodeBlock((unsigned char *)b64, (unsigned char *)first, n);
	if (!xmpp_send("<auth xmlns='" SASL "' mechanism='SCRAM-SHA-%s%s'>%s</auth>",
	    best ? "256" : "1", *head == 'p' ? "-PLUS" : "", b64) ||
	    !(a = expect(SASL " challenge")))
		return 0;
	n = xmpp_unbase64(a->text, raw, sizeof raw - 1);
	node_free(a);
	if (n < 0)
		return fail("bad login challenge");
	raw[n] = 0;
	snprintf(all, sizeof all, "%s,%s", first + strlen(head), (char *)raw);
	if (strncmp((r = (char *)raw), "r=", 2) || !(s = strstr(r, ",s=")) ||
	    !(i = strstr(s, ",i=")) || strncmp(r + 2, nonce, strlen(nonce)))
		return fail("bad login challenge");
	*s = *i = 0;
	iter = atoi(i + 3);
	if (iter < 4096 || iter > 10000000)
		return fail("bad login challenge");
	snprintf(last, sizeof last, "c=%s,%s", tied, r);
	strncat(all, ",", sizeof all - strlen(all) - 1);
	strncat(all, last, sizeof all - strlen(all) - 1);
	if ((n = xmpp_unbase64(s + 3, sig, sizeof sig)) < 0)
		return fail("bad login challenge");
	len = EVP_MD_get_size(md);
	PKCS5_PBKDF2_HMAC(pass, strlen(pass), sig, n, iter, md, len, salted);
	HMAC(md, salted, len, (unsigned char *)"Client Key", 10, key, NULL);
	EVP_Digest(key, len, stored, NULL, md, NULL);
	HMAC(md, stored, len, (unsigned char *)all, strlen(all), sig, NULL);
	for (k = 0; k < len; k++)
		key[k] ^= sig[k];
	EVP_EncodeBlock((unsigned char *)b64, key, len);
	n = snprintf(first, sizeof first, "%s,p=%s", last, b64);
	EVP_EncodeBlock((unsigned char *)b64, (unsigned char *)first, n);
	HMAC(md, salted, len, (unsigned char *)"Server Key", 10, key, NULL);
	HMAC(md, key, len, (unsigned char *)all, strlen(all), sig, NULL);
	OPENSSL_cleanse(salted, sizeof salted);
	if (!xmpp_send("<response xmlns='" SASL "'>%s</response>", b64) ||
	    !(a = expect(SASL " success")))
		return 0;
	n = xmpp_unbase64(a->text, raw, sizeof raw - 1);
	node_free(a);
	raw[n < 0 ? 0 : n] = 0;
	EVP_EncodeBlock((unsigned char *)b64, sig, len);
	if (strncmp((char *)raw, "v=", 2) || strcmp((char *)raw + 2, b64))
		return fail("the server could not prove it knows your password");
	return 1;
}

static void
forget(void)
{
	static const char ask[] = "<iq type='get' id='roster'><query xmlns='jabber:iq:roster'/></iq>";
	struct out **p = &unsent, *o;
	int i;

	while ((o = *p)) {
		if (!strncmp(o->text, "<message", 8) || !strncmp(o->text, "<iq type='set'", 14) ||
		    !strncmp(o->text, "<presence type='subscribe'", 26)) {
			p = &o->next;
			continue;
		}
		*p = o->next;
		free(o->text);
		free(o);
	}
	unsent_end = p;
	for (i = 0; i < 2; i++) {
		o = need(calloc(1, sizeof *o));
		o->text = need(strdup(i ? ask : xmpp_presence));
		if (!(o->next = unsent))
			unsent_end = &o->next;
		unsent = o;
	}
}

static int
resend(int fresh)
{
	struct out *o;
	int ok = 1;

	net_patience(fd, 60);
	pthread_mutex_lock(&lock);
	if (fresh)
		forget();
	counting = 1;
	for (o = unsent; ok && o; o = o->next)
		ok = emit(o->text);
	ok = ok && emit("<r xmlns='" SM "'/>");
	pthread_mutex_unlock(&lock);
	return ok;
}

int
xmpp_login(const char *domain, const char *user, const char *pass)
{
	static const char bind[] = "<iq type='set' id='bind'>"
	    "<bind xmlns='" BIND "'/></iq>";
	struct node *n, *jid;
	const char *p;
	char *id;
	int again;

	for (p = pass; *p > 31 && *p < 127; p++)
		;
	if (!plain(user) || !*pass || *p)
		return fail("bad name or password");
	if (!(xmpp_bare() ? simple(user, pass) : scram(user, pass)))
		return 0;
	if (*resume) {
		if (!stream(domain, "") || !xmpp_send("<resume xmlns='" SM
		    "' h='%lu' previd='%s'/>", (unsigned long)seen, resume))
			return 0;
		if (!(n = xmpp_next()))
			return 0;
		if (*node_attr(n, "h"))
			ack(node_attr(n, "h"));
		again = !strcmp(n->name, SM " resumed");
		node_free(n);
		if (again)
			return resend(0) ? 2 : 0;
		*resume = 0;
		if (!xmpp_send("%s", bind))
			return 0;
	} else if (!stream(domain, bind)) {
		return 0;
	}
	if (!node_get(features, SM " sm"))
		return fail("the server can't resume, messages could get lost");
	if (!xmpp_send("<enable xmlns='" SM "' resume='true'/>") ||
	    !(n = answer("bind")))
		return 0;
	jid = node_get(node_get(n, BIND " bind"), BIND " jid");
	snprintf(xmpp_jid, sizeof xmpp_jid, "%s", jid ? jid->text : "");
	node_free(n);
	if (!*xmpp_jid)
		return fail("the server gave no address");
	if (!(n = expect(SM " enabled")))
		return 0;
	id = xmpp_escape(node_attr(n, "id"));
	if (strlen(id) < sizeof resume)
		strcpy(resume, id);
	free(id);
	node_free(n);
	acked = seen = 0;
	return resend(1);
}
