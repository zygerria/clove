#ifndef STORE_H
#define STORE_H

#include <stddef.h>

extern const char *store_error;

int store_open(const char *path, const char *pass);
int store_put(const char *key, const void *data, size_t len);
int store_save(void);
int store_shrink(void);
int store_passphrase(const char *pass);
int store_second(const char *pass);
int store_tripped(void);
int store_check(const char *pass);
int store_copy(const char *path, void (*trim)(void));
const char *store_next(const char *prefix, const char *after);
const void *store_get(const char *key, size_t *len);
const char *store_text(const char *key);
void store_close(void);

#endif
