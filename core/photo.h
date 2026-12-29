#ifndef PHOTO_H
#define PHOTO_H

#include <stddef.h>

enum { PHOTO_BROKEN = -1, PHOTO_NONE, PHOTO_CLEAN, PHOTO_HIDDEN, PHOTO_ROOM = 64 };

int photo_clean(const unsigned char *in, size_t n, unsigned char *out, size_t *len);

#endif
