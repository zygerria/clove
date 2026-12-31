#ifndef PICTURE_H
#define PICTURE_H

#include "xmpp.h"

enum { PICTURE = 300000 };

void ui_picture(const char *who, const char *image);
void ui_nick(const char *who, const char *nick);

void picture_ask(const char *who);
void picture_handle(struct node *n);
void picture_set(const unsigned char *image, size_t len);
void picture_nick(const char *nick);
void picture_card(const char *key, const char *value);
void picture_profile(const char *who);

#endif
