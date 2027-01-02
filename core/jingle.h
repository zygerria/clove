#ifndef JINGLE_H
#define JINGLE_H

#include "xmpp.h"

#define JINGLE "urn:xmpp:jingle:1"
#define JINGLE_DEVICE "http://gultsch.de/xmpp/drafts/omemo/dlts-srtp-verification device"
#define PROPOSE "urn:xmpp:jingle-message:0"

enum { JINGLE_ID = 100, JINGLE_WAYS = 24 };

struct offer {
	char name[260], pass[260], setup[12], print[100], part[80];
	struct {
		char at[32];
		unsigned long rank;
	} way[JINGLE_WAYS];
	int ways, kind, grouped;
	unsigned long voice;
};

struct relay {
	char host[256], port[8], user[520], pass[520];
};

int jingle_id(const char *s);
void jingle_say(const char *to, const char *what, const char *id, const char *why,
    unsigned long device);
int jingle_voice(struct node *propose, int *video);
void jingle_offer(const char *to, const char *id, int answer, const struct offer *o,
    const char *locked);
int jingle_read(struct node *j, struct offer *o, struct node **locked);
int jingle_ways(struct node *j, struct offer *o);
void jingle_end(const char *to, const char *id, const char *why);
void jingle_refuse(const char *to, const char *id, struct node *j);
void jingle_ack(struct node *iq);
void jingle_ask(const char *domain);
int jingle_answer(struct node *iq, struct relay *r);

#endif
