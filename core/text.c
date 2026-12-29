#include <string.h>
#include <strings.h>

#include "net.h"
#include "text.h"

static unsigned long
glyph(const char *s, int *n)
{
	const unsigned char *p = (const unsigned char *)s;
	unsigned long c = *p;
	int i;

	*n = c >= 0xf0 ? 4 : c >= 0xe0 ? 3 : c >= 0xc0 ? 2 : 1;
	c &= *n > 1 ? 0xff >> (*n + 1) : 0xff;
	for (i = 1; i < *n; i++) {
		if (p[i] >> 6 != 2) {
			*n = 1;
			return *p;
		}
		c = c << 6 | (p[i] & 63);
	}
	return c;
}

static int
unseen(unsigned long c)
{
	static const unsigned long from[][2] = { { 0x80, 0x9f }, { 0xad, 0xad }, { 0x34f, 0x34f },
		{ 0x61c, 0x61c }, { 0x115f, 0x1160 }, { 0x17b4, 0x17b5 },
		{ 0x180b, 0x180f }, { 0x200b, 0x200f }, { 0x202a, 0x202e },
		{ 0x2060, 0x206f }, { 0x3164, 0x3164 }, { 0xfe00, 0xfe0f },
		{ 0xfeff, 0xfeff }, { 0xffa0, 0xffa0 }, { 0xfff9, 0xfffb },
		{ 0x1d173, 0x1d17a }, { 0xe0000, 0xe0fff } };
	size_t i;

	for (i = 0; i < sizeof from / sizeof *from; i++)
		if (c >= from[i][0] && c <= from[i][1])
			return 1;
	return 0;
}

static int
needed(unsigned long c, unsigned long last, unsigned long before, unsigned long next)
{
	if (c == 0xfe0f)
		return before == last && (last >= 0x203c || last == 0xa9 || last == 0xae ||
		    (last && last < 128 && strchr("0123456789#*", last)));
	return (c == 0x200c || c == 0x200d) && (before == last || before == 0xfe0f) &&
	    last >= 0x590 && next >= 0x590 && !unseen(next);
}

void
text_plain(char *s, int name)
{
	unsigned long c, last = 0, before = 0;
	char *out = s;
	int n, more;

	for (; *s; s += n) {
		c = glyph(s, &n);
		if (c == 0xa0 || (c >= 0x2000 && c <= 0x200a) || c == 0x202f || c == 0x205f) {
			*out++ = ' ';
			last = before = ' ';
			continue;
		}
		if (n > 1 && unseen(c)) {
			if (name || !needed(c, last, before, glyph(s + n, &more)))
				continue;
		} else {
			last = c;
		}
		before = c;
		memmove(out, s, n);
		out += n;
	}
	*out = 0;
}

static int
among(const char *list, const char *s, size_t n)
{
	size_t len;

	for (; *list; list += len + (list[len] == ' ')) {
		len = strcspn(list, " ");
		if (list[len - 1] == '*' ? n >= len - 1 && !strncasecmp(list, s, len - 1) :
		    n == len && !strncasecmp(list, s, n))
			return 1;
	}
	return 0;
}

static int
tracks(const char *host, size_t len, const char *s, size_t n)
{
	const struct tracker *t;
	size_t m;

	for (t = trackers; t->host; t++) {
		m = strlen(t->host);
		if ((!m || (len >= m && !strncasecmp(host + len - m, t->host, m) &&
		    (len == m || host[len - m - 1] == '.'))) && among(t->names, s, n))
			return 1;
	}
	return 0;
}

int
text_links(char *s)
{
	char *host, *end, *p, *out = s, *stop, *was;
	size_t len, n;
	int found = 0, first, cut;

	while ((host = strstr(s, "://"))) {
		host += 3;
		len = strcspn(host, "/?#: \t\r\n<>\"");
		end = host + strcspn(host, " \t\r\n<>\"");
		for (p = host; p < end && *p != '(' ; p++)
			;
		while (end > host && (strchr(".,;:!?'*~`]", end[-1]) || (end[-1] == ')' && *p != '(')))
			end--;
		if (!(stop = memchr(host, '#', end - host)))
			stop = end;
		if (!(p = memchr(host, '?', stop - host)))
			p = stop;
		memmove(out, s, p - s);
		out += p - s;
		was = out + (stop - p);
		cut = 0;
		for (p += p < stop, first = 1; p < stop; p += n + (p + n < stop)) {
			for (n = 0; p + n < stop && p[n] != '&'; n++)
				;
			if (tracks(host, len, p, memchr(p, '=', n) ?
			    (size_t)((char *)memchr(p, '=', n) - p) : n)) {
				found = cut = 1;
				continue;
			}
			*out++ = first ? '?' : '&';
			first = 0;
			memmove(out, p, n);
			out += n;
		}
		if (!cut && out < was)
			*out++ = stop[-1];
		memmove(out, stop, end - stop);
		out += end - stop;
		s = end;
	}
	memmove(out, s, strlen(s) + 1);
	return found;
}
