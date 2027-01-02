#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "file.h"
#include "net.h"
#include "omemo.h"
#include "photo.h"
#include "text.h"
#include "store.h"

#define UPLOAD "urn:xmpp:http:upload:0"
#define DISCO "http://jabber.org/protocol/disco#"

enum { KEY = 32, IV = 12, TAG = 16, CHUNK = 16384, URL = 2048, ITEMS = 32,
	PAGE = 1 << 19, TITLE = 200, PHOTO = 1 << 27, STEP = 4096, TAIL = 24,
	PATIENCE = 180 };
enum { NONE, LOOKING, ASKING };

struct url {
	char host[256], port[6], path[URL];
	int plain, fd;
};

static const long long largest = 1LL << 30;
static char peer[256], shown[256], remote[64], service[256], *held;
static char extra[2 * TITLE + 32];
static size_t pending;
static long long size, full, limit;
static int naked, arrived;
static int source = -1, news = -1, state, looking, getting, outside;
static time_t asked;
static pid_t worker;
static unsigned char *photo;

static int
split(struct url *u, const char *s, const char *scheme)
{
	size_t n = strlen(scheme), len;
	const char *p;

	if (strncmp(s, scheme, n) || strlen(s) >= URL)
		return 0;
	s += n;
	len = strcspn(s, ":/#");
	if (!len || len >= sizeof u->host)
		return 0;
	snprintf(u->host, sizeof u->host, "%.*s", (int)len, s);
	u->plain = !strcmp(scheme, "http://");
	strcpy(u->port, u->plain ? "80" : "443");
	s += len;
	if (*s == ':') {
		len = strspn(++s, "0123456789");
		if (!len || len > 5)
			return 0;
		snprintf(u->port, sizeof u->port, "%.*s", (int)len, s);
		s += len;
	}
	if (*s != '/')
		return 0;
	snprintf(u->path, sizeof u->path, "%.*s", (int)strcspn(s, "#"), s);
	for (p = u->path; *p; p++)
		if (*p <= ' ' || *p > '~')
			return 0;
	return net_valid(u->host) &&
	    (net_i2p(u->host) || outside || !net_i2p(store_text("host")));
}

static int
secrets(const char *link, unsigned char *iv, size_t *ivlen, unsigned char *key)
{
	const char *s = strchr(link, '#');
	unsigned char all[KEY + 16];
	size_t n = s ? strcspn(++s, "\n") : 0, i;
	unsigned c;

	if ((n != 2 * (KEY + IV) && n != 2 * (KEY + 16)) ||
	    strspn(s, "0123456789abcdefABCDEF") != n)
		return 0;
	for (i = 0; i < n / 2; i++) {
		sscanf(s + 2 * i, "%2x", &c);
		all[i] = c;
	}
	*ivlen = n / 2 - KEY;
	memcpy(iv, all, *ivlen);
	memcpy(key, all + *ivlen, KEY);
	OPENSSL_cleanse(all, sizeof all);
	return 1;
}

int
file_link(const char *text)
{
	const char *end = text + strcspn(text, " \n\t");

	return !strncmp(text, "aesgcm://", 9) &&
	    (!*end || (*end == '\n' && end[1] && !strchr(end + 1, '\n')));
}

static void
tidy(char *out, size_t max, const char *s, size_t len)
{
	const char *start = s + len, *dot = NULL;
	size_t i, n = 0, tail;

	while (start > s && start[-1] != '/')
		start--;
	len -= start - s;
	for (i = 0; i < len; i++)
		dot = start[i] == '.' ? start + i : dot;
	tail = dot && start + len - dot < 10 ? start + len - dot : 0;
	for (i = 0; i < len && n < max - 1; i++) {
		if (n >= 90 && i < len - tail)
			i = len - tail;
		if (i == len || n >= 100)
			break;
		if (strchr("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
		    "0123456789-_", start[i]) || (start[i] == '.' && n))
			out[n++] = start[i];
		else if (n && out[n - 1] != '_')
			out[n++] = '_';
	}
	out[n] = 0;
	if (!n)
		snprintf(out, max, "file");
}

void
file_name(char *out, size_t max, const char *link)
{
	const char *name = strchr(link, '\n');

	if (name && strncmp(name + 1, "data:", 5))
		tidy(out, max, name + 1, strlen(name + 1));
	else
		tidy(out, max, link, strcspn(link, "#?\n"));
}

static void
say(int out, const char *what)
{
	if (write(out, what, strlen(what)) < 0 || write(out, "\n", 1) < 0)
		_exit(1);
}

static void
quit(int out, const char *why)
{
	say(out, why);
	_exit(1);
}

static SSL *
dial(struct url *u, int out)
{
	int i2p = net_i2p(u->host), route = !i2p ? DIRECT :
	    xmpp_route == SOCKS ? SOCKS : SAM, fd;
	SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
	SSL *ssl;

	if (!ctx)
		quit(out, "!out of memory");
	SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION);
	SSL_CTX_set_default_verify_paths(ctx);
	for (; route <= (i2p ? SOCKS : DIRECT); route++) {
		if ((fd = net_connect(u->host, u->port, route)) < 0)
			continue;
		if (route == SOCKS && xmpp_route != SOCKS)
			say(out, "~the private i2p connection failed, using the router's "
			    "shared proxy, so this can be linked to your other i2p traffic");
		if (route == SAM)
			net_patience(fd, 30);
		u->fd = fd;
		if (u->plain)
			return NULL;
		if (!(ssl = SSL_new(ctx)))
			quit(out, "!out of memory");
		SSL_set_fd(ssl, fd);
		SSL_set_tlsext_host_name(ssl, u->host);
		SSL_set1_host(ssl, u->host);
		SSL_set_verify(ssl, i2p || net_onion(u->host) ? SSL_VERIFY_NONE : SSL_VERIFY_PEER, NULL);
		if (SSL_connect(ssl) == 1) {
			net_patience(fd, 0);
			return ssl;
		}
		snprintf(net_error, sizeof net_error, "no tls on the file server");
		SSL_free(ssl);
		close(fd);
	}
	say(out, "!could not reach the file server");
	quit(out, net_error);
	return NULL;
}

static void
answer(SSL *ssl, int out, char *head, size_t max)
{
	size_t n = 0;

	while (n < max - 1 && SSL_read(ssl, head + n, 1) == 1) {
		head[++n] = 0;
		if (n > 3 && !strcmp(head + n - 4, "\r\n\r\n"))
			break;
	}
	head[n] = 0;
	if (strncmp(head, "HTTP/1.", 7) || strlen(head) < 12 ||
	    strspn(head + 9, "0123456789") < 3)
		quit(out, "!the file server gave no answer");
	if (head[9] != '2') {
		head[12] = 0;
		say(out, "!the file server refused");
		quit(out, head + 9);
	}
}

static void
progress(int out, long long now, long long all)
{
	static int last;
	int part = now * 4 / all;
	char s[16];

	if (part == last || part > 3)
		return;
	last = part;
	snprintf(s, sizeof s, "%%%d", part * 25);
	say(out, s);
}

static int
tail(unsigned char *out, const unsigned char *key, long long n)
{
	unsigned char sum[EVP_MAX_MD_SIZE];
	int i;

	if (EVP_Digest(key, KEY, sum, NULL, EVP_sha256(), NULL) != 1)
		return 0;
	memcpy(out, sum, TAIL - 8);
	for (i = 0; i < 8; i++)
		out[TAIL - 8 + i] = n >> (56 - 8 * i);
	return 1;
}

static int
shorten(int fd, const unsigned char *key, long long all)
{
	unsigned char end[TAIL], want[TAIL];
	long long n = 0;
	int i;

	if (all <= TAIL || pread(fd, end, TAIL, all - TAIL) != TAIL)
		return all <= TAIL;
	for (i = 0; i < 8; i++)
		n = (unsigned long long)n << 8 | end[TAIL - 8 + i];
	if (!tail(want, key, n))
		return 0;
	return n <= 0 || n > all - TAIL || memcmp(end, want, TAIL) || !ftruncate(fd, n);
}

static void
upload(const char *put, const char *get, const char *extra, int in, int out)
{
	unsigned char key[KEY], iv[IV], buf[CHUNK], enc[CHUNK], tag[TAG], end[TAIL];
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	char head[8192], link[URL + 128], *p;
	struct url u;
	long long at = 0;
	ssize_t got;
	SSL *ssl;
	int n, i;

	if (!split(&u, put, "https://"))
		quit(out, "!the server gave a bad address");
	ssl = dial(&u, out);
	if (!c || RAND_bytes(key, KEY) != 1 || RAND_bytes(iv, IV) != 1 ||
	    !tail(end, key, size) ||
	    EVP_EncryptInit_ex(c, EVP_aes_256_gcm(), NULL, key, iv) != 1)
		quit(out, "!encryption failed");
	n = snprintf(head, sizeof head, "PUT %s HTTP/1.0\r\nHost: %s:%s\r\n"
	    "Content-Type: application/octet-stream\r\nContent-Length: %lld\r\n%s\r\n",
	    u.path, u.host, u.port, full + (naked ? 0 : TAG), extra);
	if (n >= (int)sizeof head || SSL_write(ssl, head, n) != n)
		quit(out, "!connection lost");
	while (at < full) {
		got = at < size ? size - at : at < full - TAIL ? full - TAIL - at : TAIL;
		got = got < CHUNK ? got : CHUNK;
		if (at >= full - TAIL && at >= size)
			memcpy(buf, end, got);
		else if (at >= size)
			memset(buf, 0, got);
		else if (photo)
			memcpy(buf, photo + at, got);
		else
			got = read(in, buf, got);
		if (got <= 0)
			quit(out, "!the file changed while sending");
		n = got;
		if ((!naked && EVP_EncryptUpdate(c, enc, &n, buf, got) != 1) ||
		    SSL_write(ssl, naked ? buf : enc, n) != n)
			quit(out, "!connection lost");
		at += got;
		progress(out, at, full);
	}
	if (naked) {
		answer(ssl, out, head, sizeof head);
		sprintf(link, "=%.*s", (int)strcspn(get, "#"), get);
		say(out, link);
		_exit(0);
	}
	if (EVP_EncryptFinal_ex(c, enc, &n) != 1 ||
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, tag) != 1 ||
	    SSL_write(ssl, tag, TAG) != TAG)
		quit(out, "!connection lost");
	answer(ssl, out, head, sizeof head);
	p = link + sprintf(link, "=aesgcm%.*s#", (int)strcspn(get + 5, "#"), get + 5);
	for (i = 0; i < IV; i++)
		p += sprintf(p, "%02x", iv[i]);
	for (i = 0; i < KEY; i++)
		p += sprintf(p, "%02x", key[i]);
	say(out, link);
	_exit(0);
}

static int
place(char *dir, size_t max)
{
	const char *home = getenv("HOME");

	if (!home || snprintf(dir, max, "%s/Downloads", home) >= (int)max)
		return 0;
	return !mkdir(dir, 0700) || errno == EEXIST;
}

static void
download(const char *where, int out)
{
	unsigned char key[KEY], iv[16], tag[TAG], buf[CHUNK], dec[CHUNK];
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	char head[16384], dir[2048], tmp[2100], path[2300], name[128], *p;
	struct url u;
	long long left = -1, all;
	size_t ivlen;
	SSL *ssl;
	int n, fd, i, have = 0;

	if (!split(&u, where, "aesgcm://") || !secrets(where, iv, &ivlen, key))
		quit(out, "!not a link clove may open");
	if (!place(dir, sizeof dir))
		quit(out, "!no place for downloads");
	ssl = dial(&u, out);
	n = snprintf(head, sizeof head, "GET %s HTTP/1.0\r\nHost: %s:%s\r\n\r\n",
	    u.path, u.host, u.port);
	if (SSL_write(ssl, head, n) != n)
		quit(out, "!connection lost");
	answer(ssl, out, head, sizeof head);
	for (p = head; (p = strchr(p, '\n')); )
		if (!strncasecmp(++p, "content-length:", 15))
			left = strtoll(p + 15, NULL, 10);
	if (left < TAG)
		quit(out, "!the file server gave no size");
	if (left > largest)
		quit(out, "!the file is too big");
	all = left;
	if (!c || EVP_DecryptInit_ex(c, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
	    EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_IVLEN, ivlen, NULL) != 1 ||
	    EVP_DecryptInit_ex(c, NULL, NULL, key, iv) != 1)
		quit(out, "!decryption failed");
	snprintf(tmp, sizeof tmp, "%s/.clove-%ld.part", dir, (long)getpid());
	unlink(tmp);
	if ((fd = open(tmp, O_RDWR | O_CREAT | O_EXCL, 0600)) < 0)
		quit(out, "!could not write the file");
	for (left -= TAG; left > 0; left -= n) {
		n = SSL_read(ssl, buf, left < CHUNK ? left : CHUNK);
		if (n <= 0 || EVP_DecryptUpdate(c, dec, &i, buf, n) != 1 ||
		    write(fd, dec, i) != i) {
			unlink(tmp);
			quit(out, n <= 0 ? "!connection lost" : "!could not write the file");
		}
		progress(out, all - left, all);
	}
	while (have < TAG && (n = SSL_read(ssl, tag + have, TAG - have)) > 0)
		have += n;
	if (have < TAG) {
		unlink(tmp);
		quit(out, "!connection lost");
	}
	if (EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, tag) != 1 ||
	    EVP_DecryptFinal_ex(c, dec, &n) != 1) {
		unlink(tmp);
		quit(out, "!the file is damaged or was changed, thrown away");
	}
	if (!shorten(fd, key, all - TAG) || fsync(fd) || close(fd)) {
		unlink(tmp);
		quit(out, "!could not write the file");
	}
	file_name(name, sizeof name, where);
	for (i = 0; i < 1000; i++) {
		if (i)
			snprintf(path, sizeof path, "%s/%d-%s", dir, i, name);
		else
			snprintf(path, sizeof path, "%s/%s", dir, name);
		if (!link(tmp, path))
			break;
		if (errno != EEXIST)
			i = 1000;
	}
	unlink(tmp);
	if (i >= 1000)
		quit(out, "!could not write the file");
	*head = '=';
	snprintf(head + 1, sizeof head - 1, "%s", path);
	say(out, head);
	_exit(0);
}

static size_t
letter(char *out, unsigned long c)
{
	int n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4, i;

	if (c < 33 || (c > 126 && c < 160) || (c >= 0xd800 && c < 0xe000) || (c & 0xfffe) == 0xfffe ||
	    c > 0x10ffff) {
		*out = ' ';
		return 1;
	}
	for (i = n; --i; c >>= 6)
		out[i] = 0x80 | (c & 63);
	*out = n == 1 ? c : (0xf00 >> n & 0xff) | c;
	return n;
}

static unsigned long
symbol(const char **s, int json)
{
	static const struct { const char *name; int c; } names[] = { { "amp;", '&' },
	    { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' }, { "apos;", '\'' },
	    { "nbsp;", ' ' } };
	const unsigned char *p = (const unsigned char *)*s;
	unsigned long c = *p, low;
	int i, n;
	char *end;

	(*s)++;
	if (json && c == '\\' && p[1]) {
		(*s)++;
		if (p[1] != 'u')
			return strchr("nrtbf", p[1]) ? ' ' : p[1];
		if (sscanf(*s, "%4lx%n", &c, &n) != 1 || n != 4)
			return ' ';
		*s += 4;
		if (c >> 10 == 0x36 && sscanf(*s, "\\u%4lx%n", &low, &n) == 1 && n == 6 &&
		    low >> 10 == 0x37) {
			*s += 6;
			c = 0x10000 + ((c & 0x3ff) << 10 | (low & 0x3ff));
		}
		return c;
	}
	if (!json && c == '&') {
		for (i = 0; i < 6; i++)
			if (!strncmp(*s, names[i].name, strlen(names[i].name))) {
				*s += strlen(names[i].name);
				return names[i].c;
			}
		if (**s != '#')
			return c;
		i = (*s)[1] == 'x' || (*s)[1] == 'X';
		low = strtoul(*s + 1 + i, &end, i ? 16 : 10);
		if (*end != ';')
			return c;
		*s = end + 1;
		return low;
	}
	if (c < 0x80)
		return c;
	n = c >= 0xf0 && c < 0xf5 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xc2 && c < 0xe0 ? 1 : 0;
	if (!n)
		return '?';
	c &= 0x3f >> n;
	for (i = 1; i <= n; i++) {
		if (p[i] >> 6 != 2)
			return '?';
		c = c << 6 | (p[i] & 63);
	}
	*s += n;
	return c;
}

static void
title(char *out, const char *s, const char *end, int json)
{
	size_t n = 0;

	while (s < end && n < TITLE && !(json && *s == '"')) {
		n += letter(out + n, symbol(&s, json));
		if (out[n - 1] == ' ' && (n == 1 || out[n - 2] == ' '))
			n--;
	}
	while (n && out[n - 1] == ' ')
		n--;
	out[n] = 0;
	text_plain(out, 0);
}

static int
web(struct url *u, const char *link)
{
	char s[URL];
	const char *rest = strstr(link, "://");

	if (!rest || snprintf(s, sizeof s, "%s%s", link,
	    strchr(rest + 3, '/') ? "" : "/") >= (int)sizeof s)
		return 0;
	return (split(u, s, "https://") || (split(u, s, "http://") && net_i2p(u->host))) &&
	    (net_i2p(u->host) || !strcmp(store_text("previews"), "on"));
}

static void
fetch(const char *link, int out)
{
	static char page[PAGE];
	char s[URL], one[TITLE + 8], two[TITLE + 8] = "", line[2 * TITLE + 32];
	const char *p, *end, *host;
	struct url u;
	size_t n;
	SSL *ssl;
	int got, tries, video, i2p;

	outside = 1;
	if (!web(&u, link))
		_exit(1);
	i2p = net_i2p(u.host);
	alarm(i2p || net_tor(-1) ? 40 : 10);
	host = u.host + (!strncmp(u.host, "www.", 4) ? 4 : !strncmp(u.host, "m.", 2) ? 2 :
	    !strncmp(u.host, "music.", 6) ? 6 : 0);
	video = !strcmp(host, "youtube.com") || !strcmp(host, "youtu.be");
	if (video) {
		n = sprintf(s, "https://www.youtube.com/oembed?format=json&url=");
		for (p = link; *p && n < sizeof s - 4; p++)
			n += sprintf(s + n, "%%%02X", (unsigned char)*p);
		if (*p || !web(&u, s))
			_exit(1);
	}
	for (tries = 0;; tries++) {
		ssl = dial(&u, out);
		n = snprintf(page, sizeof page, "GET %s HTTP/1.0\r\nHost: %s%s%s\r\n"
		    "User-Agent: Mozilla/5.0\r\nAccept: */*\r\n\r\n", u.path, u.host,
		    strcmp(u.port, u.plain ? "80" : "443") ? ":" : "",
		    strcmp(u.port, u.plain ? "80" : "443") ? u.port : "");
		if ((ssl ? SSL_write(ssl, page, n) : write(u.fd, page, n)) != (int)n)
			_exit(1);
		for (n = 0; n < sizeof page - 1 && (got = ssl ?
		    SSL_read(ssl, page + n, sizeof page - 1 - n) :
		    read(u.fd, page + n, sizeof page - 1 - n)) > 0; )
			n += got;
		page[n] = 0;
		if (n < 12 || strncmp(page, "HTTP/1.", 7) || !(end = strstr(page, "\r\n\r\n")))
			_exit(1);
		if (page[9] == '2')
			break;
		for (p = page; page[9] == '3' && p < end && (p = strchr(p, '\n')); )
			if (!strncasecmp(++p, "location:", 9))
				break;
		if (page[9] != '3' || !p || p >= end || tries == 3)
			_exit(1);
		p += 9 + strspn(p + 9, " ");
		n = strcspn(p, "\r\n");
		if (*p == '/' && p[1] != '/')
			got = snprintf(s, sizeof s, "http%s://%s:%s%.*s", u.plain ? "" : "s",
			    u.host, u.port, (int)n, p);
		else
			got = snprintf(s, sizeof s, "%.*s", (int)n, p);
		if (got >= (int)sizeof s || !web(&u, s) || net_i2p(u.host) != i2p)
			_exit(1);
		SSL_free(ssl);
		close(u.fd);
	}
	p = end;
	if (video) {
		if (!(p = strstr(end, "\"title\":\"")))
			_exit(1);
		title(one, p + 9, page + n, 1);
		if ((p = strstr(end, "\"author_name\":\"")))
			title(two, p + 15, page + n, 1);
	} else {
		while (*p && strncasecmp(p, "<title", 6))
			p++;
		if (!(p = strchr(p, '>')))
			_exit(1);
		for (end = ++p; *end && strncasecmp(end, "</title", 7); end++)
			;
		title(one, p, end, 0);
	}
	if (!*one)
		_exit(1);
	snprintf(line, sizeof line, "> %s%s%s", one, *two ? "\v> " : "", two);
	say(out, line);
	_exit(0);
}

static void
finish(void)
{
	if (source >= 0)
		close(source);
	source = -1;
	state = NONE;
	free(photo);
	photo = NULL;
}

static int
undress(void)
{
	unsigned char head[16] = { 0 }, spare[sizeof head + PHOTO_ROOM], *all = NULL;
	size_t len = 0;
	int ok;

	if (pread(source, head, sizeof head, 0) < 0)
		return 0;
	ok = photo_clean(head, sizeof head, spare, &len);
	if (ok == PHOTO_CLEAN || ok == PHOTO_BROKEN)
		ok = size <= PHOTO && (all = malloc(size)) &&
		    (photo = malloc(size + PHOTO_ROOM)) &&
		    pread(source, all, size, 0) == size ?
		    photo_clean(all, size, photo, &len) : PHOTO_BROKEN;
	free(all);
	if (ok == PHOTO_HIDDEN)
		ui_note(shown, "this kind of file can say where and when it was made, "
		    "clove can't take that out");
	if (ok == PHOTO_BROKEN)
		ui_note(shown, "not sent, it looks damaged, so what is hidden in it, like "
		    "where it was taken, can't be taken out");
	if (ok == PHOTO_CLEAN) {
		if ((long long)len != size)
			ui_note(shown, "took out what is hidden in it, like where and when "
			    "it was taken");
		size = len;
	} else {
		free(photo);
		photo = NULL;
	}
	return ok != PHOTO_BROKEN;
}

static int
start(void)
{
	int p[2], fd;

	if (pipe(p))
		return -1;
	fflush(stdout);
	if ((worker = fork()) < 0) {
		worker = 0;
		close(p[0]);
		close(p[1]);
		return -1;
	}
	if (worker) {
		close(p[1]);
		news = p[0];
		return 0;
	}
	for (fd = 3; fd < 1024; fd++)
		if (fd != p[1] && fd != source)
			close(fd);
	net_forget();
	return p[1];
}

static void
ask(void)
{
	asked = time(NULL);
	if (*service && limit && size + (naked ? 0 : TAG) > limit) {
		ui_note(shown, "too big for your server");
		finish();
		return;
	}
	if (*service) {
		full = !naked && omemo_quantum(peer) ? (long long)xmpp_blur(size + TAIL, STEP) :
		    size;
		if (limit && full + TAG > limit)
			full = limit - TAG;
		if (full < size + TAIL)
			full = size;
		state = ASKING;
		xmpp_stanza("<iq type='get' id='slot' to='%s'><request xmlns='" UPLOAD
		    "' filename='%s' size='%lld' "
		    "content-type='application/octet-stream'/></iq>", service, remote,
		    full + (naked ? 0 : TAG));
		return;
	}
	state = LOOKING;
	looking = 2;
	xmpp_stanza("<iq type='get' id='items' to='%s'><query xmlns='" DISCO
	    "items'/></iq>", store_text("domain"));
	xmpp_stanza("<iq type='get' id='%s' to='%s'><query xmlns='" DISCO
	    "info'/></iq>", remote, store_text("domain"));
}

static void
release(void)
{
	char *s = held;

	held = NULL;
	if (!s || !(s = realloc(s, strlen(s) + strlen(extra) + 2)))
		return;
	if (*extra)
		strcat(strcat(s, "\n"), extra);
	if (!omemo_send(peer, s))
		ui_note("", "not sent, that is no address");
	OPENSSL_cleanse(s, strlen(s));
	free(s);
	*extra = 0;
}

static void
late(void)
{
	if (state && !worker && time(NULL) - asked > PATIENCE) {
		ui_note(shown, "not sent, the server did not answer");
		finish();
	}
}

static void
hurry(void)
{
	late();
	if (!held)
		return;
	kill(worker, SIGKILL);
	waitpid(worker, NULL, 0);
	close(news);
	news = -1;
	worker = 0;
	pending = *extra = 0;
	release();
}

int
file_preview(const char *to, const char *text)
{
	const char *how = store_text("previews"), *s = text;
	char link[URL];
	struct url u;
	size_t n;
	int out, ok;

	hurry();
	if ((strcmp(how, "on") && strcmp(how, "i2p")) || worker || state ||
	    strlen(to) >= sizeof peer)
		return 0;
	while ((s = strstr(s, "http")) && strncmp(s, "http://", 7) && strncmp(s, "https://", 8))
		s += 4;
	if (!s || (n = strcspn(s, " \t\r\n<>\"")) >= sizeof link)
		return 0;
	while (n && strchr(".,;:!?'*~`", s[n - 1]))
		n--;
	snprintf(link, sizeof link, "%.*s", (int)n, s);
	if (n && link[n - 1] == ')' && !strchr(link, '('))
		link[n - 1] = 0;
	outside = 1;
	ok = web(&u, link);
	outside = 0;
	if (!ok || !(held = strdup(text)))
		return 0;
	strcpy(peer, to);
	if ((out = start()) > 0)
		fetch(link, out);
	if (worker)
		puts("getting the title of that link");
	else
		release();
	return 1;
}

int
file_busy(void)
{
	late();
	return (worker && !held) || state;
}

int
file_done(void)
{
	return arrived;
}

static void
offer(const char *to, const char *base)
{
	const char *dot;
	unsigned char r[8];
	struct stat st;
	size_t i;

	arrived = 0;
	naked = omemo_clear(to);
	if (source < 0 || fstat(source, &st) || !S_ISREG(st.st_mode) || !st.st_size) {
		ui_note("", "can't read that file, or it is empty");
		finish();
		return;
	}
	if (strlen(to) >= sizeof peer || RAND_bytes(r, sizeof r) != 1) {
		finish();
		return;
	}
	strcpy(peer, to);
	size = st.st_size;
	snprintf(shown, sizeof shown, "%.255s", base);
	for (i = 0; i < sizeof r; i++)
		sprintf(remote + 2 * i, "%02x", r[i]);
	dot = strrchr(base, '.');
	if ((naked || !omemo_quantum(to)) && dot && dot[1] && strlen(dot) < 9 && !dot[1 + strspn(dot + 1,
	    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")])
		strcat(remote, dot);
	if (undress()) {
		if (naked)
			ui_note(shown, "this file goes out without encryption, your server and "
			    "theirs can open it");
		ask();
	} else {
		finish();
	}
}

int
file_voice(const char *to, int fd, const char *name)
{
	hurry();
	finish();
	if (lseek(fd, 0, SEEK_SET) < 0)
		return 0;
	source = fcntl(fd, F_DUPFD_CLOEXEC, 3);
	offer(to, name);
	return state != NONE;
}

void
file_send(const char *to, const char *path)
{
	const char *home = getenv("HOME");
	char full[4096];

	hurry();
	if (worker || state) {
		ui_note("", "another file is still on its way");
		return;
	}
	finish();
	if (!strncmp(path, "~/", 2) && home)
		snprintf(full, sizeof full, "%s%s", home, path + 1);
	else
		snprintf(full, sizeof full, "%s", path);
	source = open(full, O_RDONLY | O_NONBLOCK);
	offer(to, strrchr(full, '/') ? strrchr(full, '/') + 1 : full);
}

int
file_get(const char *link)
{
	int out;

	hurry();
	if (worker || state) {
		ui_note("", "another file is still on its way");
		return 0;
	}
	file_name(shown, sizeof shown, link);
	*peer = 0;
	getting = 1;
	if ((out = start()) > 0)
		download(link, out);
	ui_note(shown, worker ? "getting it" : "could not start");
	return worker != 0;
}

static void
slot(struct node *n)
{
	struct node *s = node_get(n, UPLOAD " slot"), *put = node_get(s, UPLOAD " put"),
	    *get = node_get(s, UPLOAD " get"), *h, *e;
	char extra[6000] = "", line[4200];
	const char *name, *p;
	struct url u;
	int out;

	if (!s) {
		e = node_get(n, "jabber:client error");
		p = e && e->child ? strchr(e->child->name, ' ') : NULL;
		snprintf(line, sizeof line, "the server takes no file: %s",
		    p ? p + 1 : "no reason given");
		ui_note(shown, line);
		finish();
		return;
	}
	if (!split(&u, node_attr(get, "url"), "https://") ||
	    !split(&u, node_attr(put, "url"), "https://")) {
		ui_note(shown, "not sent, the server's file address is not safe to use");
		finish();
		return;
	}
	for (h = put->child; h; h = h->next) {
		name = node_attr(h, "name");
		if (strcmp(h->name, UPLOAD " header") || (strcasecmp(name, "authorization") &&
		    strcasecmp(name, "cookie") && strcasecmp(name, "expires")))
			continue;
		for (p = h->text; *p >= ' ' && *p <= '~'; p++)
			;
		if (*p || snprintf(line, sizeof line, "%s: %s\r\n", name, h->text) >=
		    (int)sizeof line || strlen(extra) + strlen(line) >= sizeof extra) {
			ui_note(shown, "not sent, the server gave broken instructions");
			finish();
			return;
		}
		strcat(extra, line);
	}
	getting = 0;
	if ((out = start()) > 0)
		upload(node_attr(put, "url"), node_attr(get, "url"), extra, source, out);
	ui_note(shown, worker ? "sending it" : "could not start");
	finish();
}

void
file_handle(struct node *n)
{
	const char *id = node_attr(n, "id"), *who = node_attr(n, "from"), *type;
	struct node *q, *i, *f;
	int found = 0;

	type = node_attr(n, "type");
	if (!state || strcmp(n->name, "jabber:client iq") ||
	    (strcmp(type, "result") && strcmp(type, "error")))
		return;
	if (state == ASKING && !strcmp(id, "slot") && !strcmp(who, service)) {
		slot(n);
		return;
	}
	if (state != LOOKING)
		return;
	if (!strcmp(id, "items") && !strcmp(who, store_text("domain"))) {
		q = node_get(n, DISCO "items query");
		for (i = q ? q->child : NULL; i && found < ITEMS; i = i->next)
			if (net_valid(node_attr(i, "jid"))) {
				found++;
				looking++;
				xmpp_stanza("<iq type='get' id='%s' to='%s'><query xmlns='"
				    DISCO "info'/></iq>", remote, node_attr(i, "jid"));
			}
		found = 0;
	} else if (strcmp(id, remote) || !net_valid(who)) {
		return;
	}
	q = node_get(n, DISCO "info query");
	limit = 0;
	for (i = q ? q->child : NULL; i; i = i->next) {
		found |= !strcmp(node_attr(i, "var"), UPLOAD);
		for (f = !strcmp(i->name, "jabber:x:data x") ? i->child : NULL; f;
		    f = f->next)
			if (!strcmp(node_attr(f, "var"), "max-file-size") && f->child)
				limit = strtoll(f->child->text, NULL, 10);
	}
	looking--;
	if (found) {
		snprintf(service, sizeof service, "%s", who);
		ask();
	} else if (!looking) {
		ui_note(shown, "not sent, your server has no file storage");
		finish();
	}
}

void
file_again(void)
{
	if (state)
		ask();
}

int
file_fd(void)
{
	return news;
}

void
file_tick(void)
{
	static char s[URL + 256];
	char line[URL + 512], name[128], *end;
	size_t n = pending;
	ssize_t got = read(news, s + n, sizeof s - 1 - n);

	if (got > 0) {
		s[n += got] = 0;
		if (n == sizeof s - 1 && !strchr(s, '\n'))
			n = 0;
	}
	while (n && (end = strchr(s, '\n'))) {
		*end++ = 0;
		if (*s == '~') {
			ui_note(held ? "" : shown, s + 1);
		} else if (held) {
			if (*s == '>' && (size_t)(end - s) < sizeof extra) {
				strcpy(extra, s);
				if (strchr(extra, '\v'))
					*strchr(extra, '\v') = '\n';
			}
		} else if (*s == '%') {
			snprintf(line, sizeof line, "%s%% %s", s + 1,
			    getting ? "here" : "sent");
			ui_note(shown, line);
		} else if (*s == '=' && !getting) {
			tidy(name, sizeof name, shown, strlen(shown));
			if (naked)
				snprintf(line, sizeof line, "\6%s", s + 1);
			else
				snprintf(line, sizeof line, "%s\n%s", s + 1, name);
			if (!omemo_send(peer, line))
				ui_note(shown, "sent to the server, but that is no address");
			else {
				arrived = 1;
				ui_note(shown, "sent");
			}
		} else if (*s == '=') {
			snprintf(line, sizeof line, "saved as %s", s + 1);
			ui_note(shown, line);
			ui_file(s + 1);
		} else {
			ui_note(shown, *s == '!' ? s + 1 : s);
		}
		n -= end - s;
		memmove(s, end, n + 1);
	}
	pending = n;
	if (got > 0)
		return;
	OPENSSL_cleanse(s, sizeof s);
	pending = 0;
	close(news);
	news = -1;
	waitpid(worker, NULL, 0);
	worker = 0;
	release();
}

void
file_stop(void)
{
	char dir[2048], tmp[2100];

	hurry();
	if (!worker)
		return;
	kill(worker, SIGTERM);
	waitpid(worker, NULL, 0);
	close(news);
	news = -1;
	pending = 0;
	if (getting && place(dir, sizeof dir)) {
		snprintf(tmp, sizeof tmp, "%s/.clove-%ld.part", dir, (long)worker);
		unlink(tmp);
	}
	worker = 0;
	ui_note(shown, "stopped, not finished");
}
