#ifndef SHARE_H
#define SHARE_H

#include "xmpp.h"

int share_on(void);
int share_ready(void);
int share_windows(char *out, size_t size);
void share_offer(const char *what, const char *name, const char *sound);
void share_set(const char *what);
void share_watch(void);
void share_stop(const char *why);
void share_ended(void);
void share_heard(const char *from, const char *what, struct node *n);
int share_fd(void);
void share_tick(void);

#endif
