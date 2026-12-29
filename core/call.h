#ifndef CALL_H
#define CALL_H

#include "xmpp.h"

void call_start(const char *who, const char *way);
void call_answer(void);
int call_sure(const char *typed);
void call_end(void);
void call_mic(void);
void call_sounds(void);
void call_heard(const char *from, unsigned long device, struct node *n);
int call_fd(void);
void call_tick(void);

#endif
