#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "call.h"
#include "classic.h"
#include "net.h"
#include "omemo.h"
#include "store.h"

#define PQ "urn:monocles:omemo-pq:1"
#define TWOS "urn:xmpp:omemo:2"
#define AXOLOTL "eu.siacs.conversations.axolotl"
#define CORRECT "urn:xmpp:message-correct:0"
#define ORIGIN "urn:xmpp:sid:0 origin-id"
#define TIMER "urn:xmpp:ephemeral:0"
#define RETRACT "urn:xmpp:message-retract:1"
#define REPLY "urn:xmpp:reply:0"
#define REACT "urn:xmpp:reactions:0"
#define META "urn:xmpp:file:metadata:0"
#define RETRACTED "/me retracted a previous message"
#define RECEIPTS "urn:xmpp:receipts"
#define MARKERS "urn:xmpp:chat-markers:0"
#define PUBSUB "http://jabber.org/protocol/pubsub"
#define SCE "urn:xmpp:sce:1"
#define ERRORS "urn:ietf:params:xml:ns:xmpp-stanzas"
#define CARBONS "urn:xmpp:carbons:2"
#define FORWARD "urn:xmpp:forward:0"
#define CAPS "http://jabber.org/protocol/caps"
#define DISCO "http://jabber.org/protocol/disco#info"
#define ITEMS "http://jabber.org/protocol/disco#items"
#define MAM "urn:xmpp:mam:2"
#define RSM "http://jabber.org/protocol/rsm"
#define DELAY "urn:xmpp:delay delay"
#define MUC "http://jabber.org/protocol/muc"
#define CALL "urn:clove:call:0 call"
#define JMI "urn:xmpp:jingle-message:0 "
#define INVITE "jabber:x:conference"
#define FORM(type, more) "<x xmlns='jabber:x:data' type='submit'><field " \
	"var='FORM_TYPE' type='hidden'><value>" PUBSUB type "</value></field>" \
	"<field var='pubsub#access_model'><value>open</value></field>" more "</x>"
#define MANY "<field var='pubsub#max_items'><value>max</value></field>"

enum { HALLS = 32, EC = 100, KEM = 32, DEVICES = 128, TRIES = 8, FRESH = 600, ASKS = 4096,
	DAY = 86400, ROTATE = 30 * DAY, KEEP = 90 * DAY, STALE = 90, SKEW = 7 * DAY,
	JID = 180, NAME = 256, PIN = 2592, HEARTBEAT = 53,
	RECENT = 256, REPEATS = 64, RETRY = 30, PATIENCE = 150,
	CROWD = 256, LATE = 256, TARGETS = 1024, QUIET = 900, STRANGERS = 64, MOST = 1024 };
enum { WAIT = -1, QUANTUM, TWO, OLD, KINDS, INFO = KINDS, OWNERS, ADMINS, MEMBERS, LOST };
enum { OUT, JOINING, CREATING, IN, SHUT };
enum { SENT, DELIVERED, SEEN };

typedef unsigned char uchar;

struct buf {
	uchar *p;
	size_t len, cap;
};

struct reply {
	uchar *raw;
	size_t len;
	const uchar *value;
};

struct ask {
	struct ask *next;
	char jid[JID + 1];
	uint32_t id;
	unsigned long number, turn;
	int kind, pending, heal, healed, bad, early, failed;
	time_t at;
};

struct sent {
	char id[40], to[JID + 1];
	unsigned long number, box, letter;
	int kind, state;
	char *text;
};

struct chat {
	struct chat *next;
	char jid[JID + 1], *id;
	int kind;
	uint32_t sid;
};

struct target {
	const char *jid;
	uint32_t id;
};

struct letter {
	struct letter *next;
	unsigned long box, turn;
	int told, late, shut;
	char to[JID + 1], *text;
};

struct occupant {
	struct occupant *next;
	char jid[JID + 1], *nick;
};

struct chore {
	struct chore *next;
	char id[JID + 5];
};

struct room {
	struct room *next;
	struct occupant *here;
	struct chore *chores;
	char jid[JID + 1];
	int state, caught, archive, warned, put, offered;
	time_t at;
};

size_t pq_go_call_v1(const uchar *data, size_t len, uchar **out);
void pq_go_free(uchar *data, size_t len);

static const char *const space[] = { "pq", "o2", "o0" };
static const char *const ns[] = { PQ, TWOS, AXOLOTL };
static const char *const lists[] = { PQ ":devices", TWOS ":devices",
	AXOLOTL ".devicelist" };
static const char *const listtag[] = { "devices", "devices", "list" };
static const char *const title[] = { "PQ-OMEMO2", "OMEMO2", "OMEMO" };
static const char *const level[] = { "owner", "admin", "member" };
static const struct classic *const lib[] = { NULL, &classic2, &classic0 };
static const char *const features[] = { AXOLOTL ".devicelist+notify", CAPS, DISCO,
	PQ ":devices+notify", TIMER, "urn:xmpp:jingle-message:0", "urn:xmpp:jingle:1",
	"urn:xmpp:jingle:apps:dtls:0", "urn:xmpp:jingle:apps:rtp:1",
	"urn:xmpp:jingle:apps:rtp:audio", "urn:xmpp:jingle:transports:ice-udp:1", RETRACT, TWOS ":devices+notify", REACT,
	RECEIPTS };

time_t omemo_when;
unsigned long omemo_box;
const char *omemo_id = "", *omemo_fix = "";
unsigned long omemo_timer;
static char me[JID + 1], wanted[JID + 1], kind[64];
static uint32_t self;
static struct ask *asks;
static char wish[JID + 2], hallid[32];
static int halls;
static time_t tried;
static struct letter *letters;
static int eager;
static struct sent sent[RECENT];
static struct chat *chats;
static struct room *rooms;
static char people[CROWD][JID + 1];
static unsigned long asked, numbered, boxed, turns, since;
static size_t open_asks;
static int publishing[KINDS], checked[KINDS], configured[KINDS], caught, leaving;
static time_t started, wiped;

static int twice(const char *from, const char *id, const char *body);
static void kick(const char *jid);
static void expire(void);
static int newest(const char *jid);
static const char *reason(struct node *n);
static void unpack(void);
static void catchup(struct room *r);

static void
add(struct buf *b, const void *data, size_t n)
{
	uchar *p;

	if (b->len + n + 1 > b->cap) {
		b->cap = (b->len + n + 1) * 2;
		if (!(p = malloc(b->cap))) {
			fputs("out of memory\n", stderr);
			exit(1);
		}
		if (b->len) {
			memcpy(p, b->p, b->len);
			OPENSSL_cleanse(b->p, b->len);
		}
		free(b->p);
		b->p = p;
	}
	if (n)
		memcpy(b->p + b->len, data, n);
	b->len += n;
	b->p[b->len] = 0;
}

static void
wipe(struct buf *b)
{
	if (b->p)
		OPENSSL_cleanse(b->p, b->cap);
	free(b->p);
	memset(b, 0, sizeof *b);
}

static void
str(struct buf *b, const char *s)
{
	add(b, s, strlen(s));
}

static void
num(struct buf *b, uint32_t n)
{
	char s[16];

	sprintf(s, "%lu", (unsigned long)n);
	str(b, s);
}

static void
b64(struct buf *b, const uchar *p, size_t n)
{
	uchar out[65];
	size_t part;

	for (; n; p += part, n -= part) {
		part = n < 48 ? n : 48;
		add(b, out, EVP_EncodeBlock(out, p, part));
	}
}

static int
unb64(struct buf *b, const char *s)
{
	char in[4];
	uchar out[3];
	int n = 0, pad = 0;

	for (; *s; s++) {
		if (strchr(" \t\r\n", *s))
			continue;
		if (pad && *s != '=')
			return 0;
		pad += *s == '=';
		in[n++] = *s;
		if (n == 4) {
			if (pad > 2 || EVP_DecodeBlock(out, (uchar *)in, 4) != 3)
				return 0;
			add(b, out, 3 - pad);
			n = 0;
		}
	}
	if (n == 1 || (n && pad))
		return 0;
	if (n) {
		memset(in + n, '=', 4 - n);
		if (EVP_DecodeBlock(out, (uchar *)in, 4) != 3)
			return 0;
		add(b, out, n - 1);
	}
	return 1;
}

static void
head(struct buf *b, int major, uint64_t n)
{
	uchar h[9];
	int size = n < 24 ? 0 : n < 256 ? 1 : n < 65536 ? 2 : n >> 32 ? 8 : 4, i;

	h[0] = major << 5 | (size == 0 ? n : size == 1 ? 24 : size == 2 ? 25 :
	    size == 4 ? 26 : 27);
	for (i = 0; i < size; i++)
		h[1 + i] = n >> 8 * (size - 1 - i);
	add(b, h, 1 + size);
}

static void
bin(struct buf *b, const void *p, size_t n)
{
	head(b, 2, n);
	add(b, p, n);
}

static void
text(struct buf *b, const char *s)
{
	head(b, 3, strlen(s));
	str(b, s);
}

static void
null(struct buf *b)
{
	add(b, "\xf6", 1);
}

static void
list(struct buf *b, size_t n)
{
	head(b, 4, n);
}

static void
map(struct buf *b, size_t n)
{
	head(b, 5, n);
}

static void
begin(struct buf *b, const char *op, size_t args)
{
	map(b, 1);
	text(b, op);
	list(b, args);
}

static void
address(struct buf *b, const char *jid, uint32_t id)
{
	map(b, 2);
	text(b, "JID");
	text(b, jid);
	text(b, "ID");
	head(b, 0, id);
}

static const uchar *
item(const uchar *p, uint64_t *n)
{
	int size = *p & 31;

	*n = size;
	p++;
	if (size < 24)
		return p;
	for (*n = 0, size = 1 << (size - 24); size--; p++)
		*n = *n << 8 | *p;
	return p;
}

static const uchar *
skip(const uchar *p)
{
	int major = *p >> 5;
	uint64_t n;

	p = item(p, &n);
	if (major == 2 || major == 3)
		return p + n;
	if (major == 5)
		n *= 2;
	if (major == 4 || major == 5)
		while (n--)
			p = skip(p);
	return p;
}

static const uchar *
field(const uchar *p, const char *key)
{
	uint64_t n, len;

	if (!p || *p >> 5 != 5)
		return NULL;
	for (p = item(p, &n); n--; p = skip(p)) {
		p = item(p, &len);
		if (len == strlen(key) && !memcmp(p, key, len))
			return p[len] == 0xf6 ? NULL : p + len;
		p += len;
	}
	return NULL;
}

static const uchar *
bytes(const uchar *p, size_t *len)
{
	uint64_t n = 0;

	if (p && (*p >> 5 == 2 || *p >> 5 == 3))
		p = item(p, &n);
	*len = n;
	return p;
}

static uint32_t
value(const uchar *p)
{
	uint64_t n = 0;

	if (p)
		item(p, &n);
	return n;
}

static void
done(struct reply *r)
{
	if (r->raw)
		pq_go_free(r->raw, r->len);
	memset(r, 0, sizeof *r);
}

static int
call(struct buf *b, struct reply *r)
{
	const uchar *p;
	size_t n;

	memset(r, 0, sizeof *r);
	*kind = 0;
	r->len = pq_go_call_v1(b->p, b->len, &r->raw);
	wipe(b);
	if ((r->value = field(r->raw, "Value")))
		return 1;
	p = bytes(field(r->raw, "Kind"), &n);
	snprintf(kind, sizeof kind, "%.*s", (int)n, p ? (const char *)p : "");
	done(r);
	return 0;
}

static int
bare(char *out, const char *jid)
{
	size_t i;

	for (i = 0; jid[i] && jid[i] != '/'; i++) {
		if (i == JID || jid[i] <= ' ' || jid[i] > '~' || strchr("<>&'\"", jid[i]))
			return 0;
		out[i] = jid[i] >= 'A' && jid[i] <= 'Z' ? jid[i] + 32 : jid[i];
	}
	out[i] = 0;
	return i > 0;
}

static int
number(const char *s, uint32_t *n)
{
	unsigned long long v;
	char *end;

	if (*s < '0' || *s > '9' || strlen(s) > 10)
		return 0;
	v = strtoull(s, &end, 10);
	*n = v;
	return !*end && v && v <= UINT32_MAX;
}

static const char *
path(int k, const char *what, const char *jid, uint32_t id)
{
	static char s[NAME];

	if (jid)
		snprintf(s, sizeof s, "%s/%s/%s/%lu", space[k], what, jid,
		    (unsigned long)id);
	else
		snprintf(s, sizeof s, "%s/%s/%lu", space[k], what, (unsigned long)id);
	return s;
}

static const char *
name(const char *what, const char *jid, uint32_t id)
{
	return path(QUANTUM, what, jid, id);
}

static const char *
own(int k, const char *what)
{
	static char s[NAME];

	snprintf(s, sizeof s, "%s/%s", space[k], what);
	return s;
}

static struct node *
kid(struct node *n, int k, const char *tag)
{
	char s[NAME];

	snprintf(s, sizeof s, "%s %s", ns[k], tag);
	return node_get(n, s);
}

static const char *
keyname(int k, const char *jid, const char *print)
{
	static char s[NAME];

	snprintf(s, sizeof s, "%s/key/%s/%s", space[k], jid, print);
	return s;
}

static void
put(const char *key, const char *s)
{
	store_put(key, s, strlen(s));
}

static void
stored(struct buf *b, const char *key)
{
	size_t n;
	const void *p = store_get(key, &n);

	if (p)
		bin(b, p, n);
	else
		null(b);
}

static void
raw(struct buf *b, const char *key)
{
	size_t n;
	const void *p = store_get(key, &n);

	if (p)
		add(b, p, n);
	else
		null(b);
}

static int
save(void)
{
	if (store_save())
		return 1;
	ui_note("", store_error);
	return 0;
}

static int
generate(const char *what, const char *where, int count)
{
	uint32_t next = strtoul(store_text("pq/next"), NULL, 10), id;
	struct buf b = { 0 };
	struct reply r;
	const uchar *p, *end;
	uint64_t n;
	char s[16];

	if (count <= 0)
		return 1;
	begin(&b, "Generate", 5);
	text(&b, what);
	head(&b, 0, next + 1);
	head(&b, 0, count);
	head(&b, 0, (uint64_t)time(NULL) * 1000);
	stored(&b, "pq/ik");
	if (!call(&b, &r))
		return 0;
	for (p = item(r.value, &n); n--; p = end) {
		end = skip(p);
		id = value(field(p, "id"));
		store_put(name(where, NULL, id), p, end - p);
	}
	done(&r);
	sprintf(s, "%lu", (unsigned long)next + count);
	put("pq/next", s);
	return 1;
}

static int
count(const char *prefix)
{
	const char *k = NULL;
	int n = 0;

	while ((k = store_next(prefix, k)))
		n++;
	return n;
}

static int
refill(void)
{
	unsigned long sid, kid, at, now = time(NULL);
	const char *k, *next;
	char s[64], old[NAME];
	uint32_t id;

	if (sscanf(store_text("pq/now"), "%lu %lu %lu", &sid, &kid, &at) != 3 ||
	    now < at || now - at > ROTATE) {
		if (*store_text("pq/now")) {
			sprintf(s, "%lu %lu", kid, now);
			put(name("old", NULL, sid), s);
		}
		if (!generate("signed", "signed", 1) || !generate("kem", "last", 1))
			return 0;
		id = strtoul(store_text("pq/next"), NULL, 10);
		sprintf(s, "%lu %lu %lu", (unsigned long)id - 1, (unsigned long)id, now);
		put("pq/now", s);
		put("pq/dirty", "1");
	}
	for (k = store_next("pq/old/", NULL); k; k = next) {
		next = store_next("pq/old/", k);
		if (sscanf(store_text(k), "%lu %lu", &kid, &at) == 2 &&
		    now > at && now - at > KEEP) {
			snprintf(old, sizeof old, "%s", k);
			sid = strtoul(k + 7, NULL, 10);
			store_put(name("signed", NULL, sid), "", 0);
			store_put(name("last", NULL, kid), "", 0);
			store_put(name("used", NULL, kid), "", 0);
			store_put(old, "", 0);
		}
	}
	return generate("ec", "ec", EC - count("pq/ec/")) &&
	    generate("kem", "kem", KEM - count("pq/kem/"));
}

static void
moment(char *out, size_t size, time_t at)
{
	if (!at)
		at = time(NULL);
	strftime(out, size, "%Y-%m-%dT%H:%M:%SZ", gmtime(&at));
}

static struct room *
room(const char *jid)
{
	struct room *r;

	for (r = rooms; r && strcmp(r->jid, jid); r = r->next)
		;
	return r;
}

static struct room *
addroom(const char *jid)
{
	struct room *r = room(jid);

	if (!r && (r = calloc(1, sizeof *r))) {
		snprintf(r->jid, sizeof r->jid, "%s", jid);
		r->next = rooms;
		rooms = r;
	}
	return r;
}

static const char *
about(const char *what, const char *jid)
{
	static char s[NAME];

	snprintf(s, sizeof s, "%s/%s", what, jid);
	return s;
}

static int
private(const char *jid)
{
	return *store_text(about("private", jid));
}

static int
public(const char *jid)
{
	return *store_text(about("open", jid));
}

static const char *
alias(const char *jid)
{
	return public(jid) ? store_text(about("open", jid)) + 1 : me;
}

int
omemo_room(const char *who)
{
	struct room *r = room(who);

	return public(who) || (r && r->offered) ? 2 : r || *store_text(about("room", who));
}

static size_t
crowd(const char *to)
{
	const char *s;
	size_t n = 0, i, len;
	int k;

	if (!room(to)) {
		snprintf(people[0], sizeof *people, "%s", to);
		return 1;
	}
	for (k = 0; k < 3; k++)
		for (s = store_text(about(level[k], to)); *s && n < CROWD;
		    s += len + (s[len] == ' ')) {
			len = strcspn(s, " ");
			snprintf(people[n], sizeof *people, "%.*s", (int)len, s);
			for (i = 0; i < n && strcmp(people[i], people[n]); i++)
				;
			n += i == n && strcmp(people[n], me);
		}
	return n;
}

static int
inlist(const char *s, const char *jid)
{
	size_t n = strlen(jid);

	for (; *s; s += strcspn(s, " "), s += *s == ' ')
		if (!strncmp(s, jid, n) && (!s[n] || s[n] == ' '))
			return 1;
	return 0;
}

static int
enlist(const char *to, const char *jid, const char *as)
{
	struct buf b = { 0 };
	const char *s;
	size_t len;
	int k, was = 0, is = 0;

	for (k = 0; k < 3; k++) {
		for (s = store_text(about(level[k], to)); *s; s += len + (s[len] == ' ')) {
			len = strcspn(s, " ");
			if (len == strlen(jid) && !strncmp(s, jid, len)) {
				was = 1;
				continue;
			}
			str(&b, b.len ? " " : "");
			add(&b, s, len);
		}
		if (!strcmp(as, level[k])) {
			is = 1;
			str(&b, b.len ? " " : "");
			str(&b, jid);
		}
		if (strcmp(store_text(about(level[k], to)), b.len ? (char *)b.p : ""))
			store_put(about(level[k], to), b.p, b.len);
		wipe(&b);
	}
	return is - was;
}

static void
change(struct room *r, const char *jid, const char *as)
{
	char line[NAME];
	int n = enlist(r->jid, jid, as);

	save();
	if (!n || !strcmp(jid, me))
		return;
	snprintf(line, sizeof line, "%s is %s a member", jid, n > 0 ? "now" : "no longer");
	ui_note(r->jid, line);
}

int
omemo_open(const char *jid)
{
	struct buf b = { 0 };
	struct reply r;
	const uchar *p;
	const char *where = NULL;
	char s[16], since[32];
	size_t n;

	if (!bare(me, jid))
		return 0;
	if (!*store_text("pq/id")) {
		begin(&b, "Identity", 0);
		if (!call(&b, &r) || RAND_bytes((uchar *)&self, sizeof self) != 1)
			return 0;
		self = self % 0x7fffffff + 1;
		p = bytes(field(field(r.value, "Secret"), "Classical"), &n);
		store_put("pq/ik", p, n);
		p = bytes(field(field(r.value, "Secret"), "PQ"), &n);
		store_put("pq/pq", p, n);
		p = bytes(field(field(r.value, "Public"), "Classical"), &n);
		store_put("pq/ikpub", p, n);
		p = bytes(field(field(r.value, "Public"), "PQ"), &n);
		store_put("pq/pqpub", p, n);
		done(&r);
		sprintf(s, "%lu", (unsigned long)self);
		put("pq/id", s);
		moment(since, sizeof since, 0);
		put("pq/since", since);
	}
	self = strtoul(store_text("pq/id"), NULL, 10);
	while ((where = store_next("room/", where)))
		addroom(where + 5);
	unpack();
	return refill() && classic2.open() && classic0.open() && store_save();
}

static void
transcript(struct buf *b)
{
	unsigned long sid = 0, kid = 0;
	const char *k = NULL;

	sscanf(store_text("pq/now"), "%lu %lu", &sid, &kid);
	map(b, 3);
	text(b, "signed");
	raw(b, name("signed", NULL, sid));
	text(b, "kem");
	raw(b, name("last", NULL, kid));
	text(b, "one_time");
	list(b, count("pq/kem/"));
	while ((k = store_next("pq/kem/", k)))
		raw(b, k);
}

static void
element(struct buf *b, const char *tag, const uchar *key, const char *part, int from)
{
	const uchar *p;
	size_t n;

	str(b, "<");
	str(b, tag);
	if (key && !strcmp(part, "public")) {
		str(b, " id='");
		num(b, value(field(key, "id")));
		str(b, "'");
		if (!strcmp(tag, "kem-pk")) {
			str(b, " sig='");
			p = bytes(field(key, "signature"), &n);
			b64(b, p, n);
			str(b, "'");
		}
	}
	str(b, ">");
	p = bytes(field(key, part), &n);
	if (n > (size_t)from)
		b64(b, p + from, n - from);
	str(b, "</");
	str(b, tag);
	str(b, ">");
}

static void
auth(struct buf *b, const uchar *signature)
{
	size_t n;
	const void *p = store_get("pq/pqpub", &n);

	str(b, "<pq-ik type='ML-DSA-87'>");
	b64(b, p, n);
	str(b, "</pq-ik>");
	element(b, "pq-sig", signature, "pq", 0);
	element(b, "ik-sig", signature, "ik", 0);
}

static int
quantumkeys(struct buf *b)
{
	unsigned long sid = 0, kid = 0;
	struct reply r;
	const char *k = NULL;
	const uchar *p;
	size_t n;

	sscanf(store_text("pq/now"), "%lu %lu", &sid, &kid);
	begin(b, "SignBundle", 3);
	stored(b, "pq/ik");
	stored(b, "pq/pq");
	transcript(b);
	if (!call(b, &r))
		return 0;
	str(b, "<bundle xmlns='" PQ "' rev='4'>");
	p = store_get(name("signed", NULL, sid), NULL);
	element(b, "spk", p, "public", 1);
	element(b, "spks", p, "signature", 0);
	str(b, "<ik>");
	p = store_get("pq/ikpub", &n);
	b64(b, p + 1, n - 1);
	str(b, "</ik><prekeys>");
	while ((k = store_next("pq/ec/", k)))
		element(b, "pk", store_get(k, NULL), "public", 1);
	str(b, "</prekeys>");
	p = store_get(name("last", NULL, kid), NULL);
	element(b, "kem-spk", p, "public", 0);
	element(b, "kem-spks", p, "signature", 0);
	str(b, "<kem-prekeys>");
	while ((k = store_next("pq/kem/", k)))
		element(b, "kem-pk", store_get(k, NULL), "public", 0);
	str(b, "</kem-prekeys>");
	auth(b, r.value);
	str(b, "</bundle>");
	done(&r);
	return 1;
}

static void
part(struct buf *b, int k, const char *tag, const char *attr, uint32_t id,
    const uchar *key, size_t n)
{
	uchar full[65] = { 5 };
	int more = k == OLD && n == 32;

	str(b, "<");
	str(b, tag);
	if (attr) {
		str(b, " ");
		str(b, attr);
		str(b, "='");
		num(b, id);
		str(b, "'");
	}
	str(b, ">");
	memcpy(full + more, key, n);
	b64(b, full, n + more);
	str(b, "</");
	str(b, tag);
	str(b, ">");
}

static int
classickeys(int k, struct buf *b)
{
	struct classic_bundle o;
	int old = k == OLD, i;

	lib[k]->bundle(&o);
	str(b, "<bundle xmlns='");
	str(b, ns[k]);
	str(b, "'>");
	part(b, k, old ? "signedPreKeyPublic" : "spk", old ? "signedPreKeyId" : "id",
	    o.spkid, o.spk, 32);
	part(b, k, old ? "signedPreKeySignature" : "spks", NULL, 0, o.sig, 64);
	part(b, k, old ? "identityKey" : "ik", NULL, 0, o.ik, 32);
	str(b, "<prekeys>");
	for (i = 0; i < CLASSIC_KEYS; i++)
		part(b, k, old ? "preKeyPublic" : "pk", old ? "preKeyId" : "id",
		    o.pkid[i], o.pk[i], 32);
	str(b, "</prekeys></bundle>");
	return 1;
}

static void
publish(int k)
{
	static const char many[] = "<publish-options>"
	    FORM("#publish-options", MANY) "</publish-options>",
	    one[] = "<publish-options>" FORM("#publish-options", "")
	    "</publish-options>";
	struct buf b = { 0 };
	char node[96];

	if (publishing[k] || !*store_text(own(k, "dirty")))
		return;
	if (!(k == QUANTUM ? quantumkeys(&b) : classickeys(k, &b))) {
		ui_note("", "could not sign your keys");
		return;
	}
	store_put(own(k, "dirty"), "", 0);
	publishing[k] = 1;
	if (k == OLD)
		snprintf(node, sizeof node, "%s.bundles:%lu", ns[k],
		    (unsigned long)self);
	else
		snprintf(node, sizeof node, "%s:bundles", ns[k]);
	xmpp_stanza("<iq type='set' id='%sbundle'><pubsub xmlns='" PUBSUB "'>"
	    "<publish node='%s'><item id='%s'>%s</item></publish>%s"
	    "</pubsub></iq>", space[k], node, k == OLD ? "current" : store_text("pq/id"), (char *)b.p,
	    configured[k] ? "" : k == OLD ? one : many);
	wipe(&b);
}

static struct ask *
find(int k, const char *jid, uint32_t id)
{
	struct ask *a;

	for (a = asks; a && (a->kind != k || a->id != id || strcmp(a->jid, jid));
	    a = a->next)
		;
	return a;
}

static void
prune(void)
{
	struct ask **p = &asks, *a;
	time_t now = time(NULL);

	while ((a = *p))
		if (!a->pending && now - a->at > FRESH) {
			*p = a->next;
			free(a);
			open_asks--;
		} else {
			p = &a->next;
		}
}

static int
failing(struct ask *a)
{
	struct ask *b;
	int k, before = a->failed++;

	for (k = 0; !a->id && a->kind < KINDS && k < KINDS; k++)
		if ((b = find(k, a->jid, 0)) && b != a)
			before |= b->failed;
	return !before;
}

static struct ask *
ask(int k, const char *jid, uint32_t id)
{
	struct ask *a = find(k, jid, id);
	char node[96];

	if (a && (a->pending || time(NULL) - a->at < (a->bad ? RETRY : FRESH)))
		return a;
	if (!a) {
		if (open_asks >= ASKS)
			prune();
		if (open_asks >= ASKS || !(a = calloc(1, sizeof *a)))
			return NULL;
		open_asks++;
		strcpy(a->jid, jid);
		a->id = id;
		a->kind = k;
		a->number = ++asked;
		a->next = asks;
		asks = a;
	}
	a->pending = 1;
	a->bad = 0;
	a->at = time(NULL);
	if (k >= KINDS) {
		snprintf(node, sizeof node, k == INFO ? "<query xmlns='" DISCO "'/>" :
		    "<query xmlns='" MUC "#admin'><item affiliation='%s'/></query>",
		    level[k == INFO ? 0 : k - OWNERS]);
		xmpp_stanza("<iq type='get' id='pq%lu' to='%s'>%s</iq>", a->number,
		    jid, node);
		return a;
	}
	if (!id)
		snprintf(node, sizeof node, "%s'/>", lists[k]);
	else if (k == OLD)
		snprintf(node, sizeof node, "%s.bundles:%lu'/>", ns[k],
		    (unsigned long)id);
	else
		snprintf(node, sizeof node, "%s:bundles'><item id='%lu'/></items>",
		    ns[k], (unsigned long)id);
	xmpp_stanza("<iq type='get' id='pq%lu' to='%s'><pubsub xmlns='" PUBSUB "'>"
	    "<items node='%s</pubsub></iq>", a->number, jid, node);
	return a;
}

static struct ask *
renew(int k, const char *jid, uint32_t id)
{
	struct ask *a = find(k, jid, id);

	if (a && !a->pending)
		a->at = a->failed = 0;
	return ask(k, jid, id);
}

static const char *
device(const char *s, uint32_t *id)
{
	char *end;

	*id = strtoul(s, &end, 10);
	return *end ? end + 1 : end;
}

static const char *
devices(int k, const char *jid)
{
	char s[NAME];

	snprintf(s, sizeof s, "%s/list/%s", space[k], jid);
	return store_text(s);
}

static int
verified(int k, const char *jid, uint32_t id)
{
	const char *print = store_text(path(k, "dev", jid, id));

	return *print && *store_text(keyname(k, jid, print)) == 'v';
}

static int
reaches(int k, const char *jid, uint32_t id)
{
	const char *print = store_text(path(k, "dev", jid, id));

	return verified(k, jid, id) || (*print && strcmp(jid, me) &&
	    *store_text(keyname(k, jid, print)) == 't' &&
	    strcmp(store_text("people"), "wait until verified"));
}

static int
friend(int k, const char *jid, uint32_t id)
{
	return verified(k, jid, id) || (reaches(k, jid, id) &&
	    *store_text(about("ok", jid)));
}

static int
judged(const char *jid)
{
	char prefix[NAME];
	const char *s = NULL;
	int k;

	if (*store_text(about("wait", jid)) || *store_text(about("pair", jid)))
		return 1;
	for (k = 0; k < KINDS && !s; k++) {
		snprintf(prefix, sizeof prefix, "%s", keyname(k, jid, ""));
		while ((s = store_next(prefix, s)) && *store_text(s) == 't')
			;
	}
	return s != NULL;
}

static void
harden(const char *jid)
{
	char prefix[NAME], found[NAME];
	uchar key[1 + PIN];
	const char *s = NULL;
	const void *p;
	size_t n;
	int k;

	for (k = 0; k < KINDS; k++) {
		snprintf(prefix, sizeof prefix, "%s", keyname(k, jid, ""));
		while ((s = store_next(prefix, s))) {
			if (*store_text(s) != 't')
				continue;
			p = store_get(s, &n);
			memcpy(key, p, n);
			*key = 'u';
			snprintf(found, sizeof found, "%s", s);
			store_put(found, key, n);
			s = found;
		}
	}
}

static int
readable(int k, char *out, const char *print, const uchar *pin)
{
	uchar ik[33];
	struct buf b = { 0 };
	struct reply r;
	const uchar *p;
	size_t n;

	EVP_DecodeBlock(ik, (const uchar *)print, 44);
	if (k != QUANTUM) {
		lib[k]->print(out, ik + 1);
		return 1;
	}
	begin(&b, "Hybrid", 2);
	bin(&b, ik, 33);
	bin(&b, pin, PIN);
	if (!call(&b, &r))
		return 0;
	p = bytes(r.value, &n);
	snprintf(out, 129, "%.*s", (int)n, (const char *)p);
	done(&r);
	return 1;
}

static void
once(const char *what, const char *jid, const char *value, const char *text)
{
	char key[NAME];

	snprintf(key, sizeof key, "once/%s/%s", what, jid);
	if (!strcmp(store_text(key), value))
		return;
	put(key, value);
	if (text)
		ui_note(jid, text);
}

static void
changed(const char *jid, uint32_t id, const char *print)
{
	char what[32];

	snprintf(what, sizeof what, "changed-%lu", (unsigned long)id);
	once(what, jid, print, "a device's keys changed, someone may be in the middle. "
	    "nothing goes to it, and what it sends is not shown");
}

static int
keyless(const char *jid)
{
	int k;

	for (k = 0; k < KINDS; k++)
		if (store_next(keyname(k, jid, ""), NULL))
			return 0;
	return !*store_text(about("pair", jid));
}

static int
paired(const char *jid, const char *hex)
{
	const char *s = store_text(about("pair", jid));
	size_t n = strlen(hex), len;

	for (; *s; s += len + (s[len] == ' ')) {
		len = strcspn(s, " ");
		if (len == n && !strncmp(s, hex, n))
			return 1;
	}
	return 0;
}

static int
crowded(int k, const char *jid)
{
	char prefix[NAME];

	snprintf(prefix, sizeof prefix, "%s/dev/%s/", space[k], jid);
	return count(prefix) >= STRANGERS;
}

static void
drop(int k, const char *jid, uint32_t id)
{
	char print[45];

	snprintf(print, sizeof print, "%s", store_text(path(k, "dev", jid, id)));
	if (*print)
		store_put(keyname(k, jid, print), NULL, 0);
	store_put(path(k, "session", jid, id), NULL, 0);
	store_put(path(k, "older", jid, id), NULL, 0);
	store_put(path(k, "beat", jid, id), NULL, 0);
	store_put(path(k, "new", jid, id), NULL, 0);
	store_put(path(k, "dev", jid, id), NULL, 0);
}

static void
trim(int k)
{
	char prefix[8], jid[NAME], first[NAME] = "";
	const char *l = NULL, *who, *end;
	uint32_t id, oldest = 0;
	int n = 0;

	snprintf(prefix, sizeof prefix, "%s/dev/", space[k]);
	while ((l = store_next(prefix, l))) {
		who = l + strlen(prefix);
		end = strrchr(who, '/');
		id = strtoul(end + 1, NULL, 10);
		snprintf(jid, sizeof jid, "%.*s", (int)(end - who), who);
		if (!strcmp(jid, me) || verified(k, jid, id) ||
		    *store_text(about("ok", jid)) || n++)
			continue;
		strcpy(first, jid);
		oldest = id;
	}
	if (n > MOST)
		drop(k, first, oldest);
}

static int
altered(const char *jid)
{
	const char *k = NULL, *s;

	while ((k = store_next("once/changed-", k)))
		if ((s = strchr(k + 13, '/')) && !strcmp(s + 1, jid))
			return 1;
	return 0;
}

static int
chosen(const char *jid)
{
	return *store_text(about("clear", jid)) == '3';
}

static int
known(int k, const char *jid, uint32_t id, const char *print, const uchar *pin,
    int learn)
{
	const char *old = store_text(path(k, "dev", jid, id));
	const uchar *key = store_get(keyname(k, jid, print), NULL);
	size_t more = k == QUANTUM ? PIN : 0;
	uchar buf[1 + PIN] = { strcmp(jid, me) && !judged(jid) ? 't' : 'u' };
	char hex[129], line[256];
	int shown, was = 1;

	if ((*old && strcmp(old, print)) || (key && more && memcmp(key + 1, pin, PIN))) {
		changed(jid, id, print);
		return 0;
	}
	if (!*old && crowded(k, jid)) {
		once("crowd", jid, "1", "too many devices, new ones are ignored");
		return 0;
	}
	if (!learn)
		return 1;
	if (!key) {
		if (keyless(jid))
			ui_plain(jid, chosen(jid) ? 2 : 0);
		if (*store_text(about("clear", jid)) && !chosen(jid)) {
			put(about("clear", jid), "");
			ui_note(jid, "their app can encrypt now, so from here on what you "
			    "write is encrypted");
		}
		if (more)
			memcpy(buf + 1, pin, PIN);
		shown = readable(k, hex, print, pin);
		if (shown && paired(jid, hex)) {
			*buf = 'v';
			was = omemo_known(jid);
		}
		store_put(keyname(k, jid, print), buf, 1 + more);
		if (shown && (*buf != 't' ||
		    !strcmp(store_text("people"), "wait until verified"))) {
			snprintf(line, sizeof line, "new device%s, %s: %s",
			    k ? " (not post-quantum)" : "", *buf == 'v' ?
			    "verified, its keys are the ones in the link" :
			    "it gets nothing until you verify it", hex);
			ui_note(jid, line);
		}
	}
	if (!*old) {
		put(path(k, "dev", jid, id), print);
		trim(k);
	}
	if (!was) {
		ui_known(jid);
		omemo_release(jid);
	}
	return 1;
}

static int
bundlekey(struct buf *b, struct node *n, struct node *sig, int kem)
{
	struct buf key = { 0 }, s = { 0 };
	uint32_t id;
	int ok;

	if (!kem)
		add(&key, "\5", 1);
	ok = n && number(node_attr(n, "id"), &id) && unb64(&key, n->text) &&
	    key.len == (kem ? 1569 : 33) &&
	    unb64(&s, sig ? sig->text : node_attr(n, "sig"));
	if (ok) {
		map(b, 3);
		text(b, "id");
		head(b, 0, id);
		text(b, "public");
		bin(b, key.p, key.len);
		text(b, "signature");
		bin(b, s.p ? s.p : (uchar *)"", s.len);
	}
	wipe(&key);
	wipe(&s);
	return ok;
}

static struct node *
pick(struct node *keys, const char *tag, size_t *total)
{
	struct node *n;
	uint32_t r;

	*total = 0;
	for (n = keys ? keys->child : NULL; n; n = n->next)
		*total += !strcmp(n->name, tag);
	if (!*total || RAND_bytes((uchar *)&r, sizeof r) != 1)
		return NULL;
	for (r %= *total, n = keys->child; n; n = n->next)
		if (!strcmp(n->name, tag) && !r--)
			return n;
	return NULL;
}

static int
signatures(struct buf *b, struct node *n, struct buf *pin)
{
	struct node *ik = node_get(n, PQ " pq-ik"), *pq = node_get(n, PQ " pq-sig"),
	    *sig = node_get(n, PQ " ik-sig");
	struct buf one = { 0 }, two = { 0 };
	int ok;

	ok = ik && pq && sig && (!*node_attr(ik, "type") ||
	    !strcmp(node_attr(ik, "type"), "ML-DSA-87")) &&
	    unb64(pin, ik->text) && pin->len == PIN &&
	    unb64(&one, pq->text) && one.len == 4627 &&
	    unb64(&two, sig->text) && two.len == 64;
	if (ok) {
		map(b, 2);
		text(b, "pq");
		bin(b, one.p, one.len);
		text(b, "ik");
		bin(b, two.p, two.len);
	}
	wipe(&one);
	wipe(&two);
	return ok;
}

static void
peer(struct buf *b, const char *jid, uint32_t id)
{
	map(b, 4);
	text(b, "local");
	address(b, me, self);
	text(b, "key");
	stored(b, "pq/ik");
	text(b, "remote");
	address(b, jid, id);
	text(b, "session");
	stored(b, name("session", jid, id));
}

static void
fingerprint(char *out, const uchar *ik)
{
	EVP_EncodeBlock((uchar *)out, ik, 33);
}

static int
build(const char *jid, uint32_t id, struct node *n)
{
	struct node *ec, *kem, *k, *last = node_get(n, PQ " kem-spk"),
	    *ik = node_get(n, PQ " ik"), *pool = node_get(n, PQ " kem-prekeys");
	struct buf b = { 0 }, pin = { 0 }, identity = { 0 }, sig = { 0 };
	struct reply r = { 0 };
	const uchar *p;
	char print[45];
	size_t total, len;
	int ok;

	add(&identity, "\5", 1);
	ec = pick(node_get(n, PQ " prekeys"), PQ " pk", &total);
	kem = pick(pool, PQ " kem-pk", &total);
	ok = ik && last && ec && unb64(&identity, ik->text) && identity.len == 33 &&
	    signatures(&sig, n, &pin);
	if (ok) {
		begin(&b, "Build", 8);
		peer(&b, jid, id);
		bin(&b, identity.p, identity.len);
		bin(&b, pin.p, pin.len);
		add(&b, sig.p, sig.len);
		map(&b, 3);
		text(&b, "signed");
		ok = node_get(n, PQ " spks") && bundlekey(&b, node_get(n, PQ " spk"),
		    node_get(n, PQ " spks"), 0);
		text(&b, "kem");
		ok = ok && node_get(n, PQ " kem-spks") &&
		    bundlekey(&b, last, node_get(n, PQ " kem-spks"), 1);
		text(&b, "one_time");
		list(&b, total);
		for (k = pool ? pool->child : NULL; ok && k; k = k->next)
			if (!strcmp(k->name, PQ " kem-pk"))
				ok = bundlekey(&b, k, NULL, 1);
		ok = ok && bundlekey(&b, ec, NULL, 0) && (kem ?
		    bundlekey(&b, kem, NULL, 1) :
		    bundlekey(&b, last, node_get(n, PQ " kem-spks"), 1));
		head(&b, 0, (uint64_t)time(NULL) * 1000);
	}
	if (ok && (ok = call(&b, &r))) {
		fingerprint(print, identity.p);
		if ((ok = known(QUANTUM, jid, id, print, pin.p, 1))) {
			p = bytes(r.value, &len);
			store_put(name("session", jid, id), p, len);
			put(name("new", jid, id), "1");
			ok = save();
		}
	}
	done(&r);
	wipe(&b);
	wipe(&pin);
	wipe(&identity);
	wipe(&sig);
	return ok;
}

static int
usable(int k, const char *jid, uint32_t id)
{
	struct buf b = { 0 };
	struct reply r;
	const uchar *p;
	uint64_t n;
	int ok;

	if (!store_get(path(k, "session", jid, id), NULL))
		return 0;
	if (k != QUANTUM)
		return 1;
	begin(&b, "Info", 2);
	list(&b, 1);
	list(&b, 2);
	stored(&b, name("session", jid, id));
	null(&b);
	head(&b, 0, (uint64_t)time(NULL) * 1000);
	if (!call(&b, &r))
		return 0;
	p = item(r.value, &n);
	p = field(p, "Usable");
	ok = p && *p == 0xf5;
	done(&r);
	return ok;
}

static int
unused(int k, const char *jid, uint32_t id)
{
	return *store_text(path(k, "new", jid, id)) != 0;
}

static void
used(int k, const char *jid, uint32_t id)
{
	if (unused(k, jid, id))
		store_put(path(k, "new", jid, id), "", 0);
}

static int
exact(uchar *out, size_t size, struct node *n, int five)
{
	struct buf b = { 0 };
	int ok = n && unb64(&b, n->text) && b.len == size + five &&
	    (!five || *b.p == 5);

	if (ok)
		memcpy(out, b.p + five, size);
	wipe(&b);
	return ok;
}

static int
buildclassic(int k, const char *jid, uint32_t id, struct node *n)
{
	struct classic_bundle o = { 0 };
	int old = k == OLD;
	struct node *spk = kid(n, k, old ? "signedPreKeyPublic" : "spk"), *pk;
	char tag[NAME], print[45];
	uchar ik[33] = { 5 };
	size_t total;

	snprintf(tag, sizeof tag, "%s %s", ns[k], old ? "preKeyPublic" : "pk");
	pk = pick(kid(n, k, "prekeys"), tag, &total);
	if (!pk || !exact(o.spk, 32, spk, old) || !exact(o.pk[0], 32, pk, old) ||
	    !exact(o.ik, 32, kid(n, k, old ? "identityKey" : "ik"), old) ||
	    !exact(o.sig, 64, kid(n, k, old ? "signedPreKeySignature" : "spks"), 0) ||
	    !number(node_attr(spk, old ? "signedPreKeyId" : "id"), &o.spkid) ||
	    !number(node_attr(pk, old ? "preKeyId" : "id"), &o.pkid[0]))
		return 0;
	memcpy(ik + 1, o.ik, 32);
	fingerprint(print, ik);
	if (!known(k, jid, id, print, NULL, 0) || !lib[k]->build(jid, id, &o) ||
	    !known(k, jid, id, print, NULL, 1))
		return 0;
	put(path(k, "new", jid, id), "1");
	return save();
}

static void
envelope(struct buf *b, const char *to, const char *body, const char *extra)
{
	static const char abc[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
	    "abcdefghijklmnopqrstuvwxyz0123456789+/", end[] = "</rpad></envelope>";
	char stamp[32], *s;
	uchar c;
	size_t x;

	str(b, "<envelope xmlns='" SCE "'><content>");
	if (body) {
		s = xmpp_escape(body);
		str(b, "<body xmlns='jabber:client'>");
		str(b, s);
		str(b, "</body>");
		OPENSSL_cleanse(s, strlen(s));
		free(s);
	}
	if (extra)
		str(b, extra);
	moment(stamp, sizeof stamp, 0);
	str(b, "</content><time stamp='");
	str(b, stamp);
	str(b, "'/><from jid='");
	str(b, me);
	str(b, "'/><to jid='");
	str(b, to);
	str(b, "'/><rpad>");
	x = b->len + strlen(end) + 1;
	for (x = xmpp_blur(x, 256) - x + 1; x--; add(b, abc + (c & 63), 1))
		if (RAND_bytes(&c, 1) != 1)
			c = 0;
	str(b, end);
}

static void
skipped(int k, const struct target *who)
{
	ui_note(who->jid, "a device missed this message, getting its keys again");
	renew(k, who->jid, who->id);
}

static size_t
quantum(const struct target *who, size_t total, const char *to, struct buf *plain,
    struct buf *x)
{
	struct buf b = { 0 };
	const char *open = NULL;
	const uchar *p, *end, *data;
	struct reply r;
	uint64_t n, k;
	size_t reached = 0, len;
	int kex;

	begin(&b, "Send", 7);
	address(&b, me, self);
	stored(&b, "pq/ik");
	stored(&b, "pq/pq");
	list(&b, total);
	for (k = 0; k < total; k++) {
		list(&b, 2);
		address(&b, who[k].jid, who[k].id);
		stored(&b, name("session", who[k].jid, who[k].id));
	}
	text(&b, to);
	bin(&b, plain->p, plain->len);
	head(&b, 0, (uint64_t)time(NULL) * 1000);
	if (!call(&b, &r))
		return 0;
	str(x, "<header sid='");
	num(x, self);
	str(x, "'>");
	if (field(r.value, "Signature")) {
		str(x, "<pq-auth>");
		auth(x, field(r.value, "Signature"));
		str(x, "</pq-auth>");
	}
	p = item(field(r.value, "Messages"), &n);
	for (k = 0; k < n && k < total; k++, p = end) {
		end = skip(p);
		if (*p == 0xf6) {
			store_put(name("session", who[k].jid, who[k].id), "", 0);
			skipped(QUANTUM, &who[k]);
			continue;
		}
		if (open != who[k].jid) {
			str(x, open ? "</keys><keys jid='" : "<keys jid='");
			str(x, open = who[k].jid);
			str(x, "'>");
		}
		reached += who[k].jid != me;
		kex = *field(p, "KEX") == 0xf5;
		str(x, "<key rid='");
		num(x, who[k].id);
		str(x, kex ? "' kex='true'>" : "'>");
		data = bytes(field(p, "Data"), &len);
		b64(x, data, len);
		str(x, "</key>");
		data = bytes(field(p, "Session"), &len);
		store_put(name("session", who[k].jid, who[k].id), data, len);
	}
	str(x, open ? "</keys></header>" : "</header>");
	element(x, "payload", r.value, "Payload", 0);
	element(x, "commit", r.value, "Commit", 0);
	done(&r);
	return reached;
}

static size_t
classical(int k, const struct target *who, size_t total, struct buf *plain,
    struct buf *x)
{
	uchar key[CLASSIC_KEY], iv[CLASSIC_IV], out[CLASSIC_OUT];
	uchar *load = malloc(plain->len + 16);
	const char *open = NULL;
	size_t reached = 0, i, size, len, keylen;
	int kex;

	if (!load || !lib[k]->seal(load, &size, key, &keylen, iv,
	    plain->p ? plain->p : (uchar *)"", plain->len)) {
		OPENSSL_cleanse(key, sizeof key);
		free(load);
		return 0;
	}
	str(x, "<header sid='");
	num(x, self);
	str(x, "'>");
	for (i = 0; i < total; i++) {
		if (!lib[k]->encrypt(who[i].jid, who[i].id, key, keylen, out, &len, &kex)) {
			skipped(k, &who[i]);
			continue;
		}
		if (k == TWO && open != who[i].jid) {
			str(x, open ? "</keys><keys jid='" : "<keys jid='");
			str(x, open = who[i].jid);
			str(x, "'>");
		}
		reached += who[i].jid != me;
		str(x, "<key rid='");
		num(x, who[i].id);
		str(x, !kex ? "'>" : k == OLD ? "' prekey='true'>" : "' kex='true'>");
		b64(x, out, len);
		str(x, "</key>");
	}
	if (k == OLD)
		part(x, k, "iv", NULL, 0, iv, sizeof iv);
	str(x, open ? "</keys></header>" : "</header>");
	if (plain->len) {
		str(x, "<payload>");
		b64(x, load, size);
		str(x, "</payload>");
	}
	free(load);
	OPENSSL_cleanse(key, sizeof key);
	return reached;
}

static void
unkeep(struct sent *s)
{
	if (s->text)
		OPENSSL_cleanse(s->text, strlen(s->text));
	free(s->text);
	s->text = NULL;
}

static struct sent *
number_sent(int k, const char *to, const char *id)
{
	struct sent *s = &sent[++numbered % RECENT];

	unkeep(s);
	snprintf(s->id, sizeof s->id, "%s", id);
	snprintf(s->to, sizeof s->to, "%s", to);
	s->number = numbered;
	s->box = 0;
	s->kind = k;
	s->state = SENT;
	return s;
}

static struct chat *
chat_with(const char *jid)
{
	static struct chat none;
	struct chat *c;

	for (c = chats; c && strcmp(c->jid, jid); c = c->next)
		;
	if (c)
		return c;
	if (!(c = calloc(1, sizeof *c)))
		return &none;
	strcpy(c->jid, jid);
	c->next = chats;
	return chats = c;
}

static const char *
answers(char *tags, size_t size, const char *to, const char *body)
{
	const char *end = strchr(body, '\n'), *p;
	char id[NAME] = "", *safe;
	int n = 0;

	if (!end || end - body < 3 || end - body - 2 >= NAME)
		return end ? end + 1 : body + 1;
	body += strncmp(body + 2, "open ", 5) ? 0 : 5;
	snprintf(id, sizeof id, "%.*s", (int)(end - body - 2), body + 2);
	for (p = ++end; *p == '>'; p += *p == '\n')
		for (n++; *p && *p != '\n'; p++)
			n += (*p & 0xc0) != 0x80;
	if (room(to) || !*p)
		return end;
	safe = xmpp_escape(id);
	snprintf(tags, size, "<reply xmlns='" REPLY "' to='%s' id='%s'/><fallback "
	    "xmlns='urn:xmpp:fallback:0' for='" REPLY "'><body start='0' end='%d'/>"
	    "</fallback>", body[1] == '1' ? me : to, safe, n);
	free(safe);
	return end;
}

static void
label(char *mid, size_t size, int asked)
{
	char box[32];
	uint32_t id;

	if (RAND_bytes((uchar *)&id, sizeof id) != 1)
		id = 0;
	snprintf(mid, size, "%s%lx%lx", asked ? "" : "empty",
	    (unsigned long)time(NULL), (unsigned long)id);
	if (omemo_box) {
		sprintf(box, "mid/%lu", omemo_box);
		if (*store_text(box))
			snprintf(mid, size, "%s", store_text(box));
		else
			put(box, mid);
	}
}

static int
shout(const char *to, const char *body)
{
	char mid[40], id[48], was[NAME] = "", tags[8 * NAME + JID + 400] = "", *safe, *text;
	const char *end, *felt = NULL;
	int group = public(to), what = body && *body <= 6 ? *body : 0;

	if (!body)
		return 0;
	if (group && what >= 1 && what <= 4) {
		ui_note(to, "not sent, in a public group nothing can be changed, "
		    "deleted or reacted to, and nothing disappears");
		return 0;
	}
	if (what == 2) {
		ui_note(to, "not sent, without encryption nothing disappears");
		return 0;
	}
	if (what == 1 || what == 3 || what == 4) {
		if (strncmp(body + 1, "open ", 5)) {
			ui_note(to, "not sent, that message was encrypted, so it can only be "
			    "changed, deleted or reacted to with encryption");
			return 0;
		}
		end = body + strcspn(body, "\n");
		if ((what != 3 && !*end) || end - body > NAME)
			return 0;
		snprintf(was, sizeof was, "%.*s", (int)(end - body - 1), body + 1);
		safe = xmpp_escape(was + 5);
		body = *end ? end + 1 : RETRACTED ", but your app can't do that";
		felt = what == 4 ? body : NULL;
		text = xmpp_escape(felt ? felt : "");
		if (felt)
			snprintf(tags, sizeof tags, "<reactions xmlns='" REACT "' id='%s'>%s%s%s"
			    "</reactions><store xmlns='urn:xmpp:hints'/>", safe,
			    *felt ? "<reaction>" : "", text, *felt ? "</reaction>" : "");
		else if (what == 3)
			snprintf(tags, sizeof tags, "<retract xmlns='" RETRACT "' id='%s'/>"
			    "<fallback xmlns='urn:xmpp:fallback:0' for='" RETRACT "'/><store "
			    "xmlns='urn:xmpp:hints'/>", safe);
		else
			snprintf(tags, sizeof tags, "<replace xmlns='" CORRECT "' id='%s'/>",
			    safe);
		free(text);
		free(safe);
	}
	if (!group && !strncmp(body, "aesgcm://", 9)) {
		ui_note(to, "file not sent, its key would go out without encryption");
		return 0;
	}
	if (what == 5)
		body = answers(tags, sizeof tags, to, body);
	if (what == 6) {
		safe = xmpp_escape(++body);
		if (strlen(safe) < sizeof tags - 60)
			sprintf(tags, "<x xmlns='jabber:x:oob'><url>%s</url></x>", safe);
		free(safe);
	}
	label(mid, sizeof mid, 1);
	if (!group && !felt && what != 3)
		twice(to, mid, body);
	if (!save())
		return 0;
	safe = xmpp_escape(body);
	xmpp_stanza("<message type='%s' to='%s' id='%s'>%s%s%s%s%s</message>",
	    group ? "groupchat" : "chat", to, mid, felt ? "" : "<body>", felt ? "" : safe,
	    felt ? "" : "</body>", tags,
	    group || felt || what == 3 ? "" : "<request xmlns='" RECEIPTS "'/>");
	free(safe);
	if (felt || what == 3) {
		number_sent(OLD, to, mid);
		if (felt)
			ui_react(to, NULL, 1, was, felt);
		else
			ui_gone(to, NULL, 1, was);
		return 1;
	}
	snprintf(id, sizeof id, "open %s", mid);
	omemo_id = id;
	omemo_fix = was;
	ui_message(to, NULL, number_sent(group ? QUANTUM : OLD, to, mid)->number,
	    UI_MINE | UI_OPEN, body);
	omemo_id = omemo_fix = "";
	return 1;
}

static int
foreign(int k, const char *jid, uint32_t id)
{
	const char *l;
	unsigned long last;
	uint32_t other;
	int heard;

	if (*store_text(path(QUANTUM, "dev", jid, id)))
		return 0;
	for (l = devices(QUANTUM, jid); *l; ) {
		l = device(l, &other);
		if (other == id)
			return 0;
	}
	if (sscanf(store_text(about("heard", jid)), "%d %lu", &heard, &last) == 2 &&
	    last == id && (heard == TWO || heard == OLD))
		return heard == k;
	return k == TWO || !reaches(TWO, jid, id) ||
	    !store_get(path(TWO, "session", jid, id), NULL);
}

static int
mixed(const char *jid)
{
	const char *l;
	uint32_t id;
	int k;

	for (k = TWO; k < KINDS; k++)
		for (l = devices(k, jid); *l; ) {
			l = device(l, &id);
			if ((id != self || strcmp(jid, me)) && reaches(k, jid, id) &&
			    foreign(k, jid, id))
				return 1;
		}
	return 0;
}

static int
beside(int k, const char *to, struct buf *plain, struct buf *x, int *unverified)
{
	static struct target who[TARGETS];
	const char *jid = to, *l;
	struct buf b = { 0 };
	size_t total = 0, i;
	uint32_t id;
	int reached;

	for (;; jid = me) {
		for (l = devices(k, jid); *l && total < TARGETS; ) {
			l = device(l, &id);
			if ((id == self && !strcmp(jid, me)) || !foreign(k, jid, id))
				continue;
			if (reaches(k, jid, id) &&
			    store_get(path(k, "session", jid, id), NULL)) {
				who[total].jid = jid;
				who[total++].id = id;
			} else if (jid == to && *store_text(path(k, "dev", jid, id)))
				*unverified += !verified(k, jid, id);
		}
		if (jid == me || !strcmp(to, me))
			break;
	}
	if (!total)
		return 0;
	reached = classical(k, who, total, plain, &b) > 0;
	if (b.len) {
		str(x, "<encrypted xmlns='");
		str(x, ns[k]);
		str(x, "'>");
		str(x, (char *)b.p);
		str(x, "</encrypted>");
	}
	for (i = 0; i < total; i++)
		used(k, who[i].jid, who[i].id);
	wipe(&b);
	return reached;
}

static int
transmit(int k, const char *to, const char *body, const char *extra, uint32_t only)
{
	static struct target who[TARGETS];
	struct buf x = { 0 }, plain = { 0 }, left = { 0 }, file = { 0 }, more = { 0 }, old = { 0 };
	struct room *r = room(to);
	const char *l, *jid, *end = body && (*body == 1 || *body == 4) ? strchr(body, '\n') : NULL;
	const char *asked = body, *felt = end && *body == 4 ? end + 1 : NULL, *full;
	char mid[40], *safe, tags[8 * NAME + JID + 400] = "", open[6 * NAME + 200] = "", was[NAME] = "", said[NAME], *text;
	int change = body && *body == 2, gone = body && *body == 3;
	unsigned long timer = change ? strtoul(body + 1, NULL, 10) :
	    strtoul(store_text(about("timer", to)), NULL, 10);
	uint32_t id;
	size_t total = 0, reached = 0, had, i, n = crowd(to);
	int unverified = 0, missing = 0, both, weak = 0;

	if (r && public(to))
		return shout(to, body);
	if (body && (*body == 1 || *body == 3 || *body == 4) &&
	    !strncmp(body + 1, "open ", 5)) {
		ui_note(to, "not sent, that message went out without encryption, so it can only "
		    "be changed, deleted or reacted to while this chat is not encrypted");
		return 0;
	}
	if (body && *body == 6)
		asked = ++body;
	if (end) {
		snprintf(was, sizeof was, "%.*s", (int)(end - body - 1), body + 1);
		safe = xmpp_escape(was);
		if (felt) {
			text = xmpp_escape(felt);
			snprintf(tags, sizeof tags, "<reactions xmlns='" REACT "' id='%s'>%s%s%s"
			    "</reactions>", safe, *felt ? "<reaction>" : "", text,
			    *felt ? "</reaction>" : "");
			free(text);
		} else
			snprintf(tags, sizeof tags, "<replace xmlns='" CORRECT "' id='%s'/>", safe);
		free(safe);
		body = felt ? NULL : end + 1;
	}
	if (felt && k == OLD) {
		*tags = 0;
		snprintf(said, sizeof said, *felt ? "/me reacted with %s" :
		    "/me took a reaction back", felt);
		body = said;
	}
	if (body && *body == 5)
		body = answers(tags, sizeof tags - 250, to, body);
	full = body;
	if (body && !strncmp(body, "aesgcm://", 9) && (end = strchr(body, '\n'))) {
		str(&file, body);
		file.p[end - body] = 0;
		body = (char *)file.p;
		if (k != OLD) {
			safe = xmpp_escape(end + 1);
			snprintf(tags, sizeof tags, "<file xmlns='" META "'><name>%s</name></file>",
			    strlen(safe) < 6 * NAME ? safe : "");
			free(safe);
		}
	}
	if (gone) {
		snprintf(was, sizeof was, "%s", body + 1);
		safe = xmpp_escape(was);
		snprintf(tags, sizeof tags, "<retract xmlns='" RETRACT "' id='%s'/><fallback "
		    "xmlns='urn:xmpp:fallback:0' for='" RETRACT "'/>", safe);
		free(safe);
		body = RETRACTED ", but your app can't do that";
	}
	if (change || (body && timer && !gone))
		sprintf(tags + strlen(tags), "<ephemeral xmlns='" TIMER "' timer='%lu'/>",
		    timer);
	if (change)
		body = NULL;
	if (r && !private(to)) {
		ui_note(to, "not sent, this group is not private");
		wipe(&file);
		return 0;
	}
	for (i = 0; i < n + !(only || extra || !strcmp(to, me)); i++) {
		jid = i == n ? me : people[i];
		had = total;
		for (l = devices(k, jid); *l || only; ) {
			if (only)
				id = only;
			else
				l = device(l, &id);
			if (total < TARGETS && (id != self || strcmp(jid, me))) {
				if ((r ? verified(k, jid, id) : reaches(k, jid, id)) &&
				    store_get(path(k, "session", jid, id), NULL)) {
					who[total].jid = jid;
					who[total++].id = id;
					reached += i < n;
				} else if (*store_text(path(k, "dev", jid, id))) {
					unverified += !verified(k, jid, id);
				}
			}
			if (only)
				break;
		}
		if (r && i < n && had == total) {
			str(&left, missing++ ? ", " : "");
			str(&left, jid);
		}
	}
	if (!reached || n == CROWD || total == TARGETS) {
		if (asked)
			ui_note(to, reached ? "not sent, this group is too big" :
			    !n ? "not sent, nobody else is in this group" :
			    unverified ? "not sent, verify a device first, "
			    "/verify shows how" : !r && find(k, to, 0) && find(k, to, 0)->bad ?
			    "not sent, could not look up their devices, try again later" :
			    "not sent, no device with usable keys");
		wipe(&left);
		wipe(&file);
		return 0;
	}
	label(mid, sizeof mid, asked != NULL);
	if (k != OLD && asked && !change && !gone && !felt)
		sprintf(tags + strlen(tags), "<origin-id xmlns='urn:xmpp:sid:0' id='%s'/>",
		    mid);
	if (k == OLD && (extra || change)) {
		xmpp_stanza("<message type='%s' to='%s' id='%s'>%s<store "
		    "xmlns='urn:xmpp:hints'/></message>", r ? "groupchat" : "chat", to, mid,
		    change ? tags : extra);
		if (change)
			number_sent(k, to, mid);
		wipe(&left);
		return 1;
	}
	both = k == QUANTUM && !r && asked && !only && (omemo_known(to) || !altered(to));
	if (both)
		envelope(&plain, to, body, *tags ? tags : extra);
	if (both)
		weak = beside(TWO, to, &plain, &more, &unverified);
	if (both && !change) {
		str(&old, !felt ? body : *felt ? "/me reacted with " : "/me took a reaction back");
		if (felt)
			str(&old, felt);
		had = more.len;
		weak |= beside(OLD, to, &old, &more, &unverified);
		if (more.len > had && (gone || (*was && !felt))) {
			safe = xmpp_escape(was);
			snprintf(open, sizeof open, gone ? "<retract xmlns='" RETRACT "' id='%s'/>"
			    "<fallback xmlns='urn:xmpp:fallback:0' for='" RETRACT "'/>" :
			    "<replace xmlns='" CORRECT "' id='%s'/>", safe);
			free(safe);
		}
	}
	wipe(&old);
	if (body && missing)
		str(&left, " can't read this, no verified device with usable keys");
	if (body && (r || omemo_known(to)))
		once("others", to, missing ? (char *)left.p : unverified ? "1" : "", missing ?
		    (char *)left.p : unverified ? "unverified devices don't get your "
		    "messages, /verify shows them" : NULL);
	if (body && !r && !omemo_known(to))
		once("blind", to, "1", "this is encrypted, but you didn't verify them yet, so "
		    "their server could be reading along. /verify when you can");
	if (weak)
		once("mixed", to, "1", "they also use an app that only knows normal omemo, so it "
		    "gets a copy of what you write. that keeps the servers out too, but it is not "
		    "post-quantum");
	wipe(&left);
	if (k == OLD && body)
		str(&plain, body);
	else if (!both && (k == QUANTUM || asked || extra))
		envelope(&plain, to, body, *tags ? tags : extra);
	reached = k == QUANTUM ? quantum(who, total, to, &plain, &x) :
	    classical(k, who, total, &plain, &x);
	for (i = 0; i < total; i++)
		used(k, who[i].jid, who[i].id);
	wipe(&plain);
	if (!reached || !save()) {
		if (asked)
			ui_note(to, "not sent, encryption failed, try again");
		wipe(&more);
		wipe(&x);
		wipe(&file);
		return 0;
	}
	xmpp_stanza("<message type='%s' to='%s' id='%s'><encrypted xmlns='%s'>%s"
	    "</encrypted>%s<encryption xmlns='urn:xmpp:eme:0' name='%s' "
	    "namespace='%s'/>%s%s%s%s%s</message>", r ? "groupchat" : "chat", to, mid,
	    ns[k], (char *)x.p, more.p ? (char *)more.p : "",
	    title[k], ns[k], asked || extra ? "<store xmlns='urn:xmpp:hints'/>" :
	    "<no-store xmlns='urn:xmpp:hints'/>", body && !r ?
	    "<request xmlns='" RECEIPTS "'/>" : "", body ? "<body>This message is encrypted with "
	    "OMEMO.</body>" : "", body && !r && !strcmp(store_text("seen"), "on") ?
	    "<markable xmlns='" MARKERS "'/>" : "", k == OLD ? tags : open);
	wipe(&more);
	wipe(&x);
	if (felt) {
		number_sent(k, to, mid);
		ui_react(to, NULL, 1, was, felt);
	} else if (gone) {
		number_sent(k, to, mid);
		ui_gone(to, NULL, 1, was);
	} else if (body) {
		omemo_id = mid;
		omemo_fix = was;
		omemo_timer = timer;
		ui_message(to, NULL, number_sent(k, to, mid)->number,
		    UI_MINE | (k || weak ? UI_CLASSIC : 0), full);
		omemo_id = omemo_fix = "";
		omemo_timer = 0;
	} else if (change) {
		number_sent(k, to, mid);
	}
	wipe(&file);
	return 1;
}

int
omemo_signal(const char *to, const char *extra)
{
	char jid[JID + 1];

	return bare(jid, to) && strcmp(jid, me) && !room(jid) && omemo_known(jid) &&
	    transmit(newest(jid) ? QUANTUM : TWO, jid, NULL, extra, 0);
}

unsigned long
omemo_device(void)
{
	return self;
}

static int
early(int k, const char *jid, uint32_t id)
{
	struct ask *a = find(k, jid, id);

	return unused(k, jid, id) && reaches(k, jid, id) &&
	    (a ? a->pending || a->turn < since : since > 0);
}

static int
prepared(int k, const char *jid, int others)
{
	struct ask *a = ask(k, jid, 0);
	const char *l;
	uint32_t id;
	int waiting = 0, again;

	if (a && a->pending)
		return 0;
	for (l = devices(k, jid); *l; ) {
		l = device(l, &id);
		if ((id == self && !strcmp(jid, me)) || (others && !foreign(k, jid, id)))
			continue;
		again = early(k, jid, id);
		if ((!again && usable(k, jid, id)) ||
		    !(a = again ? renew(k, jid, id) : ask(k, jid, id)))
			continue;
		a->early |= again;
		waiting += a->pending;
	}
	return !waiting;
}

static int
ready(int k, const char *jid)
{
	return prepared(k, jid, 0);
}

static int
hybrid(const char *jid)
{
	return *devices(QUANTUM, jid) || store_next(keyname(QUANTUM, jid, ""), NULL);
}

static int
newest(const char *jid)
{
	return hybrid(jid) && !*store_text(about("older", jid));
}

static int
sessions(int k, const char *jid)
{
	const char *l;
	uint32_t id;

	for (l = devices(k, jid); *l; ) {
		l = device(l, &id);
		if (reaches(k, jid, id) && store_get(path(k, "session", jid, id), NULL))
			return 1;
	}
	return 0;
}

static int
person(const char *jid, int alone)
{
	struct ask *a;
	const char *l;
	unsigned long last;
	uint32_t id;
	int k, waiting = 0;

	for (k = TWO; alone && k < KINDS; k++) {
		ask(k, jid, 0);
		ask(k, me, 0);
	}
	a = ask(QUANTUM, jid, 0);
	if (a && a->pending)
		return WAIT;
	if (alone && *store_text(about("older", jid))) {
		if (!ready(QUANTUM, jid))
			return WAIT;
		if (sessions(QUANTUM, jid)) {
			put(about("older", jid), "");
			ui_note(jid, "their app has post-quantum keys again, from here on "
			    "those are used");
		}
	}
	if (!a || a->bad || (alone ? newest(jid) : hybrid(jid))) {
		waiting = !ready(QUANTUM, jid) | !ready(QUANTUM, me);
		for (k = TWO; alone && !waiting && k < KINDS; k++)
			waiting = !prepared(k, jid, 1) | !prepared(k, me, 1);
		return waiting ? WAIT : QUANTUM;
	}
	for (k = TWO; k < KINDS; k++)
		waiting |= !ready(k, jid) | !ready(k, me);
	if (waiting)
		return WAIT;
	if (sscanf(store_text(about("heard", jid)), "%d %lu", &k, &last) == 2 &&
	    (k == TWO || k == OLD) && reaches(k, jid, last))
		return k;
	for (k = TWO; k < KINDS; k++)
		for (l = devices(k, jid); *l; ) {
			l = device(l, &id);
			if (reaches(k, jid, id))
				return k;
		}
	return *devices(TWO, jid) ? TWO : OLD;
}

static int
trusted(int k, const char *jid)
{
	char prefix[NAME];
	const char *s = NULL;

	snprintf(prefix, sizeof prefix, "%s", keyname(k, jid, ""));
	while ((s = store_next(prefix, s)) && *store_text(s) != 'v')
		;
	return s != NULL;
}

int
omemo_quantum(const char *to)
{
	char jid[JID + 1];
	size_t n, i;

	if (!bare(jid, to))
		return 0;
	n = crowd(jid);
	for (i = 0; i < n && (room(jid) ? hybrid(people[i]) : newest(people[i])); i++)
		;
	return n && i == n && (room(jid) || !mixed(jid));
}

int
omemo_caller(const char *who, int fetch)
{
	char jid[JID + 1];
	int k;

	if (!bare(jid, who) || !strcmp(jid, me) || room(jid))
		return 0;
	k = newest(jid) ? QUANTUM : OLD;
	if (fetch)
		(void)ready(k, jid);
	return !trusted(k, jid) ? 0 : k == QUANTUM ? 2 : 1;
}

int
omemo_checked(const char *who, unsigned long device)
{
	char jid[JID + 1];

	return bare(jid, who) && device && device <= 0xffffffff && verified(OLD, jid, device);
}

char *
omemo_wrap(const char *who, unsigned long device, const char *what)
{
	char jid[JID + 1];
	struct target to = { jid, device };
	struct buf plain = { 0 }, x = { 0 };
	int ok;

	if (!omemo_checked(who, device) || !bare(jid, who) || !ready(OLD, jid) ||
	    !store_get(path(OLD, "session", jid, device), NULL))
		return NULL;
	str(&plain, what);
	str(&x, "<encrypted xmlns='" AXOLOTL "'>");
	ok = classical(OLD, &to, 1, &plain, &x);
	str(&x, "</encrypted>");
	used(OLD, jid, device);
	wipe(&plain);
	if (ok && save())
		return (char *)x.p;
	wipe(&x);
	return NULL;
}

int
omemo_mine(const char *who)
{
	char jid[JID + 1];

	return bare(jid, who) && !strcmp(jid, me);
}

int
omemo_known(const char *who)
{
	int k;

	for (k = 0; k < KINDS && !trusted(k, who); k++)
		;
	return k < KINDS || !strcmp(who, me);
}

int
omemo_friend(const char *who)
{
	return omemo_known(who) || *store_text(about("ok", who));
}

static int
route(const char *jid)
{
	struct room *r = room(jid);
	struct ask *a;
	size_t n, i, count, most = 0;
	int k, best = QUANTUM, waiting = 0, weak = 0;

	if (!r)
		return person(jid, 1);
	if (r->state != IN || !r->caught)
		return WAIT;
	if (public(jid))
		return QUANTUM;
	for (k = INFO; k <= MEMBERS; k++)
		waiting |= (a = ask(k, jid, 0)) && a->pending;
	if (waiting)
		return WAIT;
	n = crowd(jid);
	waiting = !ready(QUANTUM, me);
	for (i = 0; i < n; i++) {
		k = person(people[i], 0);
		waiting |= k == WAIT;
		weak |= k > QUANTUM;
	}
	if (waiting || !weak)
		return waiting ? WAIT : QUANTUM;
	for (k = TWO; k < KINDS; k++)
		for (waiting |= !ready(k, me), i = 0; i < n; i++)
			waiting |= !ready(k, people[i]);
	if (waiting)
		return WAIT;
	for (k = 0; k < KINDS; k++) {
		for (count = i = 0; i < n; i++)
			count += trusted(k, people[i]) &&
			    (k != TWO || person(people[i], 0) != OLD);
		if (count > most) {
			most = count;
			best = k;
		}
	}
	return best;
}

static void
unbox(unsigned long box)
{
	char key[32];

	sprintf(key, "out/%lu", box);
	store_put(key, "", 0);
	sprintf(key, "mid/%lu", box);
	if (*store_text(key))
		store_put(key, "", 0);
	save();
}

static int
doubted(int k, const char *jid)
{
	const char *l;
	uint32_t id;
	int found = 0;

	for (l = devices(k, jid); *l; ) {
		l = device(l, &id);
		if (reaches(k, jid, id))
			return 0;
		found |= *store_text(path(k, "dev", jid, id)) != 0;
	}
	return found;
}

static int
failed(int k, const char *jid)
{
	struct ask *a;
	const char *l;
	uint32_t id;

	for (l = devices(k, jid); *l; ) {
		l = device(l, &id);
		if (reaches(k, jid, id) && store_get(path(k, "session", jid, id), NULL))
			return 0;
	}
	for (a = asks; a && (!a->bad || a->kind != k || strcmp(a->jid, jid)); a = a->next)
		;
	return a != NULL;
}

static int
left(const char *jid)
{
	int k, waiting = 0;

	for (k = 0; k < KINDS; k++)
		waiting |= !ready(k, jid);
	if (waiting)
		return WAIT;
	for (k = 0; k < KINDS; k++) {
		if (sessions(k, jid) || doubted(k, jid))
			return k;
		if (!find(k, jid, 0) || failed(k, jid))
			return LOST;
	}
	return KINDS;
}

static int
agreed(const char *jid)
{
	const char *s = store_text(about("clear", jid));

	return *s == '2' || *s == '3' || (*s && keyless(jid));
}

static void
back(const char *jid)
{
	int open = *store_text(about("clear", jid)) != 0;

	if (!open && !*store_text(about("once/gone", jid)))
		return;
	put(about("clear", jid), "");
	put(about("once/gone", jid), "");
	ui_plain(jid, 0);
	if (open)
		ui_note(jid, "their app can encrypt again, so from here on what you write is "
		    "encrypted");
}

static void
unkeyed(struct letter *l, int older)
{
	int first = keyless(l->to);

	if (!l->told)
		ui_plain(l->to, first ? 1 : older ? 4 : 3);
	l->told = l->late = 1;
	if (older) {
		put(about("clear", l->to), "");
		once("gone", l->to, "2", "their post-quantum keys are gone, only the older omemo "
		    "is left, so this waits. either they use another app now, or a server hides "
		    "the new keys. ask them some other way first. /older uses the older one, "
		    "that is still encrypted");
	} else if (!first) {
		once("gone", l->to, "1", "they could get encrypted messages before and now their "
		    "keys are gone, so this waits. either they use another app now, or a server "
		    "hides the keys to read along. ask them some other way first. /plain lets "
		    "you write without encryption, then your server and theirs can read "
		    "everything");
	}
	if (first)
		once("plain", l->to, "1", "their app can't get encrypted messages, so this waits. maybe "
	    "omemo is only turned off there. /plain lets you write without encryption, but then "
	    "your server and theirs can read everything");
}

static void
hold(struct letter *l)
{
	struct letter *o;

	for (o = letters; o && (!o->told || strcmp(o->to, l->to)); o = o->next)
		;
	if (!l->told)
		ui_held(l->to, l->box);
	l->told = 1;
	if (!o)
		ui_note(l->to, *store_text(about("pair", l->to)) ? "none of their devices has "
		    "the keys from the link you opened, so this waits. ask them for a new "
		    "link, or compare the words: /verify" : "this waits and goes out by "
		    "itself once you verify them, /verify shows how");
}

static void
kick(const char *jid)
{
	struct letter **p, *l;
	int all = !strcmp(jid, me), k, kind, lost, ok, person, open;

	for (p = &letters; (l = *p); ) {
		since = l->turn;
		person = !room(l->to) && strcmp(l->to, me);
		if (l->shut || (!all && strcmp(l->to, jid) && !room(l->to)) ||
		    sent[(numbered + 1) % RECENT].box ||
		    (k = person && chosen(l->to) ? OLD : route(l->to)) == WAIT) {
			p = &l->next;
			continue;
		}
		if (person && !chosen(l->to) && doubted(k, l->to)) {
			back(l->to);
			hold(l);
			p = &l->next;
			continue;
		}
		kind = k;
		if (person && chosen(l->to))
			kind = KINDS;
		else if (!room(l->to) && failed(k, l->to))
			kind = LOST;
		else if (person && !sessions(k, l->to))
			kind = left(l->to);
		if (kind == WAIT) {
			p = &l->next;
			continue;
		}
		lost = kind == LOST;
		open = kind == KINDS;
		if (open ? !agreed(l->to) : k == QUANTUM && (kind == TWO || kind == OLD)) {
			if (!open && !omemo_known(l->to) && !altered(l->to) &&
			    !*store_text(about("older", l->to))) {
				back(l->to);
				put(about("older", l->to), "1");
				ui_note(l->to, "their post-quantum keys are gone, so the older "
				    "omemo is used from here on. that is still encrypted");
				continue;
			}
			unkeyed(l, !open);
			p = &l->next;
			continue;
		}
		if (person && kind == k)
			back(l->to);
		if (!lost && !open && kind != k) {
			if (!l->late++)
				ui_note(l->to, "their app has no encryption keys that work right "
				    "now, this waits and is tried again");
			p = &l->next;
			continue;
		}
		if (lost && net_i2p(l->to) == net_i2p(me)) {
			if (!l->late++)
				ui_note(l->to, "could not look up their devices, this waits and "
				    "is tried again");
			p = &l->next;
			continue;
		}
		if (lost)
			ui_note(l->to, "not sent. one of you is on an i2p server and the other is not, "
			    "those usually can't reach each other");
		omemo_box = l->box;
		ok = !lost && (open ? shout(l->to, l->text) :
		    transmit(k, l->to, l->text, NULL, 0));
		omemo_box = 0;
		if (!ok) {
			ui_waiting(l->to, l->box, NULL);
			unbox(l->box);
		} else if (!room(l->to)) {
			sent[numbered % RECENT].box = l->box;
			sent[numbered % RECENT].letter = l->box;
			if (!omemo_known(l->to))
				sent[numbered % RECENT].text = strdup(l->text);
		}
		*p = l->next;
		OPENSSL_cleanse(l->text, strlen(l->text));
		free(l->text);
		free(l);
	}
	since = 0;
}

static struct letter *
post(const char *to, const char *body, unsigned long box)
{
	struct letter *l, **p;

	if (!(l = calloc(1, sizeof *l)) || !(l->text = strdup(body)) ||
	    !bare(l->to, to) || !strchr(l->to, '@')) {
		free(l ? l->text : NULL);
		free(l);
		return NULL;
	}
	l->box = box;
	l->turn = ++turns;
	for (p = &letters; *p; p = &(*p)->next)
		if (!strcmp((*p)->to, l->to) && (*p)->turn < l->turn)
			l->turn = (*p)->turn;
	*p = l;
	ui_waiting(l->to, box, body);
	return l;
}

static const char *
held(const char *jid, const char *s)
{
	size_t n = strlen(jid);
	const char *text;
	char key[32];

	while ((s = store_next("mid/", s))) {
		snprintf(key, sizeof key, "out/%s", s + 4);
		text = store_text(key);
		if (!strncmp(text, jid, n) && text[n] == '\n')
			break;
	}
	return s;
}

static void
again(struct room *r)
{
	const char *s = NULL;
	unsigned long box;
	struct letter *l;
	char key[32];

	while (!r->put && (s = held(r->jid, s))) {
		box = strtoul(s + 4, NULL, 10);
		for (l = letters; l && l->box != box; l = l->next)
			;
		snprintf(key, sizeof key, "out/%lu", box);
		if (!l)
			post(r->jid, store_text(key) + strlen(r->jid) + 1, box);
	}
	r->put = 1;
	kick(r->jid);
}

static void
discard(unsigned long box)
{
	struct letter **p, *l;

	for (p = &letters; (l = *p) && l->box != box; p = &l->next)
		;
	if (l) {
		*p = l->next;
		OPENSSL_cleanse(l->text, strlen(l->text));
		free(l->text);
		free(l);
	}
	unbox(box);
}

void
omemo_drop(const char *to, unsigned long box)
{
	struct letter *l, *next;
	const char *s;

	for (l = letters; l; l = next) {
		next = l->next;
		if (!strcmp(l->to, to) && (!box || box == l->box))
			discard(l->box);
	}
	while (!box && (s = held(to, NULL)))
		discard(strtoul(s + 4, NULL, 10));
}

static void
settle(struct room *r, const char *id)
{
	const char *s = NULL;

	while ((s = held(r->jid, s)))
		if (!strcmp(store_text(s), id)) {
			discard(strtoul(s + 4, NULL, 10));
			return;
		}
}

static void
vacate(struct room *r, const char *nick)
{
	struct occupant **p = &r->here, *o;

	while ((o = *p)) {
		if (nick && strcmp(o->nick, nick)) {
			p = &o->next;
			continue;
		}
		*p = o->next;
		free(o->nick);
		free(o);
	}
}

static void
enter(struct room *r)
{
	r->state = OUT;
	r->at = time(NULL);
	renew(INFO, r->jid, 0);
}

static void
knock(struct room *r, int state)
{
	char *nick = xmpp_escape(alias(r->jid));

	vacate(r, NULL);
	r->state = state;
	r->caught = r->put = 0;
	r->at = time(NULL);
	xmpp_stanza("<presence to='%s/%s'><x xmlns='" MUC "'><history "
	    "maxstanzas='0'/></x></presence>", r->jid, nick);
	free(nick);
}

static void
depart(struct room *r)
{
	char *nick = xmpp_escape(alias(r->jid));

	xmpp_stanza("<presence type='unavailable' to='%s/%s'/>", r->jid, nick);
	free(nick);
	r->state = SHUT;
}

static void
joined(struct room *r)
{
	char since[32];
	int k;

	r->state = IN;
	r->warned = 0;
	put(about("room", r->jid), "1");
	if (!*store_text(about("since", r->jid))) {
		moment(since, sizeof since, 0);
		put(about("since", r->jid), since);
	}
	save();
	ui_group(r->jid, public(r->jid) != 0);
	if (public(r->jid)) {
		ui_note(r->jid, "you are in the public group, nothing here is encrypted. what "
		    "is said while you are away is lost");
		r->caught = 1;
		again(r);
		return;
	}
	ui_note(r->jid, "you are in the group");
	for (k = OWNERS; k <= MEMBERS; k++)
		renew(k, r->jid, 0);
	if (r->archive) {
		catchup(r);
		return;
	}
	ui_note(r->jid, "this group keeps no history, what is sent while you are "
	    "away is lost");
	r->caught = 1;
	again(r);
}

static void
forgetroom(struct room *r)
{
	static const char *const what[] = { "room", "private", "open", "since", "last",
		"owner", "admin", "member" };
	struct room **p;
	struct letter *l;
	struct chore *c;
	const char *s;
	size_t i;

	while ((s = held(r->jid, NULL)))
		discard(strtoul(s + 4, NULL, 10));
	for (l = letters; l; )
		if (!strcmp(l->to, r->jid)) {
			discard(l->box);
			l = letters;
		} else {
			l = l->next;
		}
	for (i = 0; i < sizeof what / sizeof *what; i++)
		store_put(about(what[i], r->jid), "", 0);
	save();
	vacate(r, NULL);
	for (p = &rooms; *p != r; p = &(*p)->next)
		;
	*p = r->next;
	while ((c = r->chores)) {
		r->chores = c->next;
		free(c);
	}
	free(r);
}

static struct letter *
keep(const char *to, const char *body)
{
	struct letter *l;
	struct buf b = { 0 };
	char key[32];

	if (!(l = post(to, body, boxed + 1)))
		return NULL;
	sprintf(key, "out/%lu", ++boxed);
	str(&b, l->to);
	str(&b, "\n");
	str(&b, body);
	store_put(key, b.p, b.len);
	wipe(&b);
	if (!save())
		ui_note(l->to, "this message will be lost if you quit now");
	return l;
}

static int
walled(struct sent *s, struct node *m)
{
	struct letter *l;

	if (!s->text || strcmp(reason(m), "policy-violation") || !(l = keep(s->to, s->text)))
		return 0;
	unkeep(s);
	l->shut = l->told = 1;
	ui_waiting(s->to, s->letter, NULL);
	once("walled", s->to, "1", "their server refuses messages from people they didn't "
	    "accept yet. this waits and goes out again once they accept you");
	return 1;
}

int
omemo_send(const char *to, const char *body)
{
	struct letter *l;
	char jid[JID + 1];

	if (bare(jid, to) && room(jid) && room(jid)->offered) {
		ui_note(jid, "not sent, you are not in this public group. to join it: /public "
		    "and a name");
		return 1;
	}
	if (!(l = keep(to, body)))
		return 0;
	if (room(l->to) && room(l->to)->state != IN)
		ui_note(l->to, "you are not in the group right now, kept until you are");
	kick(l->to);
	return 1;
}

static void
unpack(void)
{
	const char *k = NULL;
	char *s, *text;

	while ((k = store_next("out/", k))) {
		boxed = strtoul(k + 4, NULL, 10) > boxed ? strtoul(k + 4, NULL, 10) :
		    boxed;
		if (!(s = strdup(store_text(k))) || !(text = strchr(s, '\n'))) {
			free(s);
			continue;
		}
		*text++ = 0;
		if (!*store_text("pq/blind"))
			put(about("wait", s), "1");
		if (post(s, text, strtoul(k + 4, NULL, 10)) && (room(s) || omemo_known(s)))
			ui_note(s, "sending a message left from last time");
		OPENSSL_cleanse(text, strlen(text));
		free(s);
	}
	put("pq/blind", "1");
}

void
omemo_tick(void)
{
	time_t now = time(NULL);
	struct sent *s;
	struct ask *a;
	struct room *r;
	struct letter *l;
	char *nick;
	int late = eager;

	expire();
	eager = 0;
	for (s = sent; s < sent + RECENT; s++)
		if (s->box && !xmpp_unsent(s->id)) {
			unbox(s->box);
			s->box = 0;
			late = 1;
		}
	for (a = asks; a; a = a->next)
		if (a->pending && now - a->at > PATIENCE) {
			if (failing(a))
				ui_note(a->jid, a->kind < KINDS ? "no answer about their devices" :
				    "no answer from the group");
			a->pending = 0;
			a->bad = late = 1;
			a->at = now;
		}
	for (r = rooms; r; r = r->next) {
		if (r->state == OUT && now - r->at > 2 * RETRY) {
			enter(r);
		} else if ((r->state == JOINING || r->state == CREATING) &&
		    now - r->at > PATIENCE) {
			ui_note(r->jid, "no answer from the group");
			enter(r);
		} else if (r->state == IN && !r->caught && now - r->at > PATIENCE) {
			r->at = now;
			catchup(r);
		} else if (r->state == IN && now - r->at > QUIET) {
			r->at = now;
			nick = xmpp_escape(alias(r->jid));
			xmpp_stanza("<iq type='get' id='ping' to='%s/%s'><ping "
			    "xmlns='urn:xmpp:ping'/></iq>", r->jid, nick);
			free(nick);
		}
	}
	for (l = letters; l && !l->late; l = l->next)
		;
	if (l && now - tried > FRESH) {
		tried = now;
		late = 1;
	}
	if (late)
		kick(me);
}

void
omemo_awake(void)
{
	struct room *r;

	for (r = rooms; r; r = r->next)
		if (r->state == IN)
			r->at = 0;
}

int
omemo_waiting(void)
{
	struct letter *l;
	int n = 0;

	for (l = letters; l; l = l->next)
		n += *l->text != 2;
	return n;
}

static void
catchup(struct room *r)
{
	char *last = xmpp_escape(store_text(r ? about("last", r->jid) : "pq/last"));

	xmpp_stanza("<iq type='set' id='missed'%s%s%s><query xmlns='" MAM "'>"
	    "<x xmlns='jabber:x:data' type='submit'><field var='FORM_TYPE' "
	    "type='hidden'><value>" MAM "</value></field>%s%s%s</x>"
	    "<set xmlns='" RSM "'><max>50</max>%s%s%s</set></query></iq>",
	    r ? " to='" : "", r ? r->jid : "", r ? "'" : "",
	    *last ? "" : "<field var='start'><value>", *last ? "" :
	    store_text(r ? about("since", r->jid) : "pq/since"),
	    *last ? "" : "</value></field>",
	    *last ? "<after>" : "", last, *last ? "</after>" : "");
	free(last);
}

void
omemo_start(void)
{
	struct ask *a;
	struct letter *l;
	struct room *r;
	int k;

	for (a = asks; a; a = a->next)
		a->pending = a->healed = 0, a->at = 0, a->turn = 0;
	caught = 0;
	started = time(NULL);
	xmpp_stanza("<iq type='set' id='carbons'><enable xmlns='" CARBONS "'/></iq>");
	catchup(NULL);
	for (r = rooms; r; r = r->next)
		enter(r);
	for (k = 0; k < KINDS; k++) {
		if (publishing[k])
			put(own(k, "dirty"), "1");
		publishing[k] = 0;
		ask(k, me, 0);
		if (!checked[k] && !*store_text(own(k, "dirty")))
			ask(k, me, self);
		publish(k);
	}
	for (l = letters; l; l = l->next)
		route(l->to);
}

static void
enroll(int k, const char *others, const char *id)
{
	xmpp_stanza("<iq type='set' id='%s'><pubsub xmlns='" PUBSUB "'>"
	    "<publish node='%s'><item id='current'><%s xmlns='%s'>%s"
	    "<device id='%lu'/></%s></item></publish>"
	    "<publish-options>" FORM("#publish-options", "")
	    "</publish-options></pubsub></iq>", id, lists[k], listtag[k], ns[k],
	    others ? others : "", (unsigned long)self, listtag[k]);
}

static void
listed(int k, const char *jid, struct node *items, int missing)
{
	struct node *n = NULL, *i;
	struct buf ids = { 0 }, xml = { 0 };
	char key[NAME], tag[NAME];
	const char *l;
	uint32_t id, other = 0;
	int total = 0, mine = strcmp(jid, me);

	snprintf(tag, sizeof tag, "%s device", ns[k]);
	if (!items && !missing)
		return;
	for (i = items ? items->child : NULL; i; i = i->next)
		if (kid(i, k, listtag[k]))
			n = kid(i, k, listtag[k]);
	for (n = n ? n->child : NULL; n && total < DEVICES; n = n->next) {
		if (strcmp(n->name, tag) || !number(node_attr(n, "id"), &id))
			continue;
		for (l = ids.p ? (char *)ids.p : ""; *l && other != id; )
			l = device(l, &other);
		if (other == id)
			continue;
		if (total++)
			str(&ids, " ");
		num(&ids, id);
		str(&xml, "<device id='");
		num(&xml, id);
		str(&xml, "'/>");
		mine |= id == self;
	}
	snprintf(key, sizeof key, "%s/list/%s", space[k], jid);
	if (strcmp(store_text(key), ids.p ? (char *)ids.p : "")) {
		store_put(key, ids.p, ids.len);
		save();
	}
	if (!mine)
		enroll(k, (char *)xml.p, "list");
	if (k == QUANTUM && !strcmp(jid, me))
		ready(k, me);
	wipe(&ids);
	wipe(&xml);
}

static const char *
reason(struct node *n)
{
	struct node *e = node_get(n, "jabber:client error");
	const char *s = e && e->child ? strchr(e->child->name, ' ') : NULL;

	return s ? s + 1 : "no reason given";
}

void
omemo_refused(const char *who, struct node *n, const char *what)
{
	struct node *t = node_get(node_get(n, "jabber:client error"), ERRORS " text");
	char s[512];

	snprintf(s, sizeof s, "%s, a server refused it: %.60s%s%.300s", what, reason(n),
	    t && *t->text ? ". it says: " : "", t ? t->text : "");
	ui_note(who, s);
}

static int
passing(struct node *n)
{
	return !strcmp(node_attr(node_get(n, "jabber:client error"), "type"), "wait") ||
	    !strncmp(reason(n), "remote-server", 13);
}

static void
complain(struct room *r, const char *what, const char *why)
{
	char line[NAME];

	snprintf(line, sizeof line, "%s: %s", what, why);
	ui_note(r->jid, line);
}

static void
choice(struct room *r, const char *what, int hidden)
{
	char line[NAME];

	r->offered = 1 + hidden;
	snprintf(line, sizeof line, "/public %s name", r->jid);
	complain(r, what, line);
}

static void
offer(struct room *r, int hidden)
{
	ui_group(r->jid, 1);
	ui_note(r->jid, "this is a public group. you are not in it yet, because nothing in it "
	    "is encrypted. what you risk:");
	ui_note(r->jid, "everybody in it, now or later, can read and keep what you write. so can "
	    "your server and the one of the group. you can't take anything back");
	ui_note(r->jid, hidden ? "the others see the name you choose. the server of the group "
	    "and the people who run it see your address too" :
	    "everybody in it can see your address, not only the name you choose");
	ui_note(r->jid, "nobody is verified. anybody can take any name, also the one of a friend");
	ui_note(r->jid, "links and files from strangers can show them your ip address when you "
	    "open them");
	choice(r, "to join anyway, with a name that doesn't lead to you", hidden);
}

static void
told(struct room *r, struct ask *a, struct node *n, int ok)
{
	struct node *q = node_get(n, DISCO " query"), *i;
	struct buf b = { 0 };
	char jid[JID + 1], line[NAME];
	const char *var;
	int closed = 0, open = 0, hidden = 0, known, was;
	size_t j, all;

	if (!ok) {
		a->bad = 1;
		if (a->kind == INFO && !passing(n) && r->state != IN)
			r->state = SHUT;
		if (!r->warned++)
			complain(r, a->kind == INFO ? "could not look up the group" :
			    "no full member list, people who are offline may miss "
			    "messages", reason(n));
		return;
	}
	if (a->kind != INFO) {
		q = node_get(n, MUC "#admin query");
		known = *store_text(about(level[a->kind - OWNERS], r->jid));
		all = crowd(r->jid);
		for (i = q ? q->child : NULL; i; i = i->next)
			if (!strcmp(i->name, MUC "#admin item") &&
			    bare(jid, node_attr(i, "jid"))) {
				str(&b, b.len ? " " : "");
				str(&b, jid);
				for (j = 0; j < all && strcmp(people[j], jid); j++)
					;
				if (known && j == all && strcmp(jid, me)) {
					snprintf(line, sizeof line, "%s is now a member", jid);
					ui_note(r->jid, line);
				}
			}
		var = about(level[a->kind - OWNERS], r->jid);
		if (strcmp(store_text(var), b.len ? (char *)b.p : ""))
			store_put(var, b.p, b.len);
		save();
		wipe(&b);
		return;
	}
	r->archive = 0;
	for (i = q ? q->child : NULL; i; i = i->next) {
		var = node_attr(i, "var");
		closed |= !strcmp(var, "muc_membersonly");
		open |= !strcmp(var, "muc_nonanonymous");
		hidden |= !strcmp(var, "muc_semianonymous");
		r->archive |= !strcmp(var, MAM);
	}
	hidden &= !open;
	was = public(r->jid);
	put(about("private", r->jid), !was && closed && open ? "1" : "");
	save();
	if (was ? was == '0' && !hidden : (!closed || !open) && r->state != CREATING &&
	    !*store_text(about("room", r->jid))) {
		if (r->state != OUT)
			depart(r);
		r->state = SHUT;
		offer(r, hidden);
	} else if (!was && (!closed || !open)) {
		ui_note(r->jid, "this group is not private, it has to be members only "
		    "with visible addresses");
		if (r->state != OUT)
			depart(r);
		r->state = SHUT;
	} else if (r->state == OUT) {
		knock(r, JOINING);
	} else if (r->state == CREATING) {
		joined(r);
	}
}

static void
configure(struct room *r, struct node *n)
{
	static const char *const want[][2] = {
		{ "muc#roomconfig_membersonly", "1" },
		{ "muc#roomconfig_whois", "anyone" },
		{ "muc#roomconfig_persistentroom", "1" },
		{ "muc#roomconfig_publicroom", "0" },
		{ "muc#roomconfig_enablearchiving", "1" },
		{ "muc#roomconfig_mam", "1" },
		{ "mam", "1" },
	};
	struct node *f = node_get(node_get(n, MUC "#owner query"), "jabber:x:data x");
	struct buf b = { 0 };
	size_t i;

	str(&b, "<field var='FORM_TYPE' type='hidden'><value>" MUC
	    "#roomconfig</value></field>");
	for (f = f ? f->child : NULL; f; f = f->next)
		for (i = 0; i < sizeof want / sizeof *want; i++)
			if (!strcmp(node_attr(f, "var"), want[i][0])) {
				str(&b, "<field var='");
				str(&b, want[i][0]);
				str(&b, "'><value>");
				str(&b, want[i][1]);
				str(&b, "</value></field>");
			}
	xmpp_stanza("<iq type='set' id='config' to='%s'><query xmlns='" MUC
	    "#owner'><x xmlns='jabber:x:data' type='submit'>%s</x></query></iq>",
	    r->jid, (char *)b.p);
	wipe(&b);
}

static void
invite(struct room *r, const char *who)
{
	xmpp_stanza("<message to='%s'><x xmlns='" INVITE "' jid='%s'/><store "
	    "xmlns='urn:xmpp:hints'/></message>", who, r->jid);
	complain(r, "invited", who);
}

static void
chore(struct room *r, const char *what, const char *guest, const char *as)
{
	struct chore *c = calloc(1, sizeof *c);

	if (!c)
		return;
	snprintf(c->id, sizeof c->id, "%s:%s", what, guest);
	c->next = r->chores;
	r->chores = c;
	xmpp_stanza("<iq type='set' id='%s' to='%s'><query xmlns='" MUC
	    "#admin'><item affiliation='%s' jid='%s'/></query></iq>", c->id, r->jid,
	    as, guest);
}

static int
finished(struct room *r, const char *id)
{
	struct chore **p, *c;

	for (p = &r->chores; (c = *p) && strcmp(c->id, id); p = &c->next)
		;
	if (!c)
		return 0;
	*p = c->next;
	free(c);
	return 1;
}

static int
replied(struct room *r, const char *id, struct node *n, int ok)
{
	if (!strcmp(id, "form") || !strcmp(id, "config")) {
		if (!ok) {
			complain(r, "could not make the group private", reason(n));
			depart(r);
		} else if (*id == 'f') {
			configure(r, n);
		} else {
			renew(INFO, r->jid, 0);
		}
	} else if (!strcmp(id, "ping")) {
		if (!ok && !strcmp(reason(n), "not-acceptable") && r->state == IN)
			enter(r);
	} else if (!strncmp(id, "add:", 4) || !strncmp(id, "del:", 4)) {
		if (!finished(r, id))
			return 1;
		if (!ok) {
			complain(r, id + 4, reason(n));
			renew(OWNERS, r->jid, 0);
			renew(ADMINS, r->jid, 0);
			renew(MEMBERS, r->jid, 0);
		} else if (*id == 'a') {
			change(r, id + 4, "member");
			invite(r, id + 4);
		} else {
			change(r, id + 4, "none");
		}
	} else {
		return 0;
	}
	return 1;
}

static void
hall(struct node *n)
{
	const char *from = node_attr(n, "from");
	struct node *q = node_get(n, ITEMS " query"), *i;
	int text = 0, muc = 0;
	char what[8], jid[JID + 1], safe[JID + 1];

	if (*from && !strcmp(from, strchr(me, '@') + 1) && q) {
		for (i = q->child; i && halls < HALLS; i = i->next)
			if (bare(safe, node_attr(i, "jid")) && !strpbrk(node_attr(i, "jid"), "@/")) {
				halls++;
				xmpp_stanza("<iq type='get' id='%s' to='%s'><query xmlns='"
				    DISCO "'/></iq>", hallid, safe);
			}
	}
	q = node_get(n, DISCO " query");
	for (i = q ? q->child : NULL; i; i = i->next) {
		text |= !strcmp(node_attr(i, "category"), "conference") &&
		    !strcmp(node_attr(i, "type"), "text");
		muc |= !strcmp(node_attr(i, "var"), MUC);
	}
	halls--;
	if (text && muc && !strpbrk(from, "@/") &&
	    snprintf(jid, sizeof jid, "%s@%s", wish + 1, from) < (int)sizeof jid) {
		strcpy(what, *wish == 'c' ? "create" : "join");
		*hallid = 0;
		omemo_group(what, jid, "");
	} else if (!halls) {
		*hallid = 0;
		ui_note("", "your server has no groups. with one on another server "
		    "it is group@server");
	}
}

static void
answered(struct node *n)
{
	const char *id = node_attr(n, "id"), *type = node_attr(n, "type");
	int ok = !strcmp(type, "result"), missing;
	struct node *items, *i, *bundle = NULL;
	struct ask *a;
	char from[JID + 1], jid[JID + 1], why[128], last[NAME];
	struct room *r = NULL;
	int k, *all = &caught, ours = !*node_attr(n, "from");

	if (*hallid && !strcmp(id, hallid)) {
		hall(n);
		return;
	}
	if (!ours) {
		if (!bare(from, node_attr(n, "from")))
			return;
		ours = !strcmp(from, me);
		if ((r = room(from)) && replied(r, id, n, ok))
			return;
	}
	for (k = 0; ours && k < KINDS && (strncmp(id, space[k], 2) ||
	    strcmp(id + 2, "bundle")); k++)
		;
	if (ours && k < KINDS && publishing[k]) {
		publishing[k] = 0;
		if (!ok) {
			put(own(k, "dirty"), "1");
			if (!configured[k] && k != OLD) {
				configured[k] = 1;
				xmpp_stanza("<iq type='set' id='pqnode'><pubsub xmlns='"
				    PUBSUB "#owner'><configure node='%s:bundles'>"
				    FORM("#node_config", MANY)
				    "</configure></pubsub></iq>", ns[k]);
				publish(k);
				return;
			}
			ui_note("", "the server refused your keys, nobody can write to you");
			return;
		}
		publish(k);
		return;
	}
	if (!strcmp(id, "missed")) {
		if (!r && !ours)
			return;
		snprintf(last, sizeof last, "%s", r ? about("last", r->jid) : "pq/last");
		if (r)
			all = &r->caught;
		i = node_get(n, MAM " fin");
		bundle = node_get(node_get(i, RSM " set"), RSM " last");
		if (!ok && *store_text(last)) {
			store_put(last, "", 0);
			catchup(r);
			return;
		}
		*all = 1;
		if (bundle && *bundle->text && strcmp(bundle->text, store_text(last))) {
			put(last, bundle->text);
			save();
			if (strcmp(node_attr(i, "complete"), "true")) {
				*all = 0;
				catchup(r);
			}
		}
		if (r && r->caught)
			again(r);
		return;
	}
	if (ours && !strcmp(id, "list") && !ok)
		ui_note("", "the server refused your device list");
	if (ours && !strcmp(id, "forget") && leaving) {
		leaving = ok ? leaving - 1 : 0;
		if (!leaving)
			ui_note(me, ok ? "device removed from your account" :
			    "the server refused to remove the device");
	}
	if (strncmp(id, "pq", 2))
		return;
	for (a = asks; a && a->number != strtoul(id + 2, NULL, 10); a = a->next)
		;
	if (!a || !a->pending || strcmp(*node_attr(n, "from") ? from : me, a->jid))
		return;
	a->pending = 0;
	a->turn = ++turns;
	strcpy(jid, a->jid);
	if (a->kind >= KINDS) {
		if (r)
			told(r, a, n, ok);
		kick(jid);
		return;
	}
	missing = !strcmp(reason(n), "item-not-found") || (!a->id && keyless(jid) &&
	    (!strcmp(reason(n), "service-unavailable") ||
	    !strcmp(reason(n), "feature-not-implemented")));
	if ((i = node_get(n, "jabber:client error")) && (i = i->child) && !missing) {
		snprintf(why, sizeof why, "could not get %s: %s", a->id ?
		    "a device's keys" : "the device list", strchr(i->name, ' ') ?
		    strchr(i->name, ' ') + 1 : "");
		if (failing(a))
			ui_note(jid, why);
		a->bad = 1;
	} else {
		a->failed = 0;
	}
	items = ok ? node_get(node_get(n, PUBSUB " pubsub"), PUBSUB " items") : NULL;
	k = a->kind;
	if (!a->id) {
		listed(k, jid, items, missing || ok);
	} else {
		for (i = items ? items->child : NULL; i; i = i->next)
			if (k == OLD || strtoul(node_attr(i, "id"), NULL, 10) == a->id)
				bundle = kid(i, k, "bundle");
		if (a->id == self && !strcmp(jid, me)) {
			checked[k] = ok || missing;
			if (checked[k] && !bundle) {
				put(own(k, "dirty"), "1");
				publish(k);
			}
		} else if (a->early && !a->heal && !unused(k, jid, a->id)) {
			;
		} else if (!bundle || !(k == QUANTUM ? build(jid, a->id, bundle) :
		    buildclassic(k, jid, a->id, bundle))) {
			if (!a->early || !usable(k, jid, a->id))
				once("broken", jid, "1", "a device has no usable keys, skipped");
		} else if (a->heal) {
			transmit(k, jid, NULL, NULL, a->id);
		}
		a->heal = a->early = 0;
	}
	if (*wanted && route(wanted) != WAIT)
		*wanted = 0;
	kick(jid);
}

static void
heal(int k, const char *jid, uint32_t id)
{
	struct ask *a;

	if (!friend(k, jid, id) || ((a = find(k, jid, id)) && a->healed))
		return;
	if ((a = renew(k, jid, id)))
		a->heal = a->healed = 1;
}

static time_t
when(const char *s)
{
	int y, m, d, hh, mm, ss;
	long days;

	if (sscanf(s, "%4d-%2d-%2dT%2d:%2d:%2d", &y, &m, &d, &hh, &mm, &ss) != 6 ||
	    y < 1970 || m < 1 || m > 12 || !strchr(s, 'Z'))
		return 0;
	y -= m < 3;
	days = 365L * y + y / 4 - y / 100 + y / 400 +
	    (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1 - 719468;
	return (time_t)days * DAY + hh * 3600 + mm * 60 + ss;
}

static int
opened(int k, const uchar *plain, size_t len, const char *from, const char *to,
    time_t stamp, struct node **out)
{
	struct node *n = xmpp_parse((const char *)plain, len), *c;
	int content = 0, sender = 0, target = 0, times = 0, ok;
	char jid[JID + 1];
	time_t at = 0, now = time(NULL);

	*out = n;
	if (!n || strcmp(n->name, SCE " envelope"))
		return 0;
	for (c = n->child; c; c = c->next) {
		if (!strcmp(c->name, SCE " content")) {
			content++;
		} else if (!strcmp(c->name, SCE " time")) {
			times++;
			at = when(node_attr(c, "stamp"));
		} else if (!strcmp(c->name, SCE " from")) {
			sender += bare(jid, node_attr(c, "jid")) && !strcmp(jid, from) ? 1 : 9;
		} else if (!strcmp(c->name, SCE " to")) {
			target += bare(jid, node_attr(c, "jid")) && !strcmp(jid, to) ? 1 : 9;
		}
	}
	if (!stamp)
		stamp = now;
	ok = content == 1 && sender == 1 &&
	    (target == 1 || (!target && k != QUANTUM && !room(to)));
	if (!times && k != QUANTUM)
		return ok;
	return ok && times == 1 && at && at <= now + SKEW && at <= stamp + SKEW &&
	    stamp <= at + SKEW;
}

static const void *
onetime(const char *what, uint32_t id)
{
	const void *p = store_get(name(what, NULL, id), NULL);

	return p ? p : store_get(name("late", NULL, id), NULL);
}

static void
retire(const char *what, uint32_t id)
{
	size_t n;
	const void *p = store_get(name(what, NULL, id), &n);
	char s[32];

	if (p && count("pq/late/") < LATE) {
		store_put(name("late", NULL, id), p, n);
		sprintf(s, "%ld", (long)time(NULL));
		put(name("spent", NULL, id), s);
	}
	store_put(name(what, NULL, id), "", 0);
}

static void
expire(void)
{
	time_t now = time(NULL), at;
	const char *k, *next;
	struct room *r;
	uint32_t id;
	int all = 1, gone = 0;

	if (!caught || (now >= wiped && now - wiped < RETRY))
		return;
	wiped = now;
	for (r = rooms; r; r = r->next)
		all &= r->caught || r->state == SHUT;
	if (!all && now >= started && now - started < 6 * FRESH)
		return;
	for (k = store_next("pq/spent/", NULL); k; k = next) {
		next = store_next("pq/spent/", k);
		at = atol(store_text(k));
		if (now >= at && now - at <= FRESH)
			continue;
		id = strtoul(k + 9, NULL, 10);
		store_put(name("late", NULL, id), "", 0);
		store_put(name("used", NULL, id), "", 0);
		store_put(name("spent", NULL, id), "", 0);
		gone = 1;
	}
	if (gone)
		save();
}

static void
prekeys(struct buf *b, const uchar *info)
{
	uint32_t kem = value(field(info, "KEM")), sid = value(field(info, "Signed"));
	const uchar *p, *end;
	struct buf uses = { 0 };
	size_t n, total = 0;
	uchar *key;

	if (!field(info, "KEM"))
		kem = 0;
	map(b, 4);
	text(b, "signed");
	p = bytes(field(store_get(name("signed", NULL, sid), NULL), "record"), &n);
	n ? bin(b, p, n) : null(b);
	text(b, "ec");
	p = bytes(field(onetime("ec", value(field(info, "EC"))), "record"), &n);
	n ? bin(b, p, n) : null(b);
	text(b, "kem");
	p = onetime("kem", kem);
	if (!p)
		p = store_get(name("last", NULL, kem), NULL);
	p = bytes(field(p, "record"), &n);
	n ? bin(b, p, n) : null(b);
	text(b, "uses");
	key = (uchar *)store_get(name("used", NULL, kem), &n);
	for (p = key, end = key + n; key && p < end; p = skip(p)) {
		add(&uses, p, skip(p) - p);
		total++;
	}
	list(b, total);
	add(b, uses.p, uses.len);
	wipe(&uses);
}

static int
consume(const uchar *r)
{
	const uchar *use = field(r, "Use"), *p;
	struct buf b = { 0 };
	uint32_t kem;
	size_t n;

	if (field(r, "Consumed"))
		retire("ec", value(field(r, "Consumed")));
	if (use) {
		kem = value(field(use, "KEM"));
		retire("kem", kem);
		if (onetime("last", kem)) {
			p = store_get(name("used", NULL, kem), &n);
			if (p)
				add(&b, p, n);
			list(&b, 3);
			head(&b, 0, kem);
			head(&b, 0, value(field(use, "Signed")));
			p = bytes(field(use, "Base"), &n);
			bin(&b, p, n);
			store_put(name("used", NULL, kem), b.p, b.len);
			wipe(&b);
		}
	}
	if (!field(r, "Consumed") && !use)
		return 0;
	put("pq/dirty", "1");
	refill();
	return 1;
}

static void
mark(int k, const char *from, const char *id, int state)
{
	struct sent *s;

	for (s = sent; s < sent + RECENT; s++)
		if (s->number && s->kind == k && s->state < state &&
		    !strcmp(s->id, id) && !strcmp(s->to, from)) {
			s->state = state;
			ui_state(from, s->number, state == SEEN ? "seen" :
			    room(from) ? "in the group" : "delivered");
		}
}

static void
respond(int k, const char *to, uint32_t sid, const char *tag, const char *id)
{
	char *safe = xmpp_escape(id);
	struct buf b = { 0 };

	str(&b, tag);
	str(&b, safe);
	str(&b, "'/>");
	transmit(k, to, NULL, (char *)b.p, *devices(k, to) ? 0 : sid);
	wipe(&b);
	free(safe);
}

void
omemo_seen(const char *who)
{
	char jid[JID + 1];
	struct chat *c;

	if (!bare(jid, who) || strcmp(store_text("seen"), "on") ||
	    !(c = chat_with(jid))->id)
		return;
	if (c->kind != OLD)
		respond(c->kind, jid, c->sid, "<displayed xmlns='" MARKERS "' id='", c->id);
	free(c->id);
	c->id = NULL;
}

static unsigned long
timed(struct node *n)
{
	const char *s = node_attr(node_get(n, TIMER " ephemeral"), "timer");

	return *s && strspn(s, "0123456789") == strlen(s) && strlen(s) < 10 ?
	    strtoul(s, NULL, 10) : 0;
}

static int
retimes(struct node *content)
{
	struct node *c;
	int found = 0;

	if (node_get(content, TIMER " i-want-out"))
		return 1;
	for (c = content ? content->child : NULL; c; c = c->next)
		if (!strcmp(c->name, TIMER " ephemeral"))
			found = *node_attr(c, "timer") != 0;
		else if (!strstr(c->name, " body") || *c->text)
			return 0;
	return found;
}

static const char *
retracts(int k, struct node *m, struct node *content, const char *body)
{
	struct node *n = node_get(k == OLD ? m : content, RETRACT " retract");

	return n && (k != OLD || (body && (!strncmp(body, RETRACTED, strlen(RETRACTED)) ||
	    !strcmp(body, "This message has been retracted by the sender.")))) ?
	    node_attr(n, "id") : NULL;
}

static void
feels(const char *place, const char *who, int mine, const char *id, struct node *n)
{
	char text[128] = "";

	if (!*id || strlen(id) >= NAME || strpbrk(id, "\t\n\v"))
		return;
	for (n = n->child; n; n = n->next)
		if (!strcmp(n->name, REACT " reaction") && *n->text && strlen(n->text) <= 32 &&
		    strlen(text) + strlen(n->text) + 2 < sizeof text) {
			strcat(text, *text ? " " : "");
			strcat(text, n->text);
		}
	ui_react(place, who, mine, id, text);
}

static int
twice(const char *from, const char *id, const char *body)
{
	const char *was = store_text(about("got", from)), *s;
	struct buf b = { 0 };
	uchar md[EVP_MAX_MD_SIZE];
	char sum[18];
	int i, new;

	str(&b, id);
	str(&b, "\n");
	str(&b, body);
	EVP_Digest(b.p, b.len, md, NULL, EVP_sha256(), NULL);
	wipe(&b);
	for (i = 0; i < 8; i++)
		sprintf(sum + 2 * i, "%02x", md[i]);
	strcpy(sum + 16, " ");
	if ((new = !strstr(was, sum))) {
		str(&b, sum);
		for (i = 1, s = was; *s && i < REPEATS; i++, s += 17)
			add(&b, s, 17);
		put(about("got", from), (char *)b.p);
		wipe(&b);
	}
	return !new;
}

static void
deliver(int k, const char *from, const char *to, uint32_t sid, struct node *m,
    struct node *content, const char *body, int answer)
{
	const char *id = node_attr(m, "id"), *place = strcmp(to, me) ? to : from;
	int mine = !strcmp(from, me), ok = verified(k, from, sid), want,
	    friendly = friend(k, from, sid);
	static unsigned long nameless;
	char spare[40];
	struct room *r = room(to);
	struct chat *chat;
	const char *gone = retracts(k, m, content, body), *named;
	time_t at;
	struct node *c, *felt = k == OLD ? NULL : node_get(content, REACT " reactions");
	struct buf file = { 0 };

	c = k == OLD ? NULL : node_get(content, ORIGIN);
	if (*node_attr(c, "id"))
		id = node_attr(c, "id");
	for (c = content && friendly && !mine && !r ? content->child : NULL; c; c = c->next)
		if (!strcmp(c->name, RECEIPTS " received"))
			mark(k, from, node_attr(c, "id"), DELIVERED);
		else if (!strcmp(c->name, MARKERS " displayed"))
			mark(k, from, node_attr(c, "id"), SEEN);
		else if (ok && !strcmp(c->name, CALL)) {
			at = when(node_attr(node_get(content->up, SCE " time"), "stamp"));
			if (labs((long)(time(NULL) - at)) <= STALE)
				call_heard(from, sid, c);
			else if (!strcmp(node_attr(c, "do"), "ring"))
				ui_note(from, "missed call");
		}
	if (k != OLD && retimes(content)) {
		if (ok)
			ui_timer(place, mine ? NULL : from,
			    node_get(content, TIMER " i-want-out") ? 0 : timed(content));
		body = body && *body ? body : NULL;
	}
	if (gone) {
		if (ok && *gone && strlen(gone) < NAME && !strpbrk(gone, "\t\n\v"))
			ui_gone(place, r && !mine ? from : NULL, mine, gone);
		body = NULL;
	}
	if (felt) {
		if (ok)
			feels(place, r && !mine ? from : NULL, mine, node_attr(felt, "id"), felt);
		body = NULL;
	}
	c = k == OLD ? NULL : node_get(node_get(content, META " file"), META " name");
	named = c ? c->text : "";
	if (body && *named && strlen(named) < NAME && !strpbrk(named, "\t\n\v") &&
	    !strncmp(body, "aesgcm://", 9) && !strpbrk(body, " \t\n")) {
		str(&file, body);
		str(&file, "\n");
		str(&file, named);
		body = (char *)file.p;
	}
	if (body && k != QUANTUM && !mine && (ok || !trusted(k, from))) {
		snprintf(spare, sizeof spare, "%d %lu", k, (unsigned long)sid);
		if (strcmp(store_text(about("heard", from)), spare))
			put(about("heard", from), spare);
	}
	want = body && friendly && !mine && !r && *id && strlen(id) < NAME;
	if (body && !(want && twice(from, id, body))) {
		snprintf(spare, sizeof spare, "none%lx-%lx", (unsigned long)time(NULL), ++nameless);
		omemo_id = *id && strlen(id) < NAME && !strpbrk(id, "\t\n\v") ? id : spare;
		omemo_timer = ok ? timed(k == OLD ? m : content) : 0;
		omemo_fix = !ok ? "" :
		    node_attr(node_get(k == OLD ? m : content, CORRECT " replace"), "id");
		if (strlen(omemo_fix) >= NAME || strpbrk(omemo_fix, "\t\n\v"))
			omemo_fix = "";
		ui_message(place, r && !mine ? from : NULL, 0, (mine ? UI_MINE : 0) |
		    (ok ? 0 : UI_UNVERIFIED) | (k ? UI_CLASSIC : 0), body);
		omemo_id = omemo_fix = "";
		omemo_timer = 0;
	}
	if (want) {
		chat = chat_with(from);
		free(chat->id);
		chat->id = strdup(id);
		chat->kind = k;
		chat->sid = sid;
	}
	want = want && node_get(m, RECEIPTS " request");
	if (want)
		respond(k, from, sid, "<received xmlns='" RECEIPTS "' id='", id);
	if (answer && friendly && (!want || k == OLD))
		transmit(k, from, NULL, NULL, sid);
	wipe(&file);
	publish(k);
}

static int
meant(int k, struct node *enc)
{
	struct node *hdr = kid(enc, k, "header"), *keys, *n;
	char jid[JID + 1], tag[NAME];
	uint32_t rid;

	snprintf(tag, sizeof tag, "%s key", ns[k]);
	for (keys = !hdr || k == OLD ? hdr : hdr->child; keys;
	    keys = k == OLD ? NULL : keys->next) {
		if (k != OLD && (!bare(jid, node_attr(keys, "jid")) || strcmp(jid, me)))
			continue;
		for (n = keys->child; n; n = n->next)
			if (!strcmp(n->name, tag) && number(node_attr(n, "rid"), &rid) &&
			    rid == self)
				return 1;
	}
	return 0;
}

static int
unlock(int k, struct node *enc, const char *from, const char *chat, uint32_t *device,
    struct buf *plain, int *ok)
{
	struct node *hdr = kid(enc, k, "header"), *keys, *n, *cand[TRIES],
	    *load = kid(enc, k, "payload");
	const char *kex, *print;
	struct buf data = { 0 }, iv = { 0 };
	char tag[NAME], jid[JID + 1], now[45];
	uchar pinned[33], identity[33] = { 5 }, key[CLASSIC_KEY];
	size_t mine = 0, i, size;
	uint32_t sid, rid;
	int r = CLASSIC_BAD, again = 0, done = 0;

	*ok = 1;
	if (!hdr || !number(node_attr(hdr, "sid"), &sid))
		return 0;
	*device = sid;
	snprintf(tag, sizeof tag, "%s key", ns[k]);
	for (keys = k == OLD ? hdr : hdr->child; keys;
	    keys = k == OLD ? NULL : keys->next) {
		if (k == TWO && (strcmp(keys->name, TWOS " keys") ||
		    !bare(jid, node_attr(keys, "jid")) || strcmp(jid, me)))
			continue;
		for (n = keys->child; n; n = n->next)
			if (!strcmp(n->name, tag) && number(node_attr(n, "rid"), &rid) &&
			    rid == self && mine < TRIES)
				cand[mine++] = n;
	}
	if (!mine) {
		if ((strcmp(from, me) || sid != self) && load)
			ui_note(chat, "a message was not encrypted for this device");
		return 0;
	}
	print = store_text(path(k, "dev", from, sid));
	if (!*print && crowded(k, from)) {
		once("crowd", chat, "1", "too many devices, new ones are ignored");
		return 0;
	}
	if (*print)
		EVP_DecodeBlock(pinned, (const uchar *)print, 44);
	for (i = 0; i < mine && r < CLASSIC_OK && r != CLASSIC_CHANGED; i++) {
		wipe(&data);
		kex = node_attr(cand[i], k == OLD ? "prekey" : "kex");
		if (!unb64(&data, cand[i]->text) || !data.len)
			continue;
		r = lib[k]->decrypt(from, sid, !strcmp(kex, "true") || !strcmp(kex, "1"),
		    data.p, data.len, *print ? pinned + 1 : NULL, identity + 1, key, &size);
		again |= r == CLASSIC_AGAIN;
	}
	if (r == CLASSIC_CHANGED) {
		fingerprint(now, identity);
		changed(chat, sid, now);
	}
	if (r < CLASSIC_OK) {
		if (r != CLASSIC_CHANGED && !again) {
			ui_note(chat, "a message could not be read");
			heal(k, from, sid);
		}
		goto end;
	}
	fingerprint(now, identity);
	used(k, from, sid);
	if (!known(k, from, sid, now, NULL, 1) || !save())
		goto end;
	done = r == CLASSIC_ANSWER ? 2 : 1;
	if (load) {
		wipe(&data);
		n = kid(hdr, k, "iv");
		*ok = unb64(&data, load->text) && data.len && (!n || unb64(&iv, n->text));
		add(plain, data.p, *ok ? data.len : 0);
		*ok = *ok && lib[k]->unseal(plain->p, &size, key, size, iv.p, iv.len,
		    data.p, data.len);
		if (*ok)
			plain->p[plain->len = size] = 0;
	}
end:
	OPENSSL_cleanse(key, sizeof key);
	wipe(&data);
	wipe(&iv);
	return done;
}

static void
takeclassic(int k, struct node *enc, const char *from, const char *to, time_t stamp)
{
	struct node *env = NULL, *load = kid(enc, k, "payload"), *body = NULL;
	const char *chat = strcmp(to, me) ? to : from;
	struct buf data = { 0 }, plain = { 0 };
	char *safe;
	uint32_t sid;
	int ok, r;

	omemo_when = stamp;
	if (!(r = unlock(k, enc, from, chat, &sid, &plain, &ok)))
		goto end;
	if (load) {
		if (ok && k == TWO) {
			ok = opened(k, plain.p, plain.len, from, to, stamp, &env);
			body = node_get(node_get(env, SCE " content"), "jabber:client body");
			if (!body)
				body = node_get(node_get(env, SCE " content"), SCE " body");
		} else if (ok && (ok = strlen((char *)plain.p) == plain.len)) {
			safe = xmpp_escape((char *)plain.p);
			str(&data, "<body>");
			str(&data, safe);
			str(&data, "</body>");
			body = env = xmpp_parse((char *)data.p, data.len);
			ok = body != NULL;
			OPENSSL_cleanse(safe, strlen(safe));
			free(safe);
		}
		if (!ok)
			ui_note(chat, "a message was damaged, forged or too old, dropped");
	}
	deliver(k, from, to, sid, enc->up, ok && k == TWO ?
	    node_get(env, SCE " content") : NULL, ok && body ? body->text : NULL, r == 2);
end:
	node_free(env);
	wipe(&data);
	wipe(&plain);
}

int
omemo_unwrap(const char *who, struct node *enc, char *out, size_t size, unsigned long *device)
{
	struct buf plain = { 0 };
	char jid[JID + 1];
	uint32_t sid;
	int ok = 0, got;

	got = bare(jid, who) && unlock(OLD, enc, jid, jid, &sid, &plain, &ok) && ok && plain.p &&
	    plain.len < size && strlen((char *)plain.p) == plain.len && verified(OLD, jid, sid);
	if (got) {
		strcpy(out, (char *)plain.p);
		*device = sid;
	}
	wipe(&plain);
	publish(OLD);
	return got;
}

static void
take(struct node *enc, const char *from, const char *to, time_t stamp)
{
	struct node *hdr = node_get(enc, PQ " header"), *keys, *k,
	    *cand[TRIES], *env = NULL, *body, *load = node_get(enc, PQ " payload"),
	    *com = node_get(enc, PQ " commit");
	const char *chat = strcmp(to, me) ? to : from;
	struct buf kex = { 0 }, index = { 0 }, b = { 0 }, data = { 0 }, sig = { 0 },
	    pin = { 0 }, payload = { 0 }, commit = { 0 };
	struct reply v = { 0 }, r = { 0 };
	const uchar *infos[TRIES], *p, *identity = NULL;
	char jid[JID + 1], print[45], first[45] = "";
	uint32_t sid, rid;
	size_t total = 0, mine = 0, indexed = 0, i, len;
	uint64_t n;
	int isme, again = 0, ok = 0, empty = 0;

	omemo_when = stamp;
	if (!hdr || !load || !com || !number(node_attr(hdr, "sid"), &sid) ||
	    !unb64(&payload, load->text) || payload.len < 16 ||
	    !unb64(&commit, com->text) || commit.len != 64)
		goto end;
	for (keys = hdr->child; keys; keys = keys->next) {
		if (strcmp(keys->name, PQ " keys"))
			continue;
		snprintf(jid, sizeof jid, "%.*s",
		    (int)strcspn(node_attr(keys, "jid"), "/"), node_attr(keys, "jid"));
		isme = !strcasecmp(jid, me);
		for (k = keys->child; k; k = k->next) {
			if (strcmp(k->name, PQ " key") ||
			    !number(node_attr(k, "rid"), &rid))
				continue;
			if (!strcmp(node_attr(k, "kex"), "true")) {
				if (!unb64(&data, k->text) || !data.len)
					goto end;
				list(&kex, 3);
				text(&kex, jid);
				head(&kex, 0, rid);
				bin(&kex, data.p, data.len);
				wipe(&data);
				total++;
			}
			if (!isme || rid != self || mine == TRIES)
				continue;
			if (!strcmp(node_attr(k, "kex"), "true")) {
				head(&index, 0, total - 1);
				indexed++;
			}
			cand[mine++] = k;
		}
	}
	if (!mine) {
		if ((strcmp(from, me) || sid != self) &&
		    !node_get(enc->up, "urn:xmpp:hints no-store"))
			ui_note(chat, "a message was not encrypted for this device");
		goto end;
	}
	memset(infos, 0, sizeof infos);
	if (indexed) {
		begin(&b, "VerifyAuth", 4);
		address(&b, from, sid);
		k = node_get(hdr, PQ " pq-auth");
		if (!k || !signatures(&sig, k, &pin))
			goto bad;
		list(&b, 2);
		bin(&b, pin.p, pin.len);
		add(&b, sig.p, sig.len);
		list(&b, total);
		add(&b, kex.p, kex.len);
		list(&b, indexed);
		add(&b, index.p, index.len);
		if (!call(&b, &v))
			goto bad;
		p = item(v.value, &n);
		for (i = 0; i < mine; i++)
			if (!strcmp(node_attr(cand[i], "kex"), "true")) {
				infos[i] = *p == 0xf6 ? NULL : p;
				if (infos[i] && !identity)
					identity = bytes(field(p, "Identity"), &len);
				p = skip(p);
			}
		if (identity) {
			fingerprint(first, identity);
			if (!known(QUANTUM, from, sid, first, pin.p, 0))
				goto end;
		}
	}
	for (i = 0; i < mine && !ok; i++) {
		if ((!strcmp(node_attr(cand[i], "kex"), "true") && !infos[i]) ||
		    (!infos[i] && !store_get(name("session", from, sid), NULL)))
			continue;
		wipe(&data);
		if (!unb64(&data, cand[i]->text))
			continue;
		begin(&b, "Receive", 6);
		peer(&b, from, sid);
		bin(&b, data.p, data.len);
		if (infos[i])
			prekeys(&b, infos[i]);
		else
			null(&b);
		text(&b, to);
		bin(&b, payload.p, payload.len);
		bin(&b, commit.p, commit.len);
		if (call(&b, &r))
			ok = 1;
		else
			again |= !strcmp(kind, "DuplicatedMessage");
	}
	if (!ok) {
		if (again)
			goto end;
		goto bad;
	}
	i--;
	identity = bytes(field(r.value, "Identity"), &len);
	fingerprint(print, identity);
	if (strcmp(print, infos[i] ? first : store_text(name("dev", from, sid)))) {
		changed(chat, sid, print);
		goto end;
	}
	p = bytes(field(r.value, "Plain"), &len);
	ok = opened(QUANTUM, p, len, from, to, stamp, &env);
	p = bytes(field(r.value, "Session"), &len);
	store_put(name("session", from, sid), p, len);
	used(QUANTUM, from, sid);
	if (infos[i]) {
		known(QUANTUM, from, sid, first, pin.p, 1);
		empty = consume(r.value);
	}
	p = bytes(field(r.value, "Ratchet"), &len);
	if (value(field(r.value, "Counter")) >= HEARTBEAT && len == 33) {
		fingerprint(print, p);
		if (strcmp(store_text(name("beat", from, sid)), print)) {
			put(name("beat", from, sid), print);
			empty = 1;
		}
	}
	if (!save())
		goto end;
	publish(QUANTUM);
	if (!ok) {
		ui_note(chat, "a message had a forged or old envelope, dropped");
		goto end;
	}
	k = node_get(env, SCE " content");
	if (!(body = node_get(k, "jabber:client body")))
		body = node_get(k, SCE " body");
	deliver(QUANTUM, from, to, sid, enc->up, k, body ? body->text : NULL, empty);
	goto end;
bad:
	ui_note(chat, "a message could not be read");
	heal(QUANTUM, from, sid);
end:
	done(&v);
	done(&r);
	node_free(env);
	wipe(&kex);
	wipe(&index);
	wipe(&b);
	wipe(&data);
	wipe(&sig);
	wipe(&pin);
	wipe(&payload);
	wipe(&commit);
}

int
omemo_voices(void)
{
	return !net_i2p(store_text("host")) && !net_tor(-1) && !net_onion(store_text("host"));
}

static const char *
feature(size_t i)
{
	return strstr(features[i], ":jingle") && !omemo_voices() ? NULL : features[i];
}

char *
omemo_presence(void)
{
	struct buf b = { 0 };
	uchar md[20];
	char ver[29];
	size_t i;

	str(&b, "client/console//<");
	for (i = 0; i < sizeof features / sizeof *features; i++) {
		if (!feature(i))
			continue;
		str(&b, features[i]);
		str(&b, "<");
	}
	EVP_Digest(b.p, b.len, md, NULL, EVP_sha1(), NULL);
	EVP_EncodeBlock((uchar *)ver, md, sizeof md);
	wipe(&b);
	str(&b, "<presence><c xmlns='" CAPS "' "
	    "hash='sha-1' node='urn:clove' ver='");
	str(&b, ver);
	str(&b, "'/></presence>");
	return (char *)b.p;
}

int
omemo_disco(struct node *n)
{
	struct node *q = node_get(n, DISCO " query");
	const char *from = node_attr(n, "from");
	char jid[JID + 1], *id, *to, *node;
	struct buf b = { 0 };
	size_t i;

	if (!q || strcmp(node_attr(n, "type"), "get") || (*from && (!bare(jid, from) ||
	    (strcmp(jid, me) && strcmp(jid, strchr(me, '@') + 1) &&
	    !*store_text(about("share", jid))))))
		return 0;
	id = xmpp_escape(node_attr(n, "id"));
	to = xmpp_escape(from);
	node = xmpp_escape(node_attr(q, "node"));
	for (i = 0; i < sizeof features / sizeof *features; i++) {
		if (!feature(i))
			continue;
		str(&b, "<feature var='");
		str(&b, features[i]);
		str(&b, "'/>");
	}
	xmpp_stanza("<iq type='result' id='%s'%s%s%s><query xmlns='" DISCO "'%s%s%s>"
	    "<identity category='client' type='console'/>%s</query></iq>", id,
	    *to ? " to='" : "", to, *to ? "'" : "", *node ? " node='" : "", node,
	    *node ? "'" : "", (char *)b.p);
	wipe(&b);
	free(id);
	free(to);
	free(node);
	return 1;
}

static int
status(struct node *x, const char *code)
{
	struct node *c;

	for (c = x ? x->child : NULL; c; c = c->next)
		if (!strcmp(c->name, MUC "#user status") &&
		    !strcmp(node_attr(c, "code"), code))
			return 1;
	return 0;
}

static void
present(struct room *r, struct node *n)
{
	struct node *x = node_get(n, MUC "#user x"), *item = node_get(x, MUC "#user item");
	const char *nick = strchr(node_attr(n, "from"), '/'), *type = node_attr(n, "type"),
	    *as = node_attr(item, "affiliation");
	struct occupant *o;
	char jid[JID + 1];
	struct buf b = { 0 };
	int mine = status(x, "110"), open = public(r->jid), all = 0,
	    known = !open && bare(jid, node_attr(item, "jid"));

	r->at = time(NULL);
	if (!strcmp(type, "error")) {
		if (r->state == JOINING || r->state == CREATING) {
			complain(r, "could not join", reason(n));
			r->state = passing(n) ? OUT : SHUT;
			if (open && r->state == SHUT)
				choice(r, "to try another name", open == '0');
		}
		return;
	}
	if (!nick)
		return;
	nick++;
	if (!strcmp(type, "unavailable")) {
		for (o = r->here; o && !known && !open; o = o->next)
			if (!strcmp(o->nick, nick) && (known = 1))
				strcpy(jid, o->jid);
		vacate(r, nick);
		if (known && (!strcmp(as, "none") || !strcmp(as, "outcast")))
			change(r, jid, as);
		if (!mine)
			return;
		if (status(x, "301") || status(x, "321") || status(x, "322") ||
		    node_get(x, MUC "#user destroy")) {
			ui_note(r->jid, "you were removed or the group was closed");
			forgetroom(r);
		} else if (r->state == IN) {
			ui_note(r->jid, "the group dropped you, joining again soon");
			r->state = OUT;
		}
		return;
	}
	if (*type)
		return;
	vacate(r, nick);
	for (o = r->here; o; o = o->next)
		all++;
	if ((known || open) && all < TARGETS && (o = calloc(1, sizeof *o))) {
		strcpy(o->jid, known ? jid : "");
		if (!(o->nick = strdup(nick))) {
			free(o);
			return;
		}
		o->next = r->here;
		r->here = o;
	}
	if (known && *as && strcmp(as, "none") && strcmp(as, "outcast"))
		change(r, jid, as);
	if (mine && r->state == JOINING) {
		if (open) {
			str(&b, open == '0' ? "0" : "1");
			str(&b, nick);
			put(about("open", r->jid), (char *)b.p);
			wipe(&b);
		}
		joined(r);
	} else if (mine && r->state == CREATING) {
		if (status(x, "201")) {
			xmpp_stanza("<iq type='get' id='form' to='%s'><query xmlns='" MUC
			    "#owner'/></iq>", r->jid);
			return;
		}
		ui_note(r->jid, "this group already exists, use /join");
		depart(r);
		forgetroom(r);
	}
}

static void
overheard(struct room *r, struct node *m, const char *nick, const char *id)
{
	static unsigned long count;
	struct node *body = node_get(m, "jabber:client body");
	struct sent *s;
	char spot[48];
	int mine = !strcmp(nick, alias(r->jid));

	if (mine)
		settle(r, id);
	for (s = sent; mine && s < sent + RECENT; s++)
		if (s->number && !strcmp(s->id, id) && !strcmp(s->to, r->jid)) {
			mark(s->kind, r->jid, id, DELIVERED);
			return;
		}
	if (!body || !*body->text)
		return;
	snprintf(spot, sizeof spot, "open %lx-%lx", (unsigned long)time(NULL), ++count);
	omemo_id = spot;
	ui_message(r->jid, mine ? NULL : nick, 0, UI_OPEN | (mine ? UI_MINE : 0), body->text);
	omemo_id = "";
}

static void
heard(struct room *r, struct node *m, time_t stamp, int old)
{
	struct node *x = NULL, *item, *c, *enc = NULL;
	const char *nick = strchr(node_attr(m, "from"), '/'), *id = node_attr(m, "id"),
	    *type = node_attr(m, "type");
	struct occupant *o = NULL;
	char jid[JID + 1], line[NAME];
	int k, known;

	if (!old)
		r->at = time(NULL);
	if (!strcmp(type, "error")) {
		if (old || !strncmp(id, "empty", 5))
			return;
		if (!strcmp(reason(m), "not-acceptable")) {
			if (r->state == IN)
				enter(r);
		} else if (passing(m)) {
			r->state = OUT;
		} else {
			settle(r, id);
			complain(r, "a message did not arrive", reason(m));
		}
		return;
	}
	for (c = m->child; c; c = c->next)
		if (!strcmp(c->name, MUC "#user x"))
			x = c;
	item = node_get(x, MUC "#user item");
	known = !public(r->jid) && bare(jid, node_attr(item, "jid"));
	if (!nick || !*++nick) {
		if (!old && known && *node_attr(item, "affiliation"))
			change(r, jid, node_attr(item, "affiliation"));
		else if (!old && x && x->child)
			renew(INFO, r->jid, 0);
		return;
	}
	if (!old && public(r->jid) && r->state == IN && !strcmp(type, "groupchat"))
		overheard(r, m, nick, id);
	if (strcmp(type, "groupchat") || !private(r->jid))
		return;
	for (c = m->child; c; c = c->next)
		if (!old && r->caught && !strcmp(c->name, "urn:xmpp:sid:0 stanza-id") &&
		    bare(line, node_attr(c, "by")) && !strcmp(line, r->jid))
			put(about("last", r->jid), node_attr(c, "id"));
	if (!old) {
		for (o = r->here; o && strcmp(o->nick, nick); o = o->next)
			;
		if ((known = o != NULL))
			strcpy(jid, o->jid);
	}
	if (!strcmp(nick, me) || (known && !strcmp(jid, me))) {
		settle(r, id);
		for (k = 0; k < KINDS; k++)
			mark(k, r->jid, id, DELIVERED);
	}
	for (k = 0; k < KINDS && !(enc = kid(m, k, "encrypted")); k++)
		;
	if (!known) {
		if (enc && strcmp(nick, me))
			ui_note(r->jid, "a message from someone unknown, not shown");
	} else if (enc) {
		k == QUANTUM ? take(enc, jid, r->jid, stamp) :
		    takeclassic(k, enc, jid, r->jid, stamp);
	} else if (node_get(m, "jabber:client body")) {
		complain(r, "sent something without encryption, not shown", jid);
	}
}

static void
consent(struct room *r, const char *nick)
{
	struct buf b = { 0 };
	struct letter *l;

	if (!*nick || strlen(nick) > 64) {
		choice(r, "add the name they should see, 64 letters at most", r->offered - 1);
		return;
	}
	for (l = letters; l; l = l->next)
		if (!strcmp(l->to, r->jid))
			ui_waiting(r->jid, l->box, NULL);
	omemo_drop(r->jid, 0);
	str(&b, r->offered > 1 ? "0" : "1");
	str(&b, nick);
	put(about("open", r->jid), (char *)b.p);
	wipe(&b);
	r->offered = r->warned = 0;
	knock(r, JOINING);
}

void
omemo_group(const char *what, const char *where, const char *who)
{
	static const char *const name[] = { "", "owner", "admin", "member" };
	char jid[JID + 1], guest[JID + 1] = "", line[NAME];
	struct buf b = { 0 };
	struct occupant *o;
	struct room *r;
	size_t n, i;
	int k;
	unsigned long id;

	if ((!strcmp(what, "join") || !strcmp(what, "create")) && !strchr(where, '@') &&
	    bare(jid, where)) {
		if (RAND_bytes((uchar *)&id, sizeof id) != 1)
			return;
		snprintf(hallid, sizeof hallid, "hall%lx", id);
		snprintf(wish, sizeof wish, "%c%s", *what, jid);
		halls = 1;
		xmpp_stanza("<iq type='get' id='%s' to='%s'><query xmlns='" ITEMS
		    "'/></iq>", hallid, strchr(me, '@') + 1);
		return;
	}
	if (!bare(jid, where) || !strchr(jid, '@') ||
	    (*who && strcmp(what, "public") && (!bare(guest, who) || !strchr(guest, '@')))) {
		ui_note("", "that is not an address");
		return;
	}
	r = room(jid);
	if (!strcmp(what, "public")) {
		if (r && r->offered) {
			consent(r, who);
			return;
		}
		what = "join";
	}
	if (!strcmp(what, "join") || !strcmp(what, "create")) {
		if (r && ((*what == 'c' && *store_text(about("room", jid))) ||
		    (r->state != SHUT && r->state != OUT))) {
			ui_note(jid, "you already have this group");
		} else if ((r = addroom(jid))) {
			r->warned = r->offered = 0;
			if (!*store_text(about("room", jid)))
				put(about("open", jid), "");
			if (*what == 'j')
				enter(r);
			else
				knock(r, CREATING);
		}
		return;
	}
	if (!r) {
		ui_note(jid, "you are not in this group");
		return;
	}
	n = crowd(jid);
	if (!strcmp(what, "leave")) {
		if (r->state != SHUT)
			depart(r);
		forgetroom(r);
		ui_note(jid, "left");
	} else if (!strcmp(what, "members") && public(jid)) {
		for (n = 0, o = r->here; o; o = o->next)
			n++;
		snprintf(line, sizeof line, "%lu here, nobody is verified", (unsigned long)n);
		str(&b, line);
		for (o = r->here; o; o = o->next) {
			str(&b, o == r->here ? ": " : ", ");
			str(&b, o->nick);
		}
		ui_note(jid, (char *)b.p);
		wipe(&b);
	} else if (!strcmp(what, "members")) {
		for (i = 0; i <= n; i++) {
			for (k = 3; k; k--)
				if (inlist(store_text(about(level[k - 1], jid)),
				    i == n ? me : people[i]))
					break;
			snprintf(line, sizeof line, "%s %.*s", name[k], JID,
			    i == n ? me : people[i]);
			ui_note(jid, line);
		}
	} else if (*guest && !strcmp(what, "invite")) {
		for (i = 0; i < n && strcmp(people[i], guest); i++)
			;
		if (i < n || public(jid))
			invite(r, guest);
		else
			chore(r, "add", guest, "member");
	} else if (*guest && !strcmp(what, "remove")) {
		change(r, guest, "none");
		chore(r, "del", guest, "none");
	}
}

static void
overt(const char *from, const char *to, struct node *m, time_t stamp)
{
	struct node *body = node_get(m, "jabber:client body");
	struct node *gone = node_get(m, RETRACT " retract"),
	    *felt = node_get(m, REACT " reactions");
	const char *place = strcmp(to, me) ? to : from, *id = node_attr(m, "id"),
	    *was = node_attr(gone ? gone : felt ? felt : node_get(m, CORRECT " replace"), "id");
	char mid[40], line[NAME], shown[NAME + 8], old[NAME + 8] = "", *safe;
	int mine = !strcmp(from, me), agreed = *store_text(about("clear", from)) != 0,
	    near = mine || omemo_friend(from),
	    open = near && (keyless(place) || *store_text(about("clear", place)));

	if (near && *was && strlen(was) < NAME - 5 && !strpbrk(was, "\t\n\v"))
		snprintf(old, sizeof old, "open %s", was);
	if (gone || felt) {
		if (open && *old && gone)
			ui_gone(place, NULL, mine, old);
		else if (open && *old)
			feels(place, NULL, mine, old, felt);
		return;
	}
	if (!body || !*body->text)
		return;
	if (!strchr(from, '@')) {
		snprintf(line, sizeof line, "says: %s", body->text);
		ui_note(from, line);
		return;
	}
	if (strlen(id) >= NAME || strpbrk(id, "\t\n\v"))
		id = "";
	if (*id && near) {
		if (twice(place, id, body->text))
			return;
		save();
	}
	snprintf(shown, sizeof shown, "open %s", id);
	omemo_when = stamp;
	omemo_id = shown;
	omemo_fix = old;
	ui_message(place, NULL, 0, UI_OPEN | UI_UNVERIFIED |
	    (mine ? UI_MINE : 0), body->text);
	omemo_id = omemo_fix = "";
	if (mine || !agreed || !*id || !node_get(m, RECEIPTS " request"))
		return;
	label(mid, sizeof mid, 0);
	safe = xmpp_escape(id);
	xmpp_stanza("<message type='chat' to='%s' id='%s'><received xmlns='" RECEIPTS
	    "' id='%s'/><store xmlns='urn:xmpp:hints'/></message>", from, mid, safe);
	free(safe);
}

static int
awaited(const char *jid)
{
	struct letter *l;

	for (l = letters; l && strcmp(l->to, jid); l = l->next)
		;
	return l || *store_text(about("clear", jid));
}

void
omemo_handle(struct node *n)
{
	struct node *m = n, *c, *enc, *jmi;
	static char bounced[64];
	char from[JID + 1], to[JID + 1], id[JID + 1], why[128], line[NAME], *host;
	time_t stamp = 0;
	int k, best, old;
	struct sent *s;
	struct room *r = NULL, *g;

	if (!strcmp(n->name, "jabber:client presence")) {
		if (bare(from, node_attr(n, "from")) && (r = room(from)))
			present(r, n);
		return;
	}
	if (!strcmp(n->name, "jabber:client iq")) {
		if (!strcmp(node_attr(n, "type"), "result") ||
		    !strcmp(node_attr(n, "type"), "error"))
			answered(n);
		return;
	}
	if (strcmp(n->name, "jabber:client message"))
		return;
	if ((c = node_get(node_get(n, PUBSUB "#event event"), PUBSUB "#event items"))) {
		for (k = 0; k < KINDS; k++)
			if (!strcmp(node_attr(c, "node"), lists[k]) && c->child &&
			    bare(from, *node_attr(n, "from") ? node_attr(n, "from") : me) &&
			    (!strcmp(from, me) || *devices(k, from) || awaited(from))) {
				listed(k, from, c, 0);
				if (*store_text(about("pair", from)) || keyless(from))
					kick(from);
			}
		return;
	}
	if ((c = node_get(n, CARBONS " sent")) ||
	    (c = node_get(n, MAM " result")) ||
	    (c = node_get(n, CARBONS " received"))) {
		if (*node_attr(n, "from") &&
		    (!bare(from, node_attr(n, "from")) || (strcmp(from, me) &&
		    (!(r = room(from)) || strcmp(c->name, MAM " result")))))
			return;
		c = node_get(c, FORWARD " forwarded");
		if (!(m = node_get(c, "jabber:client message")))
			return;
		if ((c = node_get(c, DELAY)))
			stamp = when(node_attr(c, "stamp"));
	}
	if (bare(id, node_attr(m, "from")) && (g = room(id))) {
		if (m == n || g == r)
			heard(g, m, stamp, m != n);
		return;
	}
	if (r || !strcmp(node_attr(m, "type"), "groupchat") ||
	    !bare(from, *node_attr(m, "from") ? node_attr(m, "from") : me) ||
	    !bare(to, *node_attr(m, "to") ? node_attr(m, "to") : me) ||
	    (strcmp(from, me) && strcmp(to, me)))
		return;
	old = node_get(n, MAM " result") != NULL;
	for (jmi = m->child; jmi && strncmp(jmi->name, JMI, sizeof JMI - 1); jmi = jmi->next)
		;
	if (!strcmp(node_attr(m, "type"), "error")) {
		if (jmi && !old)
			call_failed(from, jmi);
		if (jmi || !strncmp(node_attr(m, "id"), "empty", 5) ||
		    !strcmp(node_attr(m, "id"), bounced))
			return;
		snprintf(bounced, sizeof bounced, "%s", node_attr(m, "id"));
		for (s = sent; s < sent + RECENT; s++)
			if (!strcmp(s->id, bounced) && !strcmp(s->to, from) &&
			    (s->state || walled(s, m)))
				return;
		omemo_refused(from, m, "a message did not arrive");
		return;
	}
	host = strchr(me, '@') + 1;
	for (c = m->child; c; c = c->next)
		if (caught && !strcmp(c->name, "urn:xmpp:sid:0 stanza-id") &&
		    bare(id, node_attr(c, "by")) && !strcmp(id, me))
			put("pq/last", node_attr(c, "id"));
	for (c = m->child; c; c = c->next)
		if (!stamp && !strcmp(c->name, DELAY) &&
		    (!strcmp(node_attr(c, "from"), host) ||
		    !strcmp(node_attr(c, "from"), me)))
			stamp = when(node_attr(c, "stamp"));
	if (jmi) {
		omemo_when = stamp;
		call_told(from, node_attr(m, "from"), jmi, stamp, old);
		return;
	}
	c = node_get(m, INVITE " x");
	if (bare(id, node_attr(c, "jid")) ||
	    (node_get(node_get(m, MUC "#user x"), MUC "#user invite") && bare(id, from))) {
		if (strcmp(from, me) && !room(id)) {
			for (k = 0; k < KINDS && !trusted(k, from); k++)
				;
			if (k < KINDS) {
				moment(why, sizeof why, stamp);
				put(about("since", id), why);
				save();
			}
			snprintf(line, sizeof line, "invites you to a group, to accept: "
			    "/join %s", id);
			ui_note(from, line);
		}
		return;
	}
	for (k = 0, best = KINDS; k < KINDS; k++)
		if ((enc = kid(m, k, "encrypted")) && (best == KINDS ||
		    (!meant(best, kid(m, best, "encrypted")) && meant(k, enc))))
			best = k;
	if (best < KINDS) {
		enc = kid(m, best, "encrypted");
		best == QUANTUM ? take(enc, from, to, stamp) :
		    takeclassic(best, enc, from, to, stamp);
		return;
	}
	overt(from, to, m, stamp);
	mark(OLD, from, node_attr(node_get(m, RECEIPTS " received"), "id"), DELIVERED);
	mark(OLD, from, node_attr(node_get(m, MARKERS " displayed"), "id"), SEEN);
}

static void
show(int k, const char *jid, const char *state, const char *print, const uchar *pin)
{
	char hex[129];

	if (readable(k, hex, print, pin))
		ui_key(jid, state, k, hex);
}

void
omemo_keys(const char *who)
{
	struct classic_bundle o;
	char jid[JID + 1], prefix[NAME], print[45];
	uchar ik[33] = { 5 };
	const char *s = NULL;
	const uchar *key;
	size_t n, i;
	int k;

	fingerprint(print, store_get("pq/ikpub", NULL));
	show(QUANTUM, me, "this device", print, store_get("pq/pqpub", NULL));
	for (k = TWO; k < KINDS; k++) {
		lib[k]->bundle(&o);
		memcpy(ik + 1, o.ik, 32);
		fingerprint(print, ik);
		show(k, me, "this device", print, NULL);
	}
	if (!bare(jid, who) || !strchr(jid, '@'))
		return;
	n = crowd(jid);
	for (i = 0; i < n * KINDS; i++) {
		snprintf(prefix, sizeof prefix, "%s/key/%s/", space[i % KINDS],
		    people[i / KINDS]);
		while ((s = store_next(prefix, s))) {
			key = store_get(s, NULL);
			show(i % KINDS, people[i / KINDS], *key == 'v' ? "verified" : "not verified",
			    s + strlen(prefix), key + 1);
		}
	}
	strcpy(wanted, route(jid) == WAIT ? jid : "");
}

static void
squeeze(char *out, size_t size, const char *s)
{
	size_t n = 0;

	for (; *s && n < size - 1; s++)
		if (*s != ' ')
			out[n++] = *s;
	out[n] = 0;
}

void
omemo_forget(const char *wanted)
{
	struct buf ids, xml;
	struct ask *a;
	char hex[129], given[129], print[45], key[NAME];
	const uchar *pin;
	const char *l;
	uint32_t id, gone = 0;
	int k, found;

	squeeze(given, sizeof given, wanted);
	for (k = 0; k < KINDS; k++)
		for (l = devices(k, me); *l; ) {
			l = device(l, &id);
			snprintf(print, sizeof print, "%s", store_text(path(k, "dev", me, id)));
			pin = store_get(keyname(k, me, print), NULL);
			if (id != self && *print && pin && readable(k, hex, print, pin + 1) &&
			    !strcasecmp(hex, given))
				gone = id;
		}
	if (!gone) {
		ui_note(me, "none of your other devices has these keys");
		return;
	}
	store_put(about("pair", me), "", 0);
	leaving = 0;
	for (k = 0; k < KINDS; k++) {
		ids = xml = (struct buf){ 0 };
		found = 0;
		for (l = devices(k, me); *l; ) {
			l = device(l, &id);
			if (id == gone) {
				found = 1;
				continue;
			}
			if (ids.len)
				str(&ids, " ");
			num(&ids, id);
			if (id != self) {
				str(&xml, "<device id='");
				num(&xml, id);
				str(&xml, "'/>");
			}
		}
		if (found) {
			drop(k, me, gone);
			if ((a = find(k, me, gone)))
				a->at = 0;
			snprintf(key, sizeof key, "%s/list/%s", space[k], me);
			store_put(key, ids.p, ids.len);
			enroll(k, (char *)xml.p, "forget");
			leaving++;
		}
		wipe(&ids);
		wipe(&xml);
	}
	save();
}

void
omemo_release(const char *who)
{
	struct letter *l;

	for (l = letters, turns++; l; l = l->next)
		if (!who || !strcmp(l->to, who)) {
			l->turn = turns;
			l->told = l->shut = l->late = 0;
			eager = 1;
		}
}

void
omemo_verify(const char *who, const char *wanted, int trust)
{
	char jid[JID + 1], prefix[NAME], print[129], given[129], found[NAME];
	uchar key[1 + PIN];
	const char *s = NULL;
	const void *p;
	size_t n = 0;
	int k, matched = 0;

	if (!bare(jid, who))
		return;
	squeeze(given, sizeof given, wanted);
	for (k = 0; k < KINDS; k++) {
		snprintf(prefix, sizeof prefix, "%s/key/%s/", space[k], jid);
		while ((s = store_next(prefix, s))) {
			p = store_get(s, &n);
			memcpy(key, p, n);
			if (!readable(k, print, s + strlen(prefix), key + 1) ||
			    strcasecmp(print, given))
				continue;
			*key = trust ? 'v' : 'u';
			snprintf(found, sizeof found, "%s", s);
			store_put(found, key, n);
			s = found;
			matched |= 1 << k;
		}
	}
	if (!matched) {
		ui_note(jid, "these keys do not match any known device");
		return;
	}
	harden(jid);
	if (!trust)
		store_put(about("pair", jid), "", 0);
	if (save())
		ui_note(jid, !trust ? "no longer verified" : !strcmp(jid, me) ?
		    "verified" : "verified, it gets your messages now. "
		    "they have to verify you too");
	if (trust)
		omemo_release(jid);
	for (k = 0; k < KINDS; k++)
		if (matched & 1 << k)
			ready(k, jid);
}

static void
linked(struct buf *b, int k, uint32_t id, const char *print, const uchar *pin)
{
	uchar ik[33];
	char hex[129], half[65];
	int i;

	if (!readable(k, hex, print, pin))
		return;
	str(b, strchr((char *)b->p, '?') ? ";" : "?");
	if (k == QUANTUM) {
		EVP_DecodeBlock(ik, (const uchar *)print, 44);
		for (i = 0; i < 32; i++)
			sprintf(half + 2 * i, "%02x", ik[i + 1]);
		str(b, "omemo-pq-sid-");
		num(b, id);
		str(b, "=");
		str(b, half);
		str(b, ";omemo-pq-hfp-");
	} else {
		str(b, "omemo-sid-");
	}
	num(b, id);
	str(b, "=");
	str(b, hex);
}

char *
omemo_link(void)
{
	static const int which[] = { OLD, QUANTUM };
	struct classic_bundle o;
	struct buf b = { 0 };
	uchar ik[33] = { 5 };
	char print[45], c[4];
	const char *s, *l;
	const uchar *key;
	uint32_t id;
	int i, k;

	str(&b, "xmpp:");
	for (s = me; *s; s++) {
		snprintf(c, sizeof c, strchr("%?;#&=", *s) ? "%%%02X" : "%c", *s);
		str(&b, c);
	}
	lib[OLD]->bundle(&o);
	memcpy(ik + 1, o.ik, 32);
	fingerprint(print, ik);
	linked(&b, OLD, self, print, NULL);
	fingerprint(print, store_get("pq/ikpub", NULL));
	linked(&b, QUANTUM, self, print, store_get("pq/pqpub", NULL));
	for (i = 0; i < 2; i++)
		for (k = which[i], l = devices(k, me); *l; ) {
			l = device(l, &id);
			if (id == self || !verified(k, me, id))
				continue;
			snprintf(print, sizeof print, "%s", store_text(path(k, "dev", me, id)));
			key = store_get(keyname(k, me, print), NULL);
			linked(&b, k, id, print, key + 1);
		}
	return (char *)b.p;
}

static int
wellformed(char *out, const char *s, const char *all)
{
	static const struct {
		const char *name;
		size_t len;
	} kinds[] = { { "omemo-sid-", 64 }, { "omemo-pq-hfp-", 128 } };
	char tag[32];
	size_t i, n, d;

	for (i = 0; i < 2; i++) {
		n = strlen(kinds[i].name);
		if (strncmp(s, kinds[i].name, n))
			continue;
		s += n;
		d = strspn(s, "0123456789");
		if (!d || d > 10 || s[d] != '=')
			return 0;
		snprintf(tag, sizeof tag, "sid-%.*s=", (int)d, s);
		s += d + 1;
		n = strspn(s, "0123456789abcdefABCDEF");
		if (!strstr(all, tag) || n != kinds[i].len || (s[n] && s[n] != ';'))
			return 0;
		for (d = 0; d < n; d++)
			out[d] = s[d] >= 'A' && s[d] <= 'F' ? s[d] + 32 : s[d];
		out[n] = 0;
		return 1;
	}
	return 0;
}

void
omemo_pair(const char *who, const char *keys)
{
	char jid[JID + 1], prefix[NAME], found[NAME], hex[129];
	struct buf b = { 0 };
	uchar key[1 + PIN];
	const char *s;
	const void *p;
	size_t n;
	int k, total = 0, hits = 0, was;

	if (!bare(jid, who) || !strchr(jid, '@') || room(jid))
		return;
	for (s = keys; *s; s += *s == ';') {
		if (total < TRIES && wellformed(hex, s, keys)) {
			str(&b, total++ ? " " : "");
			str(&b, hex);
		}
		s += strcspn(s, ";");
	}
	if (!total) {
		ui_note(jid, "clove found no keys in this link that it can check");
		return;
	}
	was = omemo_known(jid);
	put(about("pair", jid), (char *)b.p);
	wipe(&b);
	for (k = 0; k < KINDS; k++) {
		snprintf(prefix, sizeof prefix, "%s", keyname(k, jid, ""));
		for (s = NULL; (s = store_next(prefix, s)); ) {
			p = store_get(s, &n);
			memcpy(key, p, n);
			if (!readable(k, hex, s + strlen(prefix), key + 1) || !paired(jid, hex))
				continue;
			*key = 'v';
			hits++;
			snprintf(found, sizeof found, "%s", s);
			store_put(found, key, n);
			s = found;
		}
	}
	harden(jid);
	if (!save())
		return;
	ui_note(jid, hits ? !strcmp(jid, me) ? "verified with the link" : "verified with the "
	    "link. they have to verify you too" : "only devices with the keys from the link get verified, "
	    "clove looks them up now");
	if (!was && omemo_known(jid))
		ui_known(jid);
	omemo_release(jid);
	strcpy(wanted, route(jid) == WAIT ? jid : "");
}

int
omemo_clear(const char *who)
{
	return !room(who) && *store_text(about("clear", who));
}

void
omemo_plain(const char *who, int on)
{
	char jid[JID + 1], line[700];
	int gone;

	if (!bare(jid, who) || !strchr(jid, '@') || !strcmp(jid, me) || omemo_room(jid))
		return;
	gone = !strcmp(store_text(about("once/gone", jid)), "1");
	if (on == 1 && !keyless(jid) && !gone) {
		snprintf(line, sizeof line, "their app can encrypt. without it your server and "
		    "theirs can read everything you write here. if you want that anyway: "
		    "/plain %.400s yes", jid);
		ui_note(jid, line);
		return;
	}
	put(about("clear", jid), !on ? "" : keyless(jid) ? "1" : gone ? "2" : "3");
	if (!save())
		return;
	ui_plain(jid, on ? 2 : 0);
	ui_note(jid, on ? "not encrypted from here on, /plain off stops this" : "nothing goes out without encryption anymore");
	omemo_release(jid);
}

void
omemo_older(const char *who, int on)
{
	char jid[JID + 1];

	if (!bare(jid, who) || !strchr(jid, '@') || !strcmp(jid, me) || omemo_room(jid))
		return;
	if (on && strcmp(store_text(about("once/gone", jid)), "2")) {
		ui_note(jid, "clove uses the best encryption their app has already");
		return;
	}
	put(about("older", jid), on ? "1" : "");
	if (!save())
		return;
	ui_plain(jid, 0);
	ui_note(jid, on ? "the older omemo is used from here on, until their app has post-quantum "
	    "keys again. /older off stops this" : "the older omemo is not used anymore");
	omemo_release(jid);
}
