#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "jingle.h"

#define RTP "urn:xmpp:jingle:apps:rtp:1"
#define ICE "urn:xmpp:jingle:transports:ice-udp:1"
#define DTLS "urn:xmpp:jingle:apps:dtls:0"
#define GROUP "urn:xmpp:jingle:apps:grouping:0"
#define VERIFIED "http://gultsch.de/xmpp/drafts/omemo/dlts-srtp-verification"
#define SERVICES "urn:xmpp:extdisco:2"
#define STORE "<store xmlns='urn:xmpp:hints'/>"

static unsigned long asked;
static char server[256];

static int
only(const char *s, const char *set, size_t size)
{
	size_t n = strlen(s);

	return n && n < size && !s[strspn(s, set)];
}

#define LETTERS "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"

int
jingle_id(const char *s)
{
	return only(s, LETTERS "-_.:+/=~", JINGLE_ID);
}

void
jingle_say(const char *to, const char *what, const char *id, const char *why,
    unsigned long device)
{
	char *safe = xmpp_escape(to), more[300] = "";
	int asks = !strcmp(what, "propose");

	if (asks)
		strcpy(more, "<description xmlns='" RTP "' media='audio'/>");
	else if (why)
		snprintf(more, sizeof more, "<reason xmlns='" JINGLE "'><%s/></reason>%s",
		    why, !strcmp(why, "expired") ? "<tie-break/>" : "");
	else if (device)
		snprintf(more, sizeof more, "<device xmlns='" VERIFIED "' id='%lu'/>", device);
	xmpp_stanza("<message type='chat' to='%s' id='%s-%s'><%s xmlns='" PROPOSE "' id='%s'>%s"
	    "</%s>%s" STORE "</message>", safe, what, id, what, id, more, what,
	    asks ? "<request xmlns='urn:xmpp:receipts'/>" : "");
	free(safe);
}

int
jingle_voice(struct node *propose, int *video)
{
	struct node *c;
	int voice = 0;

	*video = 0;
	for (c = propose->child; c; c = c->next)
		if (!strcmp(c->name, RTP " description")) {
			voice |= !strcmp(node_attr(c, "media"), "audio");
			*video |= !strcmp(node_attr(c, "media"), "video");
		}
	return voice;
}

void
jingle_offer(const char *to, const char *id, int answer, const struct offer *o,
    const char *locked)
{
	char *safe = xmpp_escape(to), *me = xmpp_escape(xmpp_jid), *part = xmpp_escape(o->part),
	    group[700] = "", *port, at[32];

	snprintf(at, sizeof at, "%s", o->way[0].at);
	port = strchr(at, ':');
	if (port)
		*port++ = 0;
	if (o->grouped)
		snprintf(group, sizeof group, "<group xmlns='" GROUP "' semantics='BUNDLE'>"
		    "<content name='%s'/></group>", part);
	xmpp_stanza("<iq type='set' to='%s' id='call-%s'><jingle xmlns='" JINGLE "' "
	    "action='session-%s' sid='%s' %s='%s'>%s<content creator='initiator' name='%s' "
	    "senders='both'><description xmlns='" RTP "' media='audio'><rtcp-mux/>"
	    "<payload-type id='%d' name='opus' clockrate='48000' channels='2'>"
	    "<parameter name='minptime' value='10'/><parameter name='useinbandfec' value='1'/>"
	    "</payload-type><source xmlns='urn:xmpp:jingle:apps:rtp:ssma:0' ssrc='%lu'>"
	    "<parameter name='cname' value='%s'/></source></description>"
	    "<transport xmlns='" ICE "' ufrag='%s' pwd='%s'>"
	    "<fingerprint xmlns='%s' hash='sha-256' setup='%s'>%s</fingerprint>"
	    "<candidate component='1' foundation='1' generation='0' id='1' network='0' ip='%s' "
	    "port='%s' priority='%lu' protocol='udp' type='%s' rel-addr='0.0.0.0' "
	    "rel-port='0'/></transport></content></jingle></iq>", safe, id,
	    answer ? "accept" : "initiate", id, answer ? "responder" : "initiator", me, group,
	    part, o->kind, o->voice, o->name, o->name, o->pass, locked ? VERIFIED : DTLS,
	    o->setup, locked ? locked : o->print, at, port ? port : "", o->way[0].rank,
	    o->way[0].rank >> 24 ? "srflx" : "relay");
	free(safe);
	free(me);
	free(part);
}

static unsigned long
number(const char *s, unsigned long most)
{
	unsigned long n = only(s, "0123456789", 11) ? strtoul(s, NULL, 10) : 0;

	return n <= most ? n : 0;
}

static int
find(struct node *t, struct offer *o)
{
	struct node *c;
	const char *ip;
	unsigned long port, rank;

	for (c = t ? t->child : NULL; c && o->ways < JINGLE_WAYS; c = c->next) {
		if (strcmp(c->name, ICE " candidate"))
			continue;
		ip = node_attr(c, "ip");
		port = number(node_attr(c, "port"), 65535);
		rank = number(node_attr(c, "priority"), 0x7fffffff);
		if (!only(ip, "0123456789.", 16) || !port || !rank ||
		    strcasecmp(node_attr(c, "protocol"), "udp") ||
		    strcmp(node_attr(c, "component"), "1"))
			continue;
		snprintf(o->way[o->ways].at, sizeof o->way[0].at, "%s:%lu", ip, port);
		o->way[o->ways++].rank = rank;
	}
	return o->ways;
}

int
jingle_ways(struct node *j, struct offer *o)
{
	o->ways = 0;
	return find(node_get(node_get(j, JINGLE " content"), ICE " transport"), o);
}

int
jingle_read(struct node *j, struct offer *o, struct node **locked)
{
	struct node *c, *d = NULL, *t, *f, *print = NULL;
	unsigned long id;
	const char *setup;

	memset(o, 0, sizeof *o);
	*locked = NULL;
	o->kind = -1;
	for (c = j->child; c; c = c->next)
		if (!strcmp(c->name, JINGLE " content") && (d = node_get(c, RTP " description")) &&
		    !strcmp(node_attr(d, "media"), "audio"))
			break;
	if (!c || strlen(node_attr(c, "name")) >= sizeof o->part || !*node_attr(c, "name"))
		return 0;
	strcpy(o->part, node_attr(c, "name"));
	t = node_get(c, ICE " transport");
	for (c = d->child; c && o->kind < 0; c = c->next) {
		id = number(node_attr(c, "id"), 127);
		if (!strcmp(c->name, RTP " payload-type") && id && (id < 64 || id > 95) &&
		    !strcasecmp(node_attr(c, "name"), "opus") &&
		    !strcmp(node_attr(c, "clockrate"), "48000"))
			o->kind = id;
	}
	if (!t || o->kind < 0 ||
	    !only(node_attr(t, "ufrag"), LETTERS "+/=-_", sizeof o->name) ||
	    !only(node_attr(t, "pwd"), LETTERS "+/=-_", sizeof o->pass))
		return 0;
	strcpy(o->name, node_attr(t, "ufrag"));
	strcpy(o->pass, node_attr(t, "pwd"));
	for (f = t->child; f; f = f->next)
		if ((!strcmp(f->name, DTLS " fingerprint") ||
		    !strcmp(f->name, VERIFIED " fingerprint")) &&
		    !strcasecmp(node_attr(f, "hash"), "sha-256")) {
			if (print)
				return 0;
			print = f;
		}
	setup = node_attr(print, "setup");
	if (!print || (strcmp(setup, "active") && strcmp(setup, "passive") &&
	    strcmp(setup, "actpass")))
		return 0;
	strcpy(o->setup, setup);
	if (!strcmp(print->name, VERIFIED " fingerprint")) {
		for (c = print->child; c; c = c->next)
			if (!strcmp(c->name, "eu.siacs.conversations.axolotl encrypted")) {
				if (*locked)
					return 0;
				*locked = c;
			}
		if (!*locked)
			return 0;
	} else if (!only(print->text, "0123456789abcdefABCDEF:", sizeof o->print)) {
		return 0;
	} else {
		strcpy(o->print, print->text);
	}
	c = node_get(j, GROUP " group");
	o->grouped = c && !strcmp(node_attr(c, "semantics"), "BUNDLE");
	(void)find(t, o);
	return 1;
}

void
jingle_end(const char *to, const char *id, const char *why)
{
	char *safe = xmpp_escape(to);

	xmpp_stanza("<iq type='set' to='%s' id='end-%s'><jingle xmlns='" JINGLE "' "
	    "action='session-terminate' sid='%s'><reason><%s/></reason></jingle></iq>", safe,
	    id, id, why);
	free(safe);
}

void
jingle_refuse(const char *to, const char *id, struct node *j)
{
	struct node *c;
	char *safe = xmpp_escape(to), *name;

	for (c = j->child; c; c = c->next) {
		if (strcmp(c->name, JINGLE " content"))
			continue;
		name = xmpp_escape(node_attr(c, "name"));
		xmpp_stanza("<iq type='set' to='%s' id='no-%s'><jingle xmlns='" JINGLE "' "
		    "action='content-reject' sid='%s'><content creator='%s' name='%s'/>"
		    "<reason><unsupported-applications/></reason></jingle></iq>", safe, id, id,
		    strcmp(node_attr(c, "creator"), "responder") ? "initiator" : "responder",
		    name);
		free(name);
	}
	free(safe);
}

void
jingle_ack(struct node *iq)
{
	char *to = xmpp_escape(node_attr(iq, "from")), *id = xmpp_escape(node_attr(iq, "id"));

	xmpp_stanza("<iq type='result' to='%s' id='%s'/>", to, id);
	free(to);
	free(id);
}

void
jingle_ask(const char *domain)
{
	char *safe = xmpp_escape(domain);

	snprintf(server, sizeof server, "%s", domain);
	xmpp_stanza("<iq type='get' to='%s' id='relay%lu'><services xmlns='" SERVICES "' "
	    "type='turn'/></iq>", safe, ++asked);
	free(safe);
}

static int
fits(char *to, size_t size, const char *s)
{
	if (!*s || strlen(s) >= size || strpbrk(s, " \t\r\n"))
		return 0;
	strcpy(to, s);
	return 1;
}

int
jingle_answer(struct node *iq, struct relay *r)
{
	struct node *s;
	const char *port, *over;
	char id[40];

	snprintf(id, sizeof id, "relay%lu", asked);
	if (!asked || strcmp(node_attr(iq, "id"), id) ||
	    strcmp(node_attr(iq, "from"), server) || (strcmp(node_attr(iq, "type"), "result") &&
	    strcmp(node_attr(iq, "type"), "error")))
		return -1;
	s = node_get(iq, SERVICES " services");
	for (s = s ? s->child : NULL; s; s = s->next) {
		port = node_attr(s, "port");
		over = node_attr(s, "transport");
		if (!strcmp(s->name, SERVICES " service") &&
		    !strcmp(node_attr(s, "type"), "turn") && (!*over || !strcmp(over, "udp")) &&
		    fits(r->host, sizeof r->host, node_attr(s, "host")) &&
		    fits(r->user, sizeof r->user, node_attr(s, "username")) &&
		    fits(r->pass, sizeof r->pass, node_attr(s, "password")) &&
		    (!*port || number(port, 65535))) {
			strcpy(r->port, *port ? port : "3478");
			return 1;
		}
	}
	return 0;
}
