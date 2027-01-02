#ifndef JITTER_H
#define JITTER_H

#include <opus.h>
#include <stddef.h>
#include <stdint.h>

enum { JITTER_STEP = 960 };

void jitter_put(const unsigned char *p, size_t n, uint32_t at, uint32_t who);
void jitter_get(OpusDecoder *dec, opus_int16 *pcm);
void jitter_count(unsigned long *played, unsigned long *lost);

#endif
