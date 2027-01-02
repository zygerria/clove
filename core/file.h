#ifndef FILE_H
#define FILE_H

#include "xmpp.h"

void file_send(const char *to, const char *path);
int file_voice(const char *to, int fd, const char *name);
int file_busy(void);
int file_done(void);
int file_get(const char *link);
void ui_file(const char *path);
int file_preview(const char *to, const char *text);
int file_link(const char *text);
void file_name(char *out, size_t size, const char *link);
void file_handle(struct node *n);
void file_again(void);
int file_fd(void);
void file_tick(void);
void file_stop(void);

#endif
