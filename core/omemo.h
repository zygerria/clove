#ifndef OMEMO_H
#define OMEMO_H

#include <time.h>

#include "xmpp.h"

enum { UI_MINE = 1, UI_UNVERIFIED = 2, UI_CLASSIC = 4, UI_OLD = 8,
	UI_EDITED = 16, UI_OPEN = 32, UI_NAMED = 64, UI_PINNED = 128 };

void ui_message(const char *chat, const char *who, unsigned long number,
    int flags, const char *text);
void ui_waiting(const char *chat, unsigned long box, const char *text);
void ui_known(const char *chat);
void ui_plain(const char *chat, int state);
void ui_held(const char *chat, unsigned long box);
void ui_state(const char *chat, unsigned long number, const char *state);
void ui_key(const char *chat, const char *state, int classic, const char *print);
void ui_note(const char *chat, const char *text);
void ui_group(const char *chat, int open);
void ui_call(const char *chat, const char *what, int way, long seconds, int mic, int voice,
    int you, int them, int lost);
void ui_share(const char *chat, const char *state, const char *what, const char *hear, const int *numbers);
void ui_sound(const char *kind, const char *name, const char *about);
void ui_timer(const char *chat, const char *who, unsigned long seconds);
void ui_react(const char *chat, const char *who, int mine, const char *id,
    const char *text);
void ui_gone(const char *chat, const char *who, int mine, const char *id);

extern time_t omemo_when;
extern unsigned long omemo_box;
extern const char *omemo_id, *omemo_fix;
extern unsigned long omemo_timer;

int omemo_open(const char *jid);
void omemo_start(void);
void omemo_awake(void);
int omemo_send(const char *to, const char *text);
void omemo_drop(const char *to, unsigned long box);
void omemo_refused(const char *who, struct node *n, const char *what);
void omemo_handle(struct node *n);
int omemo_signal(const char *to, const char *extra);
int omemo_caller(const char *who, int fetch);
int omemo_checked(const char *who, unsigned long device);
char *omemo_wrap(const char *who, unsigned long device, const char *what);
int omemo_unwrap(const char *who, struct node *enc, char *out, size_t size, unsigned long *device);
int omemo_voices(void);
unsigned long omemo_device(void);
int omemo_known(const char *who);
int omemo_friend(const char *who);
int omemo_quantum(const char *to);
int omemo_mine(const char *who);
int omemo_room(const char *who);
void omemo_tick(void);
int omemo_waiting(void);
char *omemo_presence(void);
int omemo_disco(struct node *n);
void omemo_keys(const char *who);
void omemo_verify(const char *who, const char *print, int trust);
char *omemo_link(void);
void omemo_pair(const char *who, const char *keys);
int omemo_clear(const char *who);
void omemo_plain(const char *who, int on);
void omemo_older(const char *who, int on);
void omemo_release(const char *who);
void omemo_forget(const char *print);
void omemo_seen(const char *who);
void omemo_group(const char *what, const char *where, const char *who);

#endif
