#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "omemo.h"
#include "picture.h"
#include "store.h"

#define PUBSUB "http://jabber.org/protocol/pubsub"
#define DATA "urn:xmpp:avatar:data"
#define META "urn:xmpp:avatar:metadata"
#define NICK "http://jabber.org/protocol/nick"
#define CARD "vcard-temp"
#define SEEN(type) "<x xmlns='jabber:x:data' type='submit'>" \
	"<field var='FORM_TYPE' type='hidden'><value>" PUBSUB type "</value></field>" \
	"<field var='pubsub#access_model'><value>open</value></field></x>"
#define OPEN "<publish-options>" SEEN("#publish-options") "</publish-options>"

enum { ASKS = 64, HASH = 41, FIELDS = 4, LINE = 300 };

static const struct {
	const char *key, *tag, *name;
} fields[FIELDS] = { { "nick", CARD " NICKNAME", "name" },
	{ "fullname", CARD " FN", "full name" }, { "website", CARD " URL", "website" },
	{ "email", CARD " EMAIL", "email" } };
static char *wanted[FIELDS];
static int asking;

static struct {
	unsigned long number;
	char who[1024], hash[HASH];
} asks[ASKS];
static unsigned long count;

static int
digest(char *out, const unsigned char *p, size_t len)
{
	unsigned char md[EVP_MAX_MD_SIZE];
	unsigned int i, n;

	if (!EVP_Digest(p, len, md, &n, EVP_sha1(), NULL))
		return 0;
	for (i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", md[i]);
	return 1;
}

static void
request(const char *who, const char *hash)
{
	int i = ++count % ASKS;
	char *to;

	if (strlen(who) >= sizeof asks[i].who)
		return;
	asks[i].number = count;
	strcpy(asks[i].who, who);
	strcpy(asks[i].hash, hash);
	to = xmpp_escape(who);
	if (!strcmp(hash, "card") || !strcmp(hash, "photo"))
		xmpp_stanza("<iq type='get' id='pic%lu' to='%s'><vCard xmlns='" CARD "'/></iq>",
		    count, to);
	else if (!strcmp(hash, "nick"))
		xmpp_stanza("<iq type='get' id='pic%lu' to='%s'><pubsub xmlns='" PUBSUB "'>"
		    "<items node='" NICK "' max_items='1'/></pubsub></iq>", count, to);
	else
		xmpp_stanza("<iq type='get' id='pic%lu' to='%s'><pubsub xmlns='" PUBSUB "'>"
		    "<items node='%s'%s%s%s</pubsub></iq>", count, to, *hash ? DATA : META,
		    *hash ? "><item id='" : " max_items='1'/>", hash, *hash ? "'/></items>" : "");
	free(to);
}

void
picture_ask(const char *who)
{
	if (!omemo_friend(who))
		return;
	if (omemo_known(who))
		request(who, "nick");
	request(who, "");
}

static int
saved(char *key, size_t size, const char *who)
{
	return snprintf(key, size, "face/%s", who) < (int)size;
}

static void
keep(const char *who, const char *text)
{
	char key[256];

	if (saved(key, sizeof key, who) && strcmp(store_text(key), text) &&
	    (!store_put(key, text, strlen(text)) || !store_save()))
		ui_note("", store_error);
}

static void
accept_image(const char *who, const char *hash, const char *text)
{
	size_t len = strlen(text), n = 0;
	char *all = malloc(len + HASH + 1), *s = all ? all + HASH : NULL, sum[HASH];
	unsigned char *raw = malloc(len + 1);
	int got;

	for (; s && *text; text++)
		if (!strchr(" \t\r\n", *text))
			s[n++] = *text;
	if (s && raw) {
		s[n] = 0;
		got = xmpp_unbase64(s, raw, PICTURE);
		if (got > 0 && digest(sum, raw, got) && (!*hash || !strcmp(sum, hash))) {
			memcpy(all, sum, HASH - 1);
			s[-1] = ' ';
			keep(who, all);
			ui_picture(who, s);
		}
	}
	free(all);
	free(raw);
}

static void
gone(const char *who)
{
	keep(who, "");
	ui_picture(who, "");
}

static void
copy(FILE *f, struct node *n)
{
	const char *tag = strchr(n->name, ' ');
	char *s;
	size_t i;

	if (!tag++ || strncmp(n->name, CARD " ", strlen(CARD) + 1))
		return;
	fprintf(f, "<%s", tag);
	for (i = 0; n->attr[i]; i += 2)
		if (!strchr(n->attr[i], ' ')) {
			s = xmpp_escape(n->attr[i + 1]);
			fprintf(f, " %s='%s'", n->attr[i], s);
			free(s);
		}
	putc('>', f);
	if (n->child) {
		for (n = n->child; n; n = n->next)
			copy(f, n);
	} else if (n->text) {
		s = xmpp_escape(n->text);
		fputs(s, f);
		free(s);
	}
	fprintf(f, "</%s>", tag);
}

static void
merge(struct node *card)
{
	struct node *c;
	char *out = NULL, *s;
	size_t len, i;
	FILE *f = open_memstream(&out, &len);
	int own = 0;

	if (!f) {
		ui_note("", "no memory for your profile, it is not changed");
		return;
	}
	for (c = card ? card->child : NULL; c; c = c->next) {
		for (i = 0; i < FIELDS && (!wanted[i] || strcmp(c->name, fields[i].tag)); i++)
			;
		if (i == FIELDS)
			copy(f, c);
	}
	for (i = 0; i < FIELDS; i++) {
		if (wanted[i] && *wanted[i]) {
			s = xmpp_escape(wanted[i]);
			fprintf(f, i == 3 ? "<EMAIL><INTERNET/><PREF/><USERID>%s</USERID></EMAIL>" :
			    "<%s>%s</%s>", i == 3 ? s : strchr(fields[i].tag, ' ') + 1, s,
			    strchr(fields[i].tag, ' ') + 1);
			free(s);
		}
		own |= i && wanted[i];
		free(wanted[i]);
		wanted[i] = NULL;
	}
	len = !ferror(f);
	if (!fclose(f) && len)
		xmpp_stanza("<iq type='set' id='%s'><vCard xmlns='" CARD "'>%s</vCard></iq>",
		    own ? "piccard" : "piccardname", out);
	else
		ui_note("", "no memory for your profile, it is not changed");
	free(out);
}

static void
profile(const char *who, struct node *card)
{
	struct node *c;
	char line[LINE + 32];
	size_t i;
	int any = 0;

	for (i = 0; i < FIELDS; i++) {
		c = node_get(card, fields[i].tag);
		if (i == 3 && node_get(c, CARD " USERID"))
			c = node_get(c, CARD " USERID");
		if (!c || !c->text || !*c->text)
			continue;
		any = 1;
		snprintf(line, sizeof line, "%s: %.*s", fields[i].name, LINE, c->text);
		ui_note(omemo_mine(who) ? "" : who, line);
	}
	if (!any)
		ui_note(omemo_mine(who) ? "" : who, omemo_mine(who) ?
		    "your profile is empty, /settings fills it" : "no profile, or it is empty");
}

void
picture_handle(struct node *n)
{
	char key[256];
	const char *id = node_attr(n, "id"), *from = node_attr(n, "from"), *type, *hash;
	int ok = !strcmp(node_attr(n, "type"), "result"), i;
	struct node *e;

	if (strcmp(n->name, "jabber:client iq") || strncmp(id, "pic", 3) ||
	    (!ok && strcmp(node_attr(n, "type"), "error")))
		return;
	if (!strcmp(id, "picset") || !strcmp(id, "picname")) {
		i = id[3] == 's';
		if (!*from || omemo_mine(from))
			ui_note("", ok ? i ? "your picture is changed" : "your name is changed" :
			    i ? "the server refused your picture" : "the server refused your name");
		return;
	}
	if (!strcmp(id, "picmine") || !strncmp(id, "piccard", 7)) {
		if (*from && !omemo_mine(from))
			return;
		if (id[3] == 'c') {
			if (!ok || !id[7])
				ui_note("", ok ? "your profile is changed" :
				    "the server refused your profile");
			return;
		}
		if (!asking)
			return;
		asking = 0;
		if (ok || node_get(node_get(n, "jabber:client error"),
		    "urn:ietf:params:xml:ns:xmpp-stanzas item-not-found")) {
			merge(node_get(n, CARD " vCard"));
			return;
		}
		for (i = 0; i < FIELDS; i++) {
			free(wanted[i]);
			wanted[i] = NULL;
		}
		ui_note("", "could not read your profile from the server, so it is not changed. "
		    "try again later");
		return;
	}
	i = strtoul(id + 3, NULL, 10) % ASKS;
	if (!asks[i].number || asks[i].number != strtoul(id + 3, NULL, 10) ||
	    (*from ? strcmp(from, asks[i].who) : !omemo_mine(asks[i].who)))
		return;
	asks[i].number = 0;
	if (!strcmp(asks[i].hash, "card")) {
		profile(asks[i].who, node_get(n, CARD " vCard"));
		return;
	}
	if (!strcmp(asks[i].hash, "photo")) {
		if (!ok || !(e = node_get(n, CARD " vCard")))
			return;
		if ((e = node_get(node_get(e, CARD " PHOTO"), CARD " BINVAL")))
			accept_image(asks[i].who, "", e->text);
		else
			gone(asks[i].who);
		return;
	}
	e = node_get(node_get(node_get(n, PUBSUB " pubsub"), PUBSUB " items"), PUBSUB " item");
	if (!ok || !e) {
		if (!*asks[i].hash)
			request(asks[i].who, "photo");
		return;
	}
	if (!strcmp(asks[i].hash, "nick")) {
		if ((e = node_get(e, NICK " nick")))
			ui_nick(asks[i].who, e->text);
		return;
	}
	if (*asks[i].hash) {
		if ((e = node_get(e, DATA " data")))
			accept_image(asks[i].who, asks[i].hash, e->text);
		return;
	}
	e = node_get(e, META " metadata");
	if (e && !e->child) {
		gone(asks[i].who);
		return;
	}
	for (e = e ? e->child : NULL; e; e = e->next) {
		type = node_attr(e, "type");
		hash = node_attr(e, "id");
		if (!strcmp(e->name, META " info") && !*node_attr(e, "url") &&
		    strtoul(node_attr(e, "bytes"), NULL, 10) <= PICTURE &&
		    strlen(hash) == HASH - 1 && strspn(hash, "0123456789abcdef") == HASH - 1 &&
		    (!strcmp(type, "image/png") || !strcmp(type, "image/jpeg") ||
		    !strcmp(type, "image/webp"))) {
			if (!saved(key, sizeof key, asks[i].who) ||
			    strncmp(store_text(key), hash, HASH - 1))
				request(asks[i].who, hash);
			return;
		}
	}
}

static void
unlock(const char *node)
{
	xmpp_stanza("<iq type='set' id='picopen'><pubsub xmlns='" PUBSUB "#owner'>"
	    "<configure node='%s'>" SEEN("#node_config") "</configure></pubsub></iq>", node);
}

void
picture_set(const unsigned char *image, size_t len)
{
	char hash[HASH], *s;

	if (!len) {
		unlock(META);
		xmpp_stanza("<iq type='set' id='picset'><pubsub xmlns='" PUBSUB "'>"
		    "<publish node='" META "'><item><metadata xmlns='" META "'/></item>"
		    "</publish>" OPEN "</pubsub></iq>");
		return;
	}
	if (len > PICTURE || !digest(hash, image, len) || !(s = malloc(len / 3 * 4 + 5)))
		return;
	EVP_EncodeBlock((unsigned char *)s, image, len);
	unlock(DATA);
	unlock(META);
	xmpp_stanza("<iq type='set' id='picdata'><pubsub xmlns='" PUBSUB "'>"
	    "<publish node='" DATA "'><item id='%s'><data xmlns='" DATA "'>%s</data>"
	    "</item></publish>" OPEN "</pubsub></iq>", hash, s);
	xmpp_stanza("<iq type='set' id='picset'><pubsub xmlns='" PUBSUB "'>"
	    "<publish node='" META "'><item id='%s'><metadata xmlns='" META "'>"
	    "<info bytes='%lu' id='%s' type='image/png'/></metadata></item></publish>"
	    OPEN "</pubsub></iq>", hash, (unsigned long)len, hash);
	free(s);
}

void
picture_nick(const char *nick)
{
	char *s = xmpp_escape(nick);

	unlock(NICK);
	xmpp_stanza("<iq type='set' id='picname'><pubsub xmlns='" PUBSUB "'>"
	    "<publish node='" NICK "'><item id='current'><nick xmlns='" NICK "'>%s</nick>"
	    "</item></publish>" OPEN "</pubsub></iq>", s);
	free(s);
}

void
picture_card(const char *key, const char *value)
{
	size_t i;

	for (i = 0; i < FIELDS && strcmp(fields[i].key, key); i++)
		;
	if (i == FIELDS)
		return;
	free(wanted[i]);
	if (!(wanted[i] = strdup(value))) {
		ui_note("", "no memory for your profile, it is not changed");
		return;
	}
	asking = 1;
	xmpp_stanza("<iq type='get' id='picmine'><vCard xmlns='" CARD "'/></iq>");
}

void
picture_profile(const char *who)
{
	request(who, "card");
}
