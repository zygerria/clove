#include <openssl/evp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "omemo.h"
#include "picture.h"

#define PUBSUB "http://jabber.org/protocol/pubsub"
#define DATA "urn:xmpp:avatar:data"
#define META "urn:xmpp:avatar:metadata"
#define NICK "http://jabber.org/protocol/nick"
#define OPEN "<publish-options><x xmlns='jabber:x:data' type='submit'>" \
	"<field var='FORM_TYPE' type='hidden'><value>" PUBSUB "#publish-options" \
	"</value></field><field var='pubsub#access_model'><value>open</value>" \
	"</field></x></publish-options>"

enum { ASKS = 16, HASH = 41 };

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
	if (!strcmp(hash, "nick"))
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
	if (!omemo_known(who))
		return;
	request(who, "nick");
	request(who, "");
}

static void
accept_image(const char *who, const char *hash, const char *text)
{
	size_t len = strlen(text), n = 0;
	char *s = malloc(len + 1), sum[HASH];
	unsigned char *raw = malloc(len + 1);
	int got;

	for (; s && *text; text++)
		if (!strchr(" \t\r\n", *text))
			s[n++] = *text;
	if (s && raw) {
		s[n] = 0;
		got = xmpp_unbase64(s, raw, PICTURE);
		if (got > 0 && digest(sum, raw, got) && !strcmp(sum, hash))
			ui_picture(who, s);
	}
	free(s);
	free(raw);
}

void
picture_handle(struct node *n)
{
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
	i = strtoul(id + 3, NULL, 10) % ASKS;
	if (!asks[i].number || asks[i].number != strtoul(id + 3, NULL, 10) ||
	    (*from ? strcmp(from, asks[i].who) : !omemo_mine(asks[i].who)))
		return;
	asks[i].number = 0;
	e = node_get(node_get(node_get(n, PUBSUB " pubsub"), PUBSUB " items"), PUBSUB " item");
	if (!ok || !e)
		return;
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
	for (e = e ? e->child : NULL; e; e = e->next) {
		type = node_attr(e, "type");
		hash = node_attr(e, "id");
		if (!strcmp(e->name, META " info") && !*node_attr(e, "url") &&
		    strtoul(node_attr(e, "bytes"), NULL, 10) <= PICTURE &&
		    strlen(hash) == HASH - 1 && strspn(hash, "0123456789abcdef") == HASH - 1 &&
		    (!strcmp(type, "image/png") || !strcmp(type, "image/jpeg") ||
		    !strcmp(type, "image/webp"))) {
			request(asks[i].who, hash);
			return;
		}
	}
}

void
picture_set(const unsigned char *image, size_t len)
{
	char hash[HASH], *s;

	if (!len) {
		xmpp_stanza("<iq type='set' id='picset'><pubsub xmlns='" PUBSUB "'>"
		    "<publish node='" META "'><item><metadata xmlns='" META "'/></item>"
		    "</publish></pubsub></iq>");
		return;
	}
	if (len > PICTURE || !digest(hash, image, len) || !(s = malloc(len / 3 * 4 + 5)))
		return;
	EVP_EncodeBlock((unsigned char *)s, image, len);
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

	xmpp_stanza("<iq type='set' id='picname'><pubsub xmlns='" PUBSUB "'>"
	    "<publish node='" NICK "'><item id='current'><nick xmlns='" NICK "'>%s</nick>"
	    "</item></publish>" OPEN "</pubsub></iq>", s);
	free(s);
}
