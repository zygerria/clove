#include <errno.h>
#include <fcntl.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "store.h"

enum { MAGIC = 8, SALT = 16, SECOND = 32, NONCE = 12, KEY = 32, TAG = 16,
	FRONT = MAGIC + SALT + SECOND, HEAD = FRONT + NONCE + KEY + TAG, MAXRECORD = 1 << 24,
	COMPACT = 1 << 22, SLOTS = 1 << 14 };

struct entry {
	struct entry *next, *before, *same;
	size_t len;
	char *key;
	unsigned char *data;
};

const char *store_error = "";

static const char magic[MAGIC] = "clove3\n", older[MAGIC] = "clove2\n";
static struct entry *entries, *newest, *table[SLOTS];
static unsigned char filekey[KEY], master[KEY], head[HEAD], *batch;
static char where[4000];
static size_t batched, room, written;
static uint64_t count;
static int fd = -1, torn, stale, tripped;

static int
fail(const char *why)
{
	store_error = why;
	return 0;
}

static int
gcm(int seal, const unsigned char *key, const unsigned char *nonce,
    const unsigned char *aad, int alen, const unsigned char *in, int len,
    unsigned char *out, unsigned char *tag)
{
	EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
	int n, ok;

	ok = c && EVP_CipherInit_ex(c, EVP_aes_256_gcm(), NULL, key, nonce, seal) &&
	    EVP_CipherUpdate(c, NULL, &n, aad, alen) &&
	    EVP_CipherUpdate(c, out, &n, in, len) &&
	    (seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, TAG, tag)) &&
	    EVP_CipherFinal_ex(c, out + n, &n) &&
	    (!seal || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, TAG, tag));
	EVP_CIPHER_CTX_free(c);
	return ok;
}

static int
stretch(const char *pass, unsigned char *salt, unsigned char *key)
{
	uint32_t mem = 256 * 1024, iter = 3, lanes = 1;
	EVP_KDF *kdf = EVP_KDF_fetch(NULL, "ARGON2ID", NULL);
	EVP_KDF_CTX *c = kdf ? EVP_KDF_CTX_new(kdf) : NULL;
	OSSL_PARAM p[] = {
		OSSL_PARAM_octet_string(OSSL_KDF_PARAM_PASSWORD, (void *)pass, strlen(pass)),
		OSSL_PARAM_octet_string(OSSL_KDF_PARAM_SALT, salt, SALT),
		OSSL_PARAM_uint32(OSSL_KDF_PARAM_ITER, &iter),
		OSSL_PARAM_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &lanes),
		OSSL_PARAM_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &mem),
		OSSL_PARAM_END
	};
	int ok = c && EVP_KDF_derive(c, key, KEY, p) == 1;

	EVP_KDF_CTX_free(c);
	EVP_KDF_free(kdf);
	return ok;
}

static int
digest(const unsigned char *key, unsigned char *out)
{
	return EVP_Digest(key, KEY, out, NULL, EVP_sha256(), NULL);
}

static int
second(const unsigned char *key)
{
	unsigned char sum[EVP_MAX_MD_SIZE];

	return digest(key, sum) && !CRYPTO_memcmp(sum, head + MAGIC + SALT, SECOND);
}

static void
nonce(unsigned char *out)
{
	int i;

	memset(out, 0, NONCE);
	for (i = 0; i < 8; i++)
		out[NONCE - 1 - i] = count >> (8 * i);
	count++;
}

static struct entry **
find(const char *key)
{
	struct entry **p;
	const char *s;
	unsigned h = 5381;

	for (s = key; *s; s++)
		h = h * 33 ^ (unsigned char)*s;
	for (p = &table[h % SLOTS]; *p && strcmp((*p)->key, key); p = &(*p)->same)
		;
	return p;
}

static void
clear(struct entry *e)
{
	OPENSSL_cleanse(e->data, e->len);
	munlock(e->data, e->len);
	free(e->data);
}

static void
drop(struct entry **p)
{
	struct entry *e = *p;

	*p = e->same;
	*(e->before ? &e->before->next : &entries) = e->next;
	*(e->next ? &e->next->before : &newest) = e->before;
	clear(e);
	free(e->key);
	free(e);
}

static int
set(const char *key, const void *data, size_t len)
{
	struct entry **p = find(key), *e = *p;
	unsigned char *copy;

	if (!len) {
		if (e)
			drop(p);
		return 1;
	}
	if (!(copy = malloc(len + 1)))
		return fail("out of memory");
	if (!e && (!(e = calloc(1, sizeof *e)) || !(e->key = strdup(key)))) {
		free(e);
		free(copy);
		return fail("out of memory");
	}
	mlock(copy, len);
	memcpy(copy, data, len);
	copy[len] = 0;
	if (*p) {
		clear(e);
	} else {
		e->before = newest;
		*(newest ? &newest->next : &entries) = e;
		newest = *p = e;
	}
	e->data = copy;
	e->len = len;
	return 1;
}

static void
number(unsigned char *p, size_t n)
{
	p[0] = n >> 24;
	p[1] = n >> 16;
	p[2] = n >> 8;
	p[3] = n;
}

static size_t
length(const unsigned char *p)
{
	return (size_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static int
add(const char *key, const void *data, size_t len)
{
	size_t klen = strlen(key), n = 5 + klen + len;
	unsigned char *p;

	if (klen > 255 || len > MAXRECORD || batched + n > MAXRECORD)
		return fail("too much to save");
	if (batched + n > room) {
		if (!(p = malloc(2 * (batched + n))))
			return fail("out of memory");
		if (batched) {
			memcpy(p, batch, batched);
			OPENSSL_cleanse(batch, batched);
		}
		free(batch);
		batch = p;
		room = 2 * (batched + n);
	}
	p = batch + batched;
	batched += n;
	p[0] = klen;
	memcpy(p + 1, key, klen);
	number(p + 1 + klen, len);
	if (len)
		memcpy(p + 5 + klen, data, len);
	return 1;
}

static int
append(int to)
{
	unsigned char iv[NONCE], *buf = malloc(4 + batched + TAG);
	size_t n = 4 + batched + TAG;
	int ok;

	if (!buf)
		return fail("out of memory");
	number(buf, batched);
	nonce(iv);
	ok = gcm(1, filekey, iv, buf, 4, batch, batched, buf + 4,
	    buf + 4 + batched) && write(to, buf, n) == (ssize_t)n;
	OPENSSL_cleanse(batch, batched);
	free(batch);
	free(buf);
	batch = NULL;
	batched = room = 0;
	written += n;
	return ok ? 1 : fail("could not write the file");
}

static int
load(const unsigned char *p, size_t left)
{
	unsigned char iv[NONCE], *out;
	char key[256];
	size_t n, at, len;
	int ok;

	for (; left >= 4; p += 4 + n + TAG, left -= 4 + n + TAG) {
		n = length(p);
		if (!n || n > MAXRECORD || left < 4 + n + TAG)
			break;
		if (!(out = malloc(n)))
			return fail("out of memory");
		nonce(iv);
		ok = gcm(0, filekey, iv, p, 4, p + 4, n, out,
		    (unsigned char *)p + 4 + n);
		if (!ok) {
			free(out);
			if (left == 4 + n + TAG)
				break;
			return fail("the file is damaged");
		}
		for (at = 0; ok && at < n; at += len) {
			if (n - at < 5 + (size_t)out[at] ||
			    (len = length(out + at + 1 + out[at])) > n - at - 5 - out[at]) {
				ok = fail("the file is damaged");
				break;
			}
			memcpy(key, out + at + 1, out[at]);
			key[out[at]] = 0;
			at += 5 + out[at];
			ok = set(key, out + at, len);
		}
		OPENSSL_cleanse(out, n);
		free(out);
		if (!ok)
			return 0;
	}
	torn = left > 0;
	return 1;
}

static int
replace(const char *path)
{
	char new[4096], old[4096], *slash;
	struct entry *e;
	int to, dir, ok;

	if (snprintf(new, sizeof new, "%s.new", path) >= (int)sizeof new)
		return fail("path too long");
	if (RAND_bytes(filekey, KEY) != 1 ||
	    RAND_bytes(head + FRONT, NONCE) != 1 ||
	    !gcm(1, master, head + FRONT, head, FRONT, filekey, KEY,
	    head + FRONT + NONCE, head + HEAD - TAG))
		return fail("encryption failed");
	count = 0;
	if ((to = open(new, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0)
		return fail("could not write the file");
	ok = !flock(to, LOCK_EX | LOCK_NB) && write(to, head, HEAD) == HEAD;
	written = 0;
	for (e = entries; ok && e; e = e->next)
		ok = add(e->key, e->data, e->len) && append(to);
	if (ok && torn) {
		snprintf(old, sizeof old, "%.*s.old", (int)strlen(new) - 4, new);
		unlink(old);
		ok = !link(path, old);
		fail("the end of the file was unreadable, the old copy is kept as .old");
	}
	if (!ok || fsync(to) || rename(new, path)) {
		close(to);
		unlink(new);
		return fail("could not write the file");
	}
	if ((slash = strrchr(new, '/')))
		*slash = 0;
	if ((dir = open(slash ? new : ".", O_RDONLY | O_CLOEXEC)) >= 0) {
		fsync(dir);
		close(dir);
	}
	if (fd >= 0)
		close(fd);
	fd = to;
	torn = stale = 0;
	written = 0;
	return 1;
}

static int
rewrite(const char *path)
{
	unsigned char key[KEY], was[HEAD];
	uint64_t at = count;
	size_t size = written;
	int ok;

	memcpy(key, filekey, KEY);
	memcpy(was, head, HEAD);
	if (!(ok = replace(path))) {
		memcpy(filekey, key, KEY);
		memcpy(head, was, HEAD);
		count = at;
		written = size;
	}
	OPENSSL_cleanse(key, KEY);
	return ok;
}

int
store_open(const char *path, const char *pass)
{
	unsigned char *buf = NULL;
	struct stat a, b;
	size_t len = 0, front;
	int ok = 0, old;

	torn = stale = tripped = 0;
	store_error = "";
	if (!*pass)
		return fail("empty passphrase");
	if (strlen(path) >= sizeof where)
		return fail("path too long");
	strcpy(where, path);
	mlock(master, KEY);
	if ((fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW)) < 0) {
		if (errno != ENOENT)
			return fail("could not open the file");
		memcpy(head, magic, MAGIC);
		if (RAND_bytes(head + MAGIC, SALT + SECOND) != 1 ||
		    !stretch(pass, head + MAGIC, master))
			return fail("encryption failed");
	} else {
		if (flock(fd, LOCK_EX | LOCK_NB) || fstat(fd, &a) || stat(path, &b) ||
		    a.st_ino != b.st_ino) {
			fail("this file is already in use");
			goto end;
		}
		len = a.st_size;
		if (len < HEAD - SECOND || !(buf = malloc(len)) ||
		    read(fd, buf, len) != (ssize_t)len ||
		    (!(old = !memcmp(buf, older, MAGIC)) &&
		    (memcmp(buf, magic, MAGIC) || len < HEAD))) {
			fail("not a clove file");
			goto end;
		}
		front = old ? FRONT - SECOND : FRONT;
		memcpy(head, magic, MAGIC);
		memcpy(head + MAGIC, buf + MAGIC, SALT + SECOND);
		if ((old && RAND_bytes(head + MAGIC + SALT, SECOND) != 1) ||
		    !stretch(pass, head + MAGIC, master)) {
			fail("encryption failed");
			goto end;
		}
		if (!gcm(0, master, buf + front, buf, front, buf + front + NONCE, KEY,
		    filekey, buf + front + NONCE + KEY)) {
			tripped = second(master);
			fail("wrong passphrase");
			goto end;
		}
		count = 0;
		front += NONCE + KEY + TAG;
		if (!load(buf + front, len - front))
			goto end;
	}
	mlock(filekey, KEY);
	ok = rewrite(path);
end:
	free(buf);
	if (!ok)
		store_close();
	return ok;
}

int
store_put(const char *key, const void *data, size_t len)
{
	return add(key, data, len) && set(key, data, len);
}

int
store_save(void)
{
	if (fd < 0)
		return fail("the file is closed");
	if (!batched && !stale)
		return 1;
	if (stale || !append(fd) || fdatasync(fd)) {
		stale = 1;
		return rewrite(where);
	}
	if (written >= COMPACT && !rewrite(where))
		written = 1;
	return 1;
}

int
store_shrink(void)
{
	return store_save() && (!written || rewrite(where));
}

int
store_passphrase(const char *pass)
{
	unsigned char key[KEY], was[HEAD];
	int ok;

	if (fd < 0 || !*pass)
		return fail(*pass ? "the file is closed" : "empty passphrase");
	if (!store_save())
		return 0;
	memcpy(key, master, KEY);
	memcpy(was, head, HEAD);
	ok = stretch(pass, head + MAGIC, master) || fail("encryption failed");
	if (ok && second(master))
		ok = fail("that is your second passphrase, take another one");
	if (!ok || !(ok = rewrite(where))) {
		memcpy(master, key, KEY);
		memcpy(head, was, HEAD);
	}
	OPENSSL_cleanse(key, KEY);
	return ok;
}

int
store_second(const char *pass)
{
	unsigned char key[KEY], was[HEAD], sum[EVP_MAX_MD_SIZE];
	int ok;

	if (fd < 0)
		return fail("the file is closed");
	if (!store_save())
		return 0;
	memcpy(was, head, HEAD);
	ok = (*pass ? stretch(pass, head + MAGIC, key) && digest(key, sum) :
	    RAND_bytes(sum, SECOND) == 1) || fail("encryption failed");
	if (ok && *pass && !CRYPTO_memcmp(key, master, KEY))
		ok = fail("that is your normal one, take another");
	if (ok)
		memcpy(head + MAGIC + SALT, sum, SECOND);
	if (!ok || !(ok = rewrite(where)))
		memcpy(head, was, HEAD);
	OPENSSL_cleanse(key, KEY);
	return ok;
}

int
store_tripped(void)
{
	return tripped;
}

int
store_check(const char *pass)
{
	unsigned char key[KEY];
	int ok = fd >= 0 && stretch(pass, head + MAGIC, key) && !CRYPTO_memcmp(key, master, KEY);

	tripped = !ok && fd >= 0 && second(key);
	OPENSSL_cleanse(key, KEY);
	return ok;
}

int
store_copy(const char *path, void (*trim)(void))
{
	pid_t p;
	int end = 1;

	if (!store_save())
		return 0;
	if (!access(path, F_OK))
		return fail("there already is a file with that name");
	if ((p = fork()) < 0)
		return fail("could not write the file");
	if (!p) {
		fd = -1;
		torn = 0;
		trim();
		_exit(!replace(path));
	}
	waitpid(p, &end, 0);
	return !end || fail("could not write the file");
}

const char *
store_next(const char *prefix, const char *after)
{
	struct entry *e = after ? *find(after) : entries;

	if (after && e)
		e = e->next;
	while (e && strncmp(e->key, prefix, strlen(prefix)))
		e = e->next;
	return e ? e->key : NULL;
}

const void *
store_get(const char *key, size_t *len)
{
	struct entry *e = *find(key);

	if (len)
		*len = e ? e->len : 0;
	return e ? e->data : NULL;
}

const char *
store_text(const char *key)
{
	const char *s = store_get(key, NULL);

	return s ? s : "";
}

void
store_close(void)
{
	while (entries)
		drop(find(entries->key));
	OPENSSL_cleanse(filekey, KEY);
	OPENSSL_cleanse(master, KEY);
	if (batched)
		OPENSSL_cleanse(batch, batched);
	free(batch);
	batch = NULL;
	batched = room = 0;
	if (fd >= 0)
		close(fd);
	fd = -1;
}
