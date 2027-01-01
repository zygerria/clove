#ifndef SCREEN_H
#define SCREEN_H

#include <stddef.h>

extern int screen_on, screen_locked, screen_form;

int screen_open(void);
void screen_close(void);
void screen_page(const char *title, int rows, const char *hint);
void screen_field(const char *label);
void screen_back(int n);
int screen_puzzle(const void *raw, size_t len, const char *url);
void screen_note(const char *text, int bad);
void screen_pick(const char *name, int row, int on);
void screen_text(const char *text);
int screen_self(char *path, size_t size);
void screen_start(void);
void screen_stop(void);
void screen_lock(void);
void screen_unlock(void);
void screen_ask(const char *why);
void screen_typed(int n);
void screen_bell(void);
int screen_pixels(unsigned char *out, size_t len);
void screen_show(const char *where);
void screen_face(const char *where);
int screen_seal(void);
int screen_read(const char *run, const char *arg, char *out, size_t size);
int screen_run(const char *run, const char *arg, const char *input);

#endif
