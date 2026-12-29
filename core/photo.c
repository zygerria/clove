#include <string.h>

#include "photo.h"

static size_t
big(const unsigned char *p, int n)
{
	size_t v = 0;

	while (n--)
		v = v << 8 | *p++;
	return v;
}

static size_t
little(const unsigned char *p, int n)
{
	size_t v = 0;

	while (n--)
		v = v << 8 | p[n];
	return v;
}

static int
turned(const unsigned char *p, size_t n)
{
	size_t (*num)(const unsigned char *, int);
	size_t at, count, way;

	if (n < 14 || memcmp(p, "Exif\0\0", 6))
		return 0;
	p += 6;
	n -= 6;
	num = *p == 'I' ? little : big;
	at = num(p + 4, 4);
	if (at > n - 2)
		return 0;
	for (count = num(p + at, 2), at += 2; count-- && n - at >= 12; at += 12)
		if (num(p + at, 2) == 0x112) {
			way = num(p + at + 8, 2);
			return way > 1 && way < 9 ? way : 0;
		}
	return 0;
}

static int
jpeg(const unsigned char *in, size_t n, unsigned char *out, size_t *len)
{
	unsigned char way[] = "\xff\xe1\0\x22" "Exif\0\0MM\0*\0\0\0\x08\0\x01\x01\x12"
	    "\0\x03\0\0\0\x01\0\0\0\0\0\0\0";
	size_t at = 2, o = 2, size;
	int kind, scan = 0, turn = 0;
	const unsigned char *p;

	memcpy(out, in, 2);
	for (;;) {
		while (scan && at < n && (in[at] != 0xff || (at + 1 < n &&
		    (!in[at + 1] || (in[at + 1] >= 0xd0 && in[at + 1] < 0xd8)))))
			out[o++] = in[at++];
		while (at + 1 < n && in[at] == 0xff && in[at + 1] == 0xff)
			at++;
		if (at + 2 > n || in[at] != 0xff)
			return PHOTO_BROKEN;
		kind = in[at + 1];
		if (kind == 0xd9) {
			memcpy(out + o, in + at, 2);
			*len = o + 2;
			return scan ? PHOTO_CLEAN : PHOTO_BROKEN;
		}
		if (n - at < 4 || (size = big(in + at + 2, 2)) < 2 || size > n - at - 2)
			return PHOTO_BROKEN;
		p = in + at + 4;
		if (kind == 0xe1 && !turn && !scan && (turn = turned(p, size - 2))) {
			way[29] = turn;
			memcpy(out + o, way, 36);
			o += 36;
		} else if (kind == 0xe0 && size >= 16 && !memcmp(p, "JFIF", 5)) {
			memcpy(out + o, in + at, 18);
			out[o + 2] = 0;
			out[o + 3] = 16;
			out[o + 16] = out[o + 17] = 0;
			o += 18;
		} else if ((kind >= 0xc0 && kind < 0xe0) ||
		    (kind == 0xe2 && size >= 14 && !memcmp(p, "ICC_PROFILE", 12)) ||
		    (kind == 0xee && size >= 7 && !memcmp(p, "Adobe", 5))) {
			memcpy(out + o, in + at, size + 2);
			o += size + 2;
		}
		scan |= kind == 0xda;
		at += size + 2;
	}
}

static int
listed(const unsigned char *name, const char *all)
{
	for (; *all; all += 4)
		if (!memcmp(name, all, 4))
			return 1;
	return 0;
}

static int
png(const unsigned char *in, size_t n, unsigned char *out, size_t *len)
{
	size_t at = 8, o = 8, size;

	memcpy(out, in, 8);
	for (; n - at >= 12; at += size + 12) {
		if ((size = big(in + at, 4)) > n - at - 12)
			return PHOTO_BROKEN;
		if (listed(in + at + 4, "IHDRPLTEIDATIENDtRNScHRMgAMAiCCPsBITsRGBcICPmDCVcLLI"
		    "bKGDpHYsacTLfcTLfdAT")) {
			memcpy(out + o, in + at, size + 12);
			o += size + 12;
		}
		if (!memcmp(in + at + 4, "IEND", 4)) {
			*len = o;
			return PHOTO_CLEAN;
		}
	}
	return PHOTO_BROKEN;
}

static size_t
chunks(const unsigned char *in, size_t n, unsigned char *out, const char *good)
{
	size_t at, o = 0, size, k;
	int i;

	for (at = 0; n - at >= 8; at += size) {
		size = little(in + at + 4, 4);
		if (size > n - at - 8)
			return 0;
		size += 8 + (size & 1 && size < n - at - 8);
		if (!listed(in + at, good))
			continue;
		if (!memcmp(in + at, "ANMF", 4)) {
			if (size < 24 || !(k = chunks(in + at + 24, size - 24, out + o + 24,
			    "ALPHVP8 VP8L")))
				return 0;
			memcpy(out + o, in + at, 24);
			for (i = 0; i < 4; i++)
				out[o + 4 + i] = (k + 16) >> (8 * i);
			o += 24 + k;
			continue;
		}
		memcpy(out + o, in + at, size);
		if (!memcmp(in + at, "VP8X", 4) && size > 8)
			out[o + 8] &= ~0x0c;
		o += size;
	}
	return o;
}

static int
webp(const unsigned char *in, size_t n, unsigned char *out, size_t *len)
{
	size_t end = little(in + 4, 4), o;
	int i;

	if (end < 4 || end > n - 8 ||
	    !(o = chunks(in + 12, end - 4, out + 12, "VP8 VP8LVP8XALPHANIMANMFICCP")))
		return PHOTO_BROKEN;
	memcpy(out, in, 12);
	for (i = 0; i < 4; i++)
		out[4 + i] = (o + 4) >> (8 * i);
	*len = 12 + o;
	return PHOTO_CLEAN;
}

int
photo_clean(const unsigned char *in, size_t n, unsigned char *out, size_t *len)
{
	if (n < 16)
		return PHOTO_NONE;
	if (!memcmp(in, "\xff\xd8\xff", 3))
		return jpeg(in, n, out, len);
	if (!memcmp(in, "\x89PNG\r\n\x1a\n", 8))
		return png(in, n, out, len);
	if (!memcmp(in, "RIFF", 4) && !memcmp(in + 8, "WEBP", 4))
		return webp(in, n, out, len);
	return !memcmp(in + 4, "ftyp", 4) || !memcmp(in, "II*\0", 4) ||
	    !memcmp(in, "MM\0*", 4) ? PHOTO_HIDDEN : PHOTO_NONE;
}
