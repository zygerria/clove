#ifndef CALL_H
#define CALL_H

#include <time.h>

#include "xmpp.h"

void call_start(const char *who, const char *way);
void call_answer(const char *how);
int call_sure(const char *typed);
void call_end(void);
void call_mic(void);
void call_voice(void);
void call_sounds(void);
void call_heard(const char *from, unsigned long device, struct node *n);
void call_told(const char *from, const char *full, struct node *c, time_t stamp, int old);
void call_failed(const char *from, struct node *c);
int call_iq(struct node *n);
const char *call_live(int *direct);
const char *call_screenless(void);
int call_send(const char *what, const char *more);
void hex(char *out, const unsigned char *in, size_t n);
int unhex(unsigned char *out, const char *s, size_t n);
int call_fd(void);
void call_tick(void);

#endif
