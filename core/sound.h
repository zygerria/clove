#ifndef SOUND_H
#define SOUND_H

#include <stddef.h>

int sound_list(char *out, size_t size);
void sound_tap(int out, const char *name);
void sound_play(int in, int slow);

#endif
