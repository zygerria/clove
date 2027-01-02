#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "call.h"
#include "file.h"
#include "net.h"
#include "omemo.h"
#include "picture.h"
#include "screen.h"
#include "share.h"
#include "sound.h"
#include "store.h"
#include "text.h"
#include "voice.h"
#include "xmpp.h"

enum { LINKS = 256, HISTORY = 500, TIMED = 2000, EARLY = 256, PANES = 14, CALM = 700 };

struct login {
	char domain[512], host[512], name[512], pass[256], key[96];
	int route, done, ok;
};

static const char *const options[] = { "theme", "notify", "pictures", "previews",
	"seen", "history", "nick", "microphone", "speakers", "lock",
	"asterisks", "binds", "accent", "letters", "frames", "spacing", "text",
	"list", "width", "hints", "hide", "people", "fade", "tor", "status", "about",
	"fullname", "website", "email" };
static const struct {
	const char *name;
	long days;
} spans[] = { { "1 day", 1 }, { "1 week", 7 }, { "1 month", 30 }, { "3 months", 90 },
	{ "1 year", 365 }, { "last 500", 0 } };
static const struct {
	const char *name;
	unsigned long seconds;
} units[] = { { "month", 2592000 }, { "week", 604800 }, { "day", 86400 },
	{ "hour", 3600 }, { "minute", 60 }, { "second", 1 } };
static struct {
	char id[128], name[160];
} pane[PANES];
static int panes, looked, listening;
static char what_id[24], what_name[128];
static long long filming;
static time_t soon;
static char *links[LINKS], *places[LINKS];
static unsigned long linked, fetching;
static char *early[EARLY];
static int gone, rung, quiet, opening, plainly, stage, redial, stale, escaped, hidden = -1;
static char account[33], next[33], phrase[256], pass[256], owed[256];
static const char *trouble = "";

static size_t
letters(const char *s)
{
	size_t n = 0;

	for (; *s; s++)
		n += (*s & 0xc0) != 0x80;
	return n;
}

static int
typed(char *buf, size_t size)
{
	struct pollfd more = { 0, POLLIN, 0 };
	size_t n = strlen(buf);
	char c;

	if (read(0, &c, 1) != 1 || (c == 4 && !n && !screen_locked) ||
	    (c == 3 && !screen_on))
		return -1;
	if (c == '\n')
		return 1;
	if (c == 27) {
		if (screen_form && poll(&more, 1, 30) < 1)
			return -1;
		tcflush(0, TCIFLUSH);
	}
	else if (c == 127 || c == 8 || c == 21)
		while (n) {
			c = (buf[--n] & 0xc0) == 0x80 || c == 21 ? c : 0;
			buf[n] = 0;
			if (!c)
				break;
		}
	else if ((unsigned char)c >= 32 && n + 1 < size) {
		buf[n] = c;
		buf[n + 1] = 0;
	}
	return 0;
}

static int
secret(const char *ask, char *buf, size_t size)
{
	struct termios old, new;
	int tty = !tcgetattr(0, &old), ok;
	size_t shown = 0;

	if (tty) {
		fputs(ask, stderr);
		new = old;
		new.c_lflag &= ~(ECHO | ICANON | ISIG);
		new.c_cc[VMIN] = 1;
		new.c_cc[VTIME] = 0;
		tcsetattr(0, TCSAFLUSH, &new);
		for (*buf = 0; !(ok = typed(buf, size)); ) {
			for (; !quiet && shown < letters(buf); shown++)
				fputc('*', stderr);
			for (; shown > letters(buf); shown--)
				fputs("\b \b", stderr);
		}
		ok = ok > 0;
	} else {
		ok = fgets(buf, size, stdin) != NULL;
	}
	if (tty) {
		tcsetattr(0, TCSAFLUSH, &old);
		fputc('\n', stderr);
	}
	buf[ok ? strcspn(buf, "\n") : 0] = 0;
	return ok && *buf;
}

static int
ask(const char *what, char *buf, size_t size)
{
	int ok;

	fputs(what, stderr);
	ok = fgets(buf, size, stdin) != NULL;
	buf[ok ? strcspn(buf, "\n") : 0] = 0;
	return ok && *buf;
}

static int
fail(const char *why)
{
	if (screen_form)
		trouble = why;
	else
		fprintf(stderr, "%s\n", why);
	return 1;
}

static int
enter(const char *label, const char *note, char *buf, size_t size, int hide)
{
	char what[64];
	int ok;

	if (!screen_form) {
		if (*note)
			fprintf(stderr, "%s\n", note);
		snprintf(what, sizeof what, "%s: ", label);
		return (hide ? secret : ask)(what, buf, size);
	}
	screen_note(*trouble ? trouble : note, *trouble);
	trouble = "";
	screen_field(label);
	for (*buf = 0; !(ok = typed(buf, size)); )
		if (hide)
			screen_typed(quiet ? 0 : letters(buf));
		else
			screen_text(buf);
	escaped = ok < 0;
	return ok > 0 && *buf;
}

static int
twice(const char *label, const char *note, char *buf, size_t size)
{
	char again[256];
	int ok;

	if (*buf) {
		screen_field(label);
		screen_typed(quiet ? 0 : letters(buf));
		return 1;
	}
	while ((ok = enter(label, note, buf, size, 1) &&
	    enter("same again", "", again, sizeof again, 1)) && strcmp(buf, again)) {
		fail("they are different");
		if (!(ok = screen_form))
			break;
		screen_back(2);
	}
	OPENSSL_cleanse(again, sizeof again);
	if (!ok)
		OPENSSL_cleanse(buf, size);
	return ok;
}

static void
tell(const char *text)
{
	char c;

	if (!screen_form) {
		puts(text);
		return;
	}
	screen_page("your account is ready", 1, "enter goes on");
	screen_note(text, 0);
	while (read(0, &c, 1) == 1 && c != '\n')
		;
}

static int
named(const char *s)
{
	size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789-");

	return n && n < sizeof account && !s[n];
}

static int
place(char *path, size_t size)
{
	const char *set = getenv("CLOVE"), *home = getenv("HOME"), *dash = *account ? "-" : "";
	char *p;

	if (set && *set)
		return snprintf(path, size, "%s%s%s", set, dash, account) < (int)size;
	if (!home || snprintf(path, size, "%s/.local/share/clove/account%s%s",
	    home, dash, account) >= (int)size)
		return 0;
	for (p = path + strlen(home) + 1; (p = strchr(p, '/')); *p++ = '/') {
		*p = 0;
		if (mkdir(path, 0700) && errno != EEXIST)
			return 0;
	}
	return 1;
}

static int
save(const char *key, const char *value)
{
	return !strcmp(store_text(key), value) || store_put(key, value, strlen(value));
}

static void
hush(void)
{
	char path[4096];
	size_t n;
	int fd;

	if (!place(path, sizeof path) || (n = strlen(path)) + 7 > sizeof path)
		return;
	strcpy(path + n, ".quiet");
	if (!*store_text("name")) {
		quiet = !access(path, F_OK);
		return;
	}
	quiet = !strcmp(store_text("asterisks"), "off");
	if (!quiet)
		unlink(path);
	else if ((fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600)) >= 0)
		close(fd);
}

static int
tunnel(void)
{
	int on = !strcmp(store_text("tor"), "on") || net_onion(store_text("host"));

	return net_tor(on) != on;
}

static int
veil(const char *host)
{
	static const char about[] = "this server is not on i2p, it can see your ip address. type "
	    "yes to hide it with tor, only enter goes on without";
	char word[16];

	if (net_i2p(host) || net_onion(host)) {
		net_tor(net_onion(host));
		hidden = -1;
		return 1;
	}
	if (hidden < 0) {
		escaped = 0;
		hidden = enter("tor", about, word, sizeof word, 0) &&
		    (*word == 'y' || *word == 'Y');
		if (escaped) {
			hidden = -1;
			return 0;
		}
	} else if (screen_form)
		screen_field("tor");
	if (screen_form)
		screen_text(hidden ? "yes" : "no");
	net_tor(hidden);
	return 1;
}

static int
puzzle(const struct puzzle *p, char *out, size_t size)
{
	char label[512], note[700];
	int seen;

	snprintf(label, sizeof label, "%s", p->ask);
	text_plain(label, 1);
	seen = screen_form && screen_puzzle(p->image, p->len, p->url);
	if (!screen_form && *p->url)
		fprintf(stderr, "%s\n", p->url);
	if (!seen && !*label && !*p->url)
		return strcpy(xmpp_error, "the server's picture can't be shown") == NULL;
	snprintf(note, sizeof note, "%s%s%s", p->wrong ? "that was wrong, here is a new one. " : "",
	    *label ? label : seen ? "type what the picture shows or asks for. only enter gets another "
	    "one" : "type what the picture shows or asks for", seen && *p->url ? ". it is also here:" :
	    *p->url ? ". it is here:" : "");
	escaped = 0;
	enter("answer", note, out, size, 0);
	if (screen_form && !escaped)
		screen_note("one moment", 0);
	return !escaped && (screen_form || *out);
}

static int
agree(void)
{
	char word[16];
	int ok;

	escaped = 0;
	ok = enter("go on", "this server can read your password, but not your messages. use one "
	    "you use nowhere else. type yes to go on", word, sizeof word, 0) &&
	    (*word == 'y' || *word == 'Y');
	if (ok && screen_form)
		screen_note("one moment", 0);
	return ok;
}

static int
add(int signup, const char *addr, const char *host)
{
	static const char fine[] = "abcdefghijklmnopqrstuvwxyz0123456789.-_ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	char name[512], path[4096], *domain, *p;
	int ok;

	if (strlen(addr) >= sizeof name || !strchr(addr, '@'))
		return fail("the account should look like name@server");
	strcpy(name, addr);
	for (p = name; *p; p++)
		*p = tolower((unsigned char)*p);
	domain = strchr(name, '@');
	*domain++ = 0;
	if (!host)
		host = domain;
	if (signup && name[strspn(name, fine)])
		return fail("a name is only a-z, 0-9, dot, dash and underscore");
	if (!place(path, sizeof path))
		return fail("no place for the account file");
	if (!access(path, F_OK))
		return fail("there already is an account file");
	if (!veil(host))
		return 1;
	if (!twice("passphrase", "opens clove on this computer. nobody can bring it back if you forget it",
	    phrase, sizeof phrase))
		return screen_form ? 1 : fail("nothing is saved");
	if (signup ? !twice("password", "for the server, clove remembers it. only "
	    "a-z, A-Z, 0-9, dot, dash and underscore", pass, sizeof pass) :
	    !enter("password", "of your account on the server", pass, sizeof pass, 1))
		return screen_form ? 1 : fail("nothing is saved");
	if (signup && pass[strspn(pass, fine)]) {
		*pass = 0;
		return fail("a password is only a-z, A-Z, 0-9, dot, dash and underscore");
	}
	if (screen_form)
		screen_note("connecting, this can take a minute", 0);
	else
		fputs("connecting, this can take a minute\n", stderr);
	if (!xmpp_connect(domain, host, SAM, "")) {
		hidden = -1;
		return fail(xmpp_error);
	}
	xmpp_plain = xmpp_bare() && !strcmp(xmpp_key, "valid");
	if (xmpp_plain && !agree()) {
		xmpp_end();
		return escaped && screen_form ? 1 : fail("nothing is saved");
	}
	escaped = 0;
	ok = (!signup || xmpp_signup(domain, name, pass, puzzle)) &&
	    xmpp_login(domain, name, pass);
	xmpp_end();
	if (!ok)
		return escaped && screen_form ? 1 : fail(xmpp_error);
	if (!store_open(path, phrase))
		return fail(store_error);
	if (!save("name", name) || !save("domain", domain) || !save("host", host) ||
	    !save("pass", pass) || !save("key", xmpp_key) ||
	    !save("tor", net_tor(-1) ? "on" : "") || !save("plain", xmpp_plain ? "yes" : "") ||
	    !save("route", xmpp_route == SOCKS ? "socks" : "") || !store_save()) {
		store_close();
		unlink(path);
		return fail(store_error);
	}
	if (xmpp_route == SOCKS)
		tell("this server only works through the router's shared proxy, "
		    "so it can be linked to your other i2p traffic");
	return 0;
}

static int
restore(const char *from)
{
	char path[4096], src[4096], word[256], buf[8192];
	const char *home = getenv("HOME");
	ssize_t n = -1;
	int in, out;

	snprintf(src, sizeof src, "%s%s", !strncmp(from, "~/", 2) && home ? home : "",
	    from + (!strncmp(from, "~/", 2) && home));
	if (!place(path, sizeof path))
		return fail("no place for the account file");
	if (!access(path, F_OK))
		return fail("there already is an account here. this puts it next to it: "
		    "clove as name restore file");
	if ((in = open(src, O_RDONLY | O_CLOEXEC)) < 0)
		return fail("can't read that file");
	if (!enter("passphrase", "of that file", word, sizeof word, 1)) {
		close(in);
		OPENSSL_cleanse(word, sizeof word);
		return screen_form ? 1 : fail("no passphrase");
	}
	if ((out = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) >= 0) {
		while ((n = read(in, buf, sizeof buf)) > 0 && write(out, buf, n) == n)
			;
		n |= fsync(out) | close(out);
	}
	close(in);
	if (n || !store_open(path, word)) {
		OPENSSL_cleanse(word, sizeof word);
		if (out >= 0)
			unlink(path);
		return fail(n ? "could not write the account file" : store_error);
	}
	OPENSSL_cleanse(word, sizeof word);
	if (*store_text("moved")) {
		if (!save("moved", "") || !store_save())
			return fail(store_error);
		if (!unlink(src))
			tell("your account is here now, exactly as it was");
		else
			tell("now delete the file you brought, using it again would break your chats");
	} else {
		tell("your account is back as a new device. your friends have to verify it "
		    "before they can write to you");
	}
	return 0;
}

static int
picked(int *at, int n)
{
	struct pollfd more = { 0, POLLIN, 0 };
	char c;

	if (read(0, &c, 1) != 1 || c == 4 || (c == 27 && poll(&more, 1, 30) < 1))
		return -1;
	if (c == 27) {
		if (read(0, &c, 1) == 1 && (c == '[' || c == 'O'))
			while (read(0, &c, 1) == 1 && (c < '@' || c > '~'))
				;
		*at = (*at + (c == 'A' ? n - 1 : c == 'B')) % n;
		return 0;
	}
	return c == '\n' ? 1 : c >= 32 && c < 127 ? c : 0;
}

static int
choose(const char *const (*ways)[2], int n, int at)
{
	int i, c;

	screen_page("no account here yet", n, "up, down, enter, esc to leave");
	for (;;) {
		for (i = 0; i < n; i++)
			screen_pick(ways[i][0], i, i == at);
		screen_note(ways[at][1], 0);
		if ((c = picked(&at, n)) < 0)
			return -1;
		if (c == 1)
			return at;
		if (c > '0' && c <= '0' + n)
			return c - '1';
		if (c == 'k')
			at = (at + n - 1) % n;
		else if (c == 'j')
			at = (at + 1) % n;
	}
}

static int
welcome(void)
{
	static const char *const ways[][2] = {
		{ "make a new account", "on a server you choose, if it lets you. a name and a password "
		    "are enough" },
		{ "use one you already have", "with its password. this computer is a new device then, "
		    "your friends have to verify it" },
		{ "bring one back", "from a file made with /backup or clove move" }
	};
	char addr[512];
	int way = 0, ok = 0;

	while (!ok && screen_form && (way = choose(ways, 3, way)) >= 0) {
		trouble = "";
		do {
			screen_page(ways[way][0], way == 2 ? 2 : 6, "enter goes on, esc goes back");
			if (way == 2)
				ok = enter("file", "like ~/clove-backup", addr, sizeof addr, 0) &&
				    !restore(addr);
			else
				ok = enter("address", way ? "like name@server" :
				    "like name@server. a friend who has clove can "
				    "tell you a server", addr, sizeof addr, 0) &&
				    !add(!way, addr, NULL);
		} while (!ok && *trouble);
		OPENSSL_cleanse(phrase, sizeof phrase);
		OPENSSL_cleanse(pass, sizeof pass);
		hidden = -1;
	}
	return ok;
}

static int
burn(const char *path)
{
	static const char *const ends[] = { ".old", ".new", ".quiet", "" };
	unsigned char junk[256];
	char line[4096];
	int i, fd, ok = 0;

	store_close();
	for (i = 0; i < 4; i++) {
		snprintf(line, sizeof line, "%.4000s%s", path, ends[i]);
		if ((fd = open(line, O_WRONLY | O_CLOEXEC | O_NOFOLLOW)) >= 0) {
			if (RAND_bytes(junk, sizeof junk) == 1 &&
			    write(fd, junk, sizeof junk) == sizeof junk)
				fsync(fd);
			close(fd);
		}
		ok = !unlink(line);
	}
	return ok;
}

static int
wipe(const char *path)
{
	if (!burn(path))
		return fail("could not delete the account file");
	printf("%s is deleted\n", path);
	return 0;
}

static int
erase(void)
{
	char path[4096], line[4096];
	int ok;

	hush();
	if (!place(path, sizeof path) || access(path, F_OK))
		return fail("no account yet, use: clove signup name@server");
	fputs("this deletes your account on the server and everything saved here: your keys,\n"
	    "contacts and messages. it can't be undone\n", stderr);
	if (!secret("passphrase to delete it, or enter to keep it: ", line, sizeof line) ||
	    !store_open(path, line)) {
		if (*store_error)
			fail(store_error);
		return fail("nothing is deleted");
	}
	OPENSSL_cleanse(line, sizeof line);
	fputs("connecting, this can take a minute\n", stderr);
	tunnel();
	xmpp_plain = *store_text("plain") != 0;
	ok = xmpp_connect(store_text("domain"), store_text("host"),
	    *store_text("route") ? SOCKS : SAM, store_text("key")) &&
	    xmpp_login(store_text("domain"), store_text("name"), store_text("pass")) &&
	    xmpp_delete();
	if (ok) {
		puts("the account is deleted on the server");
	} else {
		fprintf(stderr, "could not delete it on the server: %s\n", xmpp_error);
		if (!ask("type yes to delete only what is saved here: ", line, sizeof line) ||
		    strcmp(line, "yes")) {
			xmpp_end();
			store_close();
			return fail("nothing is deleted here");
		}
	}
	xmpp_end();
	return wipe(path);
}

static int
copied(char *path, size_t size, const char *what)
{
	const char *home = getenv("HOME");
	char day[32];
	time_t now = time(NULL);

	strftime(day, sizeof day, "%Y-%m-%d-%H%M%S", localtime(&now));
	return home && snprintf(path, size, "%s/clove-%s%s%s-%s", home, what,
	    *account ? "-" : "", account, day) < (int)size;
}

static void
moved(void)
{
	store_put("moved", "1", 1);
}

static int
move(void)
{
	char path[4096], to[4096], phrase[256];
	int ok;

	hush();
	if (!place(path, sizeof path) || access(path, F_OK))
		return fail("no account yet, use: clove signup name@server");
	fputs("this packs everything into one file for another computer and deletes it here.\n"
	    "there, type: clove restore file. use it only once\n", stderr);
	ok = secret("passphrase to move it, or enter to keep it: ", phrase, sizeof phrase) &&
	    store_open(path, phrase);
	OPENSSL_cleanse(phrase, sizeof phrase);
	if (!ok) {
		if (*store_error)
			fail(store_error);
		return fail("nothing is moved");
	}
	if (!copied(to, sizeof to, "move") || !store_copy(to, moved)) {
		fail(store_error);
		store_close();
		return fail("nothing is moved");
	}
	printf("saved as %s, it opens with the same passphrase\n", to);
	return wipe(path);
}

static int
repass(void)
{
	char path[4096], phrase[256], new[256], again[256];
	int ok, done = 0;

	hush();
	if (!place(path, sizeof path) || access(path, F_OK))
		return fail("no account yet, use: clove signup name@server");
	if (!secret("old passphrase: ", phrase, sizeof phrase) || !store_open(path, phrase))
		return fail(*store_error ? store_error : "no passphrase");
	ok = secret("new passphrase: ", new, sizeof new) &&
	    secret("same passphrase again: ", again, sizeof again);
	if (!ok || strcmp(new, again))
		fail(ok ? "the passphrases are different, nothing changed" :
		    "no passphrase, nothing changed");
	else if (!(done = store_passphrase(new)))
		fail(store_error);
	else
		puts("the passphrase is changed. copies you made of the account file "
		    "still open with the old one");
	snprintf(path + strlen(path), sizeof path - strlen(path), ".old");
	if (done && !access(path, F_OK))
		printf("so does %s, delete it if you don't need it\n", path);
	OPENSSL_cleanse(phrase, sizeof phrase);
	OPENSSL_cleanse(new, sizeof new);
	OPENSSL_cleanse(again, sizeof again);
	store_close();
	return !done;
}

static const char *
stamp(void)
{
	static char s[32];
	time_t now = time(NULL), at = omemo_when ? omemo_when : now;

	strftime(s, sizeof s, screen_on ? "%d.%m.%Y %H:%M" :
	    now - at < 86400 ? "%H:%M" : "%d.%m", localtime(&at));
	return s;
}

static void
clean(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;

	for (; *p; p++)
		if (*p == 0xc2 && p[1] >= 0x80 && p[1] < 0xa0)
			p++;
		else if (*p == 0xe2 && ((p[1] == 0x80 && p[2] >= 0xa8 && p[2] <= 0xae) ||
		    (p[1] == 0x81 && p[2] >= 0xa6 && p[2] <= 0xa9)))
			p += 2;
		else
			putchar(*p == '\n' && screen_on ? '\v' : *p < 32 || *p == 127 ? ' ' : *p);
}

static char *urls[256];

static void
collect(const char *s)
{
	static unsigned at;
	size_t n;

	for (; (s = strstr(s, "http")); s += n) {
		n = strcspn(s, " \t\r\n");
		if (strncmp(s, "http://", 7) && strncmp(s, "https://", 8)) {
			n = 4;
			continue;
		}
		if (n > 2048)
			continue;
		free(urls[at % 256]);
		urls[at++ % 256] = strndup(s, n);
	}
}

static void
visit(const char *url)
{
	int i;

	for (i = 0; i < 256; i++)
		if (urls[i] && strlen(url) > 8 && !strncmp(urls[i], url, strlen(url))) {
			screen_run(opener, url, NULL);
			return;
		}
	puts("that link is not from a chat, not opened");
}

static int
blocked(const char *who)
{
	char key[256], *s;
	int n = snprintf(key, sizeof key, "block/%.*s", (int)strcspn(who, "/"), who);

	for (s = key; *s; s++)
		*s += *s >= 'A' && *s <= 'Z' ? 32 : 0;
	return n < (int)sizeof key && *store_text(key);
}

static void
forget(const char *prefix, int most)
{
	const char *k = NULL;
	char key[256];
	int n = 0;

	while ((k = store_next(prefix, k)))
		n++;
	for (; n > most && (k = store_next(prefix, NULL)); n--) {
		snprintf(key, sizeof key, "%s", k);
		store_put(key, "", 0);
	}
}

static long
lasting(void)
{
	size_t i;

	for (i = 0; i < sizeof spans / sizeof *spans; i++)
		if (!strcmp(store_text("history"), spans[i].name))
			return spans[i].days;
	return -1;
}

static void
expire(void)
{
	time_t edge = time(NULL) - lasting() * 86400;
	const char *k = NULL;
	char key[256] = "", s[32];
	int gone = 0;

	if (lasting() <= 0)
		return;
	while ((k = store_next("log/", k))) {
		if (*key)
			store_put(key, "", 0);
		*key = 0;
		if (strtoll(store_text(k), NULL, 10) < edge) {
			snprintf(key, sizeof key, "%s", k);
			gone = 1;
		}
	}
	if (*key)
		store_put(key, "", 0);
	if (gone && !store_shrink())
		puts(store_error);
	if (screen_on && strftime(s, sizeof s, "%d.%m.%Y %H:%M", localtime(&edge)))
		printf("z\t%s\n", s);
}

static void
unreact(const char *entry)
{
	const char *chat = strchr(strchr(entry, '\t') + 1, '\t') + 1, *id, *k;
	char prefix[256], mark[300], key[256];

	for (id = entry + strlen(entry) - 1; id[-1] != '\t'; id--)
		;
	snprintf(prefix, sizeof prefix, "log/%.*s/", (int)strcspn(chat, "\t"), chat);
	snprintf(mark, sizeof mark, "\t\4%s", id);
	for (k = store_next(prefix, NULL); k; )
		if (strstr(store_text(k), mark)) {
			snprintf(key, sizeof key, "%s", k);
			store_put(key, "", 0);
			k = store_next(prefix, NULL);
		} else {
			k = store_next(prefix, k);
		}
}

static const char *
saved(const char *prefix, const char *head)
{
	const char *k = NULL, *s;

	while ((k = store_next(prefix, k)))
		if ((s = strchr(store_text(k), '\t')) && !strncmp(s + 1, head, strlen(head)))
			break;
	return k;
}

static const char *
logged(const char *entry)
{
	const char *chat = strchr(strchr(entry, '\t') + 1, '\t') + 1;
	char prefix[256];

	snprintf(prefix, sizeof prefix, "log/%.*s/", (int)strcspn(chat, "\t"), chat);
	return saved(prefix, strchr(chat, '\t') + 1);
}

static int
belongs(const char *k, const char *chat)
{
	const char *s = strchr(strchr(store_text(k), '\t') + 1, '\t') + 1;

	return !strncmp(s, chat, strlen(chat)) && s[strlen(chat)] == '\t';
}

static void
countdown(const char *chat, const char *who, int flags)
{
	static unsigned long last;
	const char *k = NULL;
	char key[32], s[2048], now[24];
	int n = 0;

	if (!last)
		while ((k = store_next("end/", k)))
			if (strtoul(k + 4, NULL, 10) > last)
				last = strtoul(k + 4, NULL, 10);
	snprintf(now, sizeof now, "%lld", (long long)(omemo_when ? omemo_when : time(NULL)) +
	    (long long)omemo_timer);
	if (snprintf(s, sizeof s, "%s\t%lu\t%s\t%s\t%d\t%s\t",
	    flags & UI_MINE || !screen_on ? now : "0", omemo_timer, chat, who ? who : "",
	    flags & UI_MINE, *omemo_fix ? omemo_fix : omemo_id) >= (int)sizeof s)
		return;
	for (k = NULL; *omemo_fix && (k = store_next("end/", k)); )
		if (!strcmp(strchr(strchr(store_text(k), '\t') + 1, '\t'),
		    strchr(strchr(s, '\t') + 1, '\t')))
			return;
	snprintf(key, sizeof key, "end/%lu", ++last);
	save(key, s);
	for (*key = 0, k = NULL; (k = store_next("end/", k)); )
		if (belongs(k, chat) && !n++)
			snprintf(key, sizeof key, "%s", k);
	if (n > TIMED) {
		snprintf(s, sizeof s, "1%s", strchr(store_text(key), '\t'));
		save(key, s);
	}
	if (!store_save())
		puts(store_error);
	soon = 0;
}

static void
begin(const char *chat)
{
	const char *k, *next, *s;
	char key[32], line[2048];
	unsigned long timer;
	int some = 0;

	for (k = store_next("end/", NULL); k; k = next) {
		next = store_next("end/", k);
		s = strchr(store_text(k), '\t') + 1;
		timer = strtoul(s, NULL, 10);
		if (*store_text(k) != '0' || !belongs(k, chat))
			continue;
		snprintf(key, sizeof key, "%s", k);
		snprintf(line, sizeof line, "%lld\t%s", (long long)time(NULL) + (long long)timer, s);
		save(key, line);
		some = 1;
	}
	if (some && !store_save())
		puts(store_error);
	soon = 0;
}

static void
vanish(void)
{
	const char *k, *next, *l;
	char key[256], *s, *f, *end;
	time_t at, now = time(NULL);
	int gone = 0;

	if (now < soon)
		return;
	soon = now + 86400;
	for (k = store_next("end/", NULL); k; k = next) {
		next = store_next("end/", k);
		at = strtoll(store_text(k), NULL, 10);
		if (!at || at > now) {
			soon = at && at < soon ? at : soon;
			continue;
		}
		if ((l = logged(store_text(k)))) {
			snprintf(key, sizeof key, "%s", l);
			store_put(key, "", 0);
		}
		unreact(store_text(k));
		if (screen_on && (s = strdup(store_text(k)))) {
			s[strlen(s) - 1] = 0;
			putchar('e');
			for (f = strchr(strchr(s, '\t') + 1, '\t') + 1; f; f = end) {
				if ((end = strchr(f, '\t')))
					*end++ = 0;
				putchar('\t');
				clean(f);
			}
			putchar('\n');
			free(s);
		}
		snprintf(key, sizeof key, "%s", k);
		store_put(key, "", 0);
		gone = 1;
	}
	if (gone && !store_shrink())
		puts(store_error);
}

void
ui_gone(const char *chat, const char *who, int mine, const char *id)
{
	static unsigned at;
	char s[2048], note[1200];

	if (!mine && (blocked(chat) || (who && blocked(who))))
		return;
	if (snprintf(s, sizeof s, "1\t0\t%s\t%s\t%d\t%s\t", chat, who ? who : "",
	    mine, id) >= (int)sizeof s || !save("end/0", s))
		return;
	free(early[at % EARLY]);
	early[at++ % EARLY] = strdup(s);
	soon = 0;
	vanish();
	snprintf(note, sizeof note, "%s deleted a message", mine ? "you" : who ? who : chat);
	ui_note(chat, note);
}

static int
deleted(const char *chat, const char *who, int mine, const char *id)
{
	char s[2048];
	int i;

	snprintf(s, sizeof s, "1\t0\t%s\t%s\t%d\t%s\t", chat, who ? who : "", mine, id);
	for (i = 0; i < EARLY && (!early[i] || strcmp(early[i], s)); i++)
		;
	return i < EARLY;
}

static const char *
words(unsigned long n)
{
	static char s[48];
	size_t i;

	for (i = 0; n % units[i].seconds; i++)
		;
	n /= units[i].seconds;
	snprintf(s, sizeof s, "%lu %s%s", n, units[i].name, n == 1 ? "" : "s");
	return s;
}

static void
trim(void)
{
	static const char *const keep[] = { "name", "domain", "host", "pass", "plain", "route", "stun",
		"name/", "nick/", "mute/", "away/", "pin/", "new/", "block/", "timer/", "due/", "ok/", "pair/", "clear/", "older/", "room/", "share/",
		"open/", "log/",
		"pq/key/", "o2/key/", "o0/key/" };
	const char *k = NULL, *next;
	char key[256];
	size_t i, n;

	while ((k = store_next("end/", k))) {
		if ((next = logged(store_text(k)))) {
			snprintf(key, sizeof key, "%s", next);
			store_put(key, "", 0);
		}
		unreact(store_text(k));
	}
	for (k = store_next("", NULL); k; k = next) {
		next = store_next("", k);
		for (i = 0; i < sizeof options / sizeof *options && strcmp(k, options[i]); i++)
			;
		if (i < sizeof options / sizeof *options)
			continue;
		for (i = 0; i < sizeof keep / sizeof *keep; i++) {
			n = strlen(keep[i]);
			if (!strncmp(k, keep[i], n) && (keep[i][n - 1] == '/' || !k[n]))
				break;
		}
		if (i == sizeof keep / sizeof *keep) {
			snprintf(key, sizeof key, "%s", k);
			store_put(key, "", 0);
		}
	}
}

static void
backup(void)
{
	char path[4096];

	if (!copied(path, sizeof path, "backup") || !store_copy(path, trim))
		printf("no backup made: %s\n", store_error);
	else
		printf("saved as %s, it opens with your passphrase. to use it: "
		    "clove restore file\n", path);
}

static void
timer_shown(const char *chat)
{
	char key[256];
	unsigned long n;

	snprintf(key, sizeof key, "timer/%s", chat);
	n = strtoul(store_text(key), NULL, 10);
	if (screen_on)
		printf("j\t%s\t%s\n", chat, n ? words(n) : "");
}

void
ui_timer(const char *chat, const char *who, unsigned long seconds)
{
	char key[256], s[32], note[1200];

	snprintf(s, sizeof s, "%lu", seconds);
	if (blocked(chat) || (who && blocked(who)) || snprintf(key, sizeof key, "timer/%s",
	    chat) >= (int)sizeof key || !strcmp(store_text(key), seconds ? s : ""))
		return;
	if (!save(key, seconds ? s : "") || !store_save())
		puts(store_error);
	timer_shown(chat);
	snprintf(note, sizeof note, seconds ? "%s: new messages disappear %s after they are "
	    "read%s" : "%s: new messages stay", who ? who : "you", seconds ? words(seconds) : "",
	    who ? "" : ". this only works for them if their app can do it too");
	ui_note(chat, note);
}

static unsigned long
span(const char *text)
{
	unsigned long n;
	char *e;
	size_t i = sizeof units / sizeof *units;

	n = strtoul(text, &e, 10);
	e += strspn(e, " ");
	while (i-- && (!*e || (strncmp(e, units[i].name, strlen(e)) &&
	    strncmp(e, units[i].name, strlen(units[i].name)))))
		;
	if (*text < '0' || *text > '9' || !n || n > 31536000 || i >= sizeof units / sizeof *units ||
	    (n *= units[i].seconds) > 365 * 86400UL)
		return 0;
	return n;
}

static void
owe(const char *chat, const char *state)
{
	char key[256], s[300];

	if (snprintf(key, sizeof key, "due/%s", chat) >= (int)sizeof key || !*store_text(key) ||
	    !strcmp(store_text(key), state))
		return;
	if (!save(key, state) || !store_save())
		puts(store_error);
	snprintf(key, sizeof key, "timer/%s", chat);
	snprintf(s, sizeof s, "\2%s", store_text(key));
	if (s[1])
		omemo_send(chat, s);
}

static void
start(const char *chat)
{
	char key[256];
	unsigned long n = span(store_text("fade"));

	if (!n || snprintf(key, sizeof key, "timer/%s", chat) >= (int)sizeof key ||
	    *store_text(key))
		return;
	snprintf(key, sizeof key, "due/%s", chat);
	if (!save(key, "1"))
		puts(store_error);
	ui_timer(chat, NULL, n);
}

static void
timer(const char *chat, const char *text)
{
	unsigned long n = span(text);
	char s[300];

	if (!n && strcmp(text, "off")) {
		puts("how long after reading, a year at most: /timer 1 hour, /timer 1 day, "
		    "/timer 1 month, or /timer off");
		return;
	}
	ui_timer(chat, NULL, n);
	if (snprintf(s, sizeof s, "due/%s", chat) < 256)
		save(s, "");
	snprintf(s, sizeof s, "\2%lu", n);
	omemo_send(chat, s);
}

static void
remember(const char *chat, const char *who, int flags, const char *text)
{
	static unsigned long last;
	const char *k = NULL, *id = *omemo_fix ? omemo_fix : omemo_id;
	char key[256], prefix[256], head[1024], spot[256], count[24], *s;
	size_t n;

	if (lasting() < 0 || flags & UI_OLD)
		return;
	if (!last)
		while ((k = store_next("log/", k)))
			if (strtoul(strrchr(k, '/') + 1, NULL, 10) > last)
				last = strtoul(strrchr(k, '/') + 1, NULL, 10);
	if (snprintf(prefix, sizeof prefix, "log/%s/", chat) >= (int)sizeof prefix ||
	    snprintf(key, sizeof key, "%s%lu", prefix, last + 1) >= (int)sizeof key ||
	    strpbrk(id, "\t\n") || snprintf(head, sizeof head, "%s\t%d\t%s\t",
	    who ? who : "", flags & UI_MINE, id) >= (int)sizeof head)
		return;
	if ((k = *omemo_fix || (*id && flags & UI_MINE) ? saved(prefix, head) : NULL))
		snprintf(key, sizeof key, "%s", k);
	last += !k;
	if (screen_on && !*omemo_fix && !(flags & UI_MINE) &&
	    snprintf(spot, sizeof spot, "new/%s", chat) < (int)sizeof spot) {
		snprintf(count, sizeof count, "%lu", strtoul(store_text(spot), NULL, 10) + 1);
		save(spot, count);
	}
	n = strlen(head) + strlen(text) + 64;
	if (!(s = malloc(n)))
		return;
	if (k)
		flags |= atoi(strchr(store_text(k), '\t') + 1 + strlen(head)) & UI_PINNED;
	if (k)
		snprintf(s, n, "%.*s\t%s%d\t%s", (int)strcspn(store_text(k), "\t"),
		    store_text(k), head, flags, text);
	else
		snprintf(s, n, "%lld\t%s%d\t%s",
		    (long long)(omemo_when ? omemo_when : time(NULL)), head, flags, text);
	store_put(key, s, strlen(s));
	OPENSSL_cleanse(s, strlen(s));
	free(s);
	forget(prefix, HISTORY);
	if (!store_save())
		puts(store_error);
}

static void
mark(char *chat, int on)
{
	char key[256], prefix[256], head[1024], *who = strchr(chat, '\t'), *s;
	const char *k, *old, *p;
	size_t n = 0;

	if (!who)
		return;
	*who++ = 0;
	for (p = who; *p; p++)
		n += *p == '\t';
	if (n != 2)
		return;
	if (snprintf(prefix, sizeof prefix, "log/%s/", chat) >= (int)sizeof prefix ||
	    snprintf(head, sizeof head, "%s\t", who) >= (int)sizeof head || !(k = saved(prefix, head)))
		return;
	old = store_text(k);
	n = strcspn(old, "\t") + 1 + strlen(head);
	if (!(s = malloc(strlen(old) + 16)))
		return;
	sprintf(s, "%.*s%d%s", (int)n, old, (atoi(old + n) & ~UI_PINNED) | (on ? UI_PINNED : 0),
	    strchr(old + n, '\t'));
	snprintf(key, sizeof key, "%s", k);
	if (!save(key, s) || !store_save())
		puts(store_error);
	OPENSSL_cleanse(s, strlen(s));
	free(s);
}

static void
reacted(const char *chat, const char *who, int mine, const char *id, const char *text)
{
	if (screen_on)
		printf("r\t%s\t%s\t%d\t", chat, who ? who : "", mine);
	else
		printf("- %s: %s reacted ", chat, mine ? "you" : who ? who : chat);
	clean(screen_on ? id : text);
	if (screen_on) {
		putchar('\t');
		clean(text);
	}
	putchar('\n');
}

void
ui_react(const char *chat, const char *who, int mine, const char *id, const char *text)
{
	char mark[300];

	if (!mine && (blocked(chat) || (who && blocked(who))))
		return;
	snprintf(mark, sizeof mark, "\4%s", id);
	omemo_id = omemo_fix = mark;
	remember(chat, who, mine ? UI_MINE : 0, text);
	omemo_id = omemo_fix = "";
	reacted(chat, who, mine, id, text);
}

static void
recall(void)
{
	const char *k = NULL;
	char *s, *f[6], chat[256];
	int i;

	while ((k = store_next("log/", k)) && (s = strdup(store_text(k)))) {
		for (f[0] = s, i = 1; i < 6 && (f[i] = strchr(f[i - 1], '\t')); i++)
			*f[i]++ = 0;
		if (i == 6) {
			snprintf(chat, sizeof chat, "%.*s", (int)(strrchr(k, '/') - k - 4),
			    k + 4);
			omemo_when = strtoll(f[0], NULL, 10);
			omemo_id = f[3];
			if (*f[3] == 4)
				reacted(chat, *f[1] ? f[1] : NULL, atoi(f[2]), f[3] + 1, f[5]);
			else
				ui_message(chat, *f[1] ? f[1] : NULL, 0, atoi(f[4]) | UI_OLD, f[5]);
		}
		OPENSSL_cleanse(s, strlen(store_text(k)));
		free(s);
	}
	omemo_id = "";
	omemo_when = 0;
}

static const struct kind *
sort(const char *name)
{
	const struct kind *k;
	const char *end = strrchr(name, '.'), *s;
	size_t n = end ? strlen(++end) : 0;

	for (k = kinds; *k->ends; k++)
		for (s = k->ends; n; s += strcspn(s, " ") + 1) {
			if (strcspn(s, " ") == n && !strncasecmp(s, end, n))
				return k;
			if (!s[strcspn(s, " ")])
				break;
		}
	return k;
}

static void
view(const char *path, unsigned long n)
{
	const struct kind *k = sort(path);

	if (!*k->ends) {
		puts(k->how);
	} else if (k->run) {
		if (k->run == &player)
			screen_run(stopper, NULL, "");
		puts(!screen_run(*k->run, path, "") ? "saved but not opened, no program is "
		    "set for it, or it is not what its name says" : k->run == &player ?
		    "playing, /stop ends it" : "opened");
	} else if (screen_on) {
		printf("t\t%s\t%lu\t", k->name, n);
		clean(path);
		putchar('\n');
	} else {
		printf("%s\n", path);
	}
}

void
ui_file(const char *path)
{
	if (linked - fetching < LINKS) {
		free(places[fetching % LINKS]);
		places[fetching % LINKS] = strdup(path);
	}
	if (opening && !screen_locked)
		view(path, fetching);
	opening = 0;
}

static void
get(unsigned long n, int show)
{
	const char *path = places[n % LINKS];

	if (!n || n > linked || linked - n >= LINKS || !links[n % LINKS])
		puts("no file with that number");
	else if (show && path && !access(path, R_OK))
		view(path, n);
	else if (file_get(links[n % LINKS])) {
		fetching = n;
		opening = show;
	}
}

static int
stranger(const char *who)
{
	static const char *const known[] = { "ok/%s", "name/%s", "room/%s" };
	char key[256];
	int i;

	for (i = 0; i < 3; i++)
		if (snprintf(key, sizeof key, known[i], who) >= (int)sizeof key || *store_text(key))
			return 0;
	return !omemo_known(who);
}

static void
befriend(const char *who)
{
	char key[256], *s;

	if (net_i2p(store_text("host")) || !strchr(who, '@') || strchr(who, '/') ||
	    snprintf(key, sizeof key, "room/%s", who) >= (int)sizeof key || omemo_room(who))
		return;
	snprintf(key, sizeof key, "add/%s", who);
	if (*store_text(key) || !save(key, "1") || !store_save())
		return;
	s = xmpp_escape(who);
	xmpp_stanza("<presence type='subscribe' to='%s'/>", s);
	free(s);
}

static void
forward(const char *to, unsigned long n)
{
	if (!n || n > linked || linked - n >= LINKS || !links[n % LINKS]) {
		puts("no file with that number");
		return;
	}
	befriend(to);
	owe(to, "2");
	if (!omemo_send(to, links[n % LINKS]))
		puts("not sent, that is no address");
}

static void
share(const char *who, int on)
{
	char key[256], *s;

	if (!strchr(who, '@') || strpbrk(who, "/\t") || omemo_room(who) || omemo_mine(who) ||
	    snprintf(key, sizeof key, "share/%s", who) >= (int)sizeof key) {
		puts("use: /share name@server, /share name@server off");
		return;
	}
	if (!save(key, on ? "1" : "") || !store_save()) {
		puts(store_error);
		return;
	}
	s = xmpp_escape(who);
	xmpp_stanza("<presence type='%s' to='%s'/>", on ? "subscribed" : "unsubscribed", s);
	free(s);
	ui_note(who, on ? "they can see when you are online now, and your status, if their app "
	    "asked for it. so can their server. /share off stops it" :
	    "they can't see when you are online anymore");
}

static void
appear(int now)
{
	static char *made;
	char *base = omemo_presence(), *text = xmpp_escape(store_text("about")), *full;
	const char *mode = store_text("status");
	size_t head = strlen(base) - strlen("</presence>"), size = head + strlen(text) + 96;

	mode = !strcmp(mode, "away") ? "<show>away</show>" :
	    !strcmp(mode, "busy") ? "<show>dnd</show>" : "";
	if ((full = malloc(size))) {
		snprintf(full, size, "%.*s%s%s%s%s</presence>", (int)head, base, mode,
		    *text ? "<status>" : "", text, *text ? "</status>" : "");
		xmpp_presence = full;
		free(made);
		made = full;
		if (now)
			xmpp_stanza("%s", full);
	} else {
		puts("no memory for your status, it is not changed");
	}
	free(base);
	free(text);
}

static int
whose(char *who, size_t size, const char *from)
{
	size_t len = strcspn(from, "/"), i;

	if (len >= size)
		return 0;
	for (i = 0; i < len; i++) {
		if (from[i] <= ' ' || from[i] > '~')
			return 0;
		who[i] = tolower((unsigned char)from[i]);
	}
	who[len] = 0;
	return strchr(who, '@') != NULL;
}

static int
roster(struct node *n)
{
	struct node *q = node_get(n, "jabber:iq:roster query"), *i;
	const char *type = node_attr(n, "type"), *from = node_attr(n, "from"), *is;
	char who[248], me[512], *id;
	int new = !strcmp(type, "set");

	snprintf(me, sizeof me, "%s@%s", store_text("name"), store_text("domain"));
	if (!q || strcmp(n->name, "jabber:client iq") || (*from && strcasecmp(from, me)) ||
	    (!new && (strcmp(type, "result") || strcmp(node_attr(n, "id"), "roster"))))
		return 0;
	if (screen_on && !new)
		puts("~");
	for (i = q->child; screen_on && i; i = i->next) {
		is = node_attr(i, "subscription");
		if (strcmp(i->name, "jabber:iq:roster item") || strchr(node_attr(i, "jid"), '/') ||
		    !whose(who, sizeof who, node_attr(i, "jid")) || omemo_mine(who) || omemo_room(who))
			continue;
		printf("~\t%s\t%d\n", who, !strcmp(is, "remove") ? 0 : strcmp(is, "to") &&
		    strcmp(is, "both") && !strcmp(node_attr(i, "ask"), "subscribe") ? 1 : 2);
	}
	if (new) {
		id = xmpp_escape(node_attr(n, "id"));
		xmpp_stanza("<iq type='result' id='%s'/>", id);
		free(id);
	}
	return 1;
}

static void
wants(struct node *n)
{
	char who[248], key[270];

	if (!whose(who, sizeof who, node_attr(n, "from")) || blocked(who))
		return;
	if (!strcmp(node_attr(n, "type"), "error")) {
		snprintf(key, sizeof key, "add/%s", who);
		if (*store_text(key))
			omemo_refused(who, n, "your friend request did not arrive");
		return;
	}
	if (!stranger(who)) {
		snprintf(key, sizeof key, "share/%s", who);
		if (*store_text(key))
			share(who, 1);
		omemo_release(who);
		omemo_tick();
		return;
	}
	if (screen_on)
		printf("?\t%s\t1\n", who);
	ui_note(who, "added you and wants to chat, /accept lets them");
}

static void
allow(const char *who)
{
	char key[256];

	if (strchr(who, '@'))
		befriend(who);
	if (!strchr(who, '@') || !stranger(who))
		return;
	snprintf(key, sizeof key, "ok/%s", who);
	if (!save(key, "1") || !store_save())
		puts(store_error);
	if (screen_on)
		printf("?\t%s\t0\n", who);
}

static int
part(const unsigned char *s)
{
	return isalnum(*s) || (*s >= 0xc3 && *s < 0xe2);
}

static int
spoken(const char *text, size_t len, const char *name)
{
	size_t n = strlen(name), i, back;

	for (i = 0; n && i + n <= len; i++) {
		for (back = i; back && (text[--back] & 0xc0) == 0x80; )
			;
		if (!strncasecmp(text + i, name, n) && (!i || !part((const unsigned char *)text + back)) &&
		    (i + n == len || !part((const unsigned char *)text + i + n)))
			return 1;
	}
	return 0;
}

static int
called(const char *chat, const char *text)
{
	char key[256];
	const char *names[2] = { store_text("name"), store_text("nick") };
	size_t n, i;

	if (omemo_room(chat) == 2 && snprintf(key, sizeof key, "open/%s", chat) < (int)sizeof key)
		names[0] = names[1] = *store_text(key) ? store_text(key) + 1 : "";
	for (;; text += n + 1) {
		n = strcspn(text, "\n");
		for (i = 0; i < 2; i++)
			if (*text != '>' ? spoken(text, n, names[i]) : *names[i] && n > 2 &&
			    !strncasecmp(text + 2, names[i], strlen(names[i])) && text[2 + strlen(names[i])] == ':')
				return 1;
		if (!text[n])
			return 0;
	}
}

static void
bell(const char *chat, int named)
{
	char key[256];

	snprintf(key, sizeof key, "mute/%s", chat ? chat : "");
	if (!screen_locked || (chat && (rung || (*store_text(key) && (!named || *store_text(key) != '2')) ||
	    !strcmp(store_text("notify"), "off"))))
		return;
	rung |= chat != NULL;
	screen_bell();
	screen_run(notify, chat ? "new message" : "incoming call", NULL);
}

static const char *
masked(char *out, size_t size, const char *nick)
{
	size_t n;
	char *s;

	n = snprintf(out, size, "~%s", nick);
	if (n >= size) {
		for (n = size - 1; n > 1 && (out[n - 1] & 0xc0) == 0x80; n--)
			;
		out[n - 1] = 0;
	}
	for (s = out; *s; s++)
		if ((unsigned char)*s < 32 || *s == 127 || *s == '@')
			*s = '_';
	text_plain(out, 1);
	return out[1] ? out : "~?";
}

void
ui_message(const char *chat, const char *who, unsigned long number, int flags,
    const char *text)
{
	char name[128], nick[80];

	if (who && flags & UI_OPEN && !(flags & UI_OLD))
		who = masked(nick, sizeof nick, who);
	if (!(flags & UI_MINE) && (blocked(chat) || (who && blocked(who))))
		return;
	if (deleted(chat, who, flags & UI_MINE, *omemo_fix ? omemo_fix : omemo_id))
		return;
	flags |= *omemo_fix ? UI_EDITED : 0;
	if (who && !(flags & (UI_MINE | UI_OLD)) && called(chat, text))
		flags |= UI_NAMED;
	if (flags & UI_MINE) {
		if (!(flags & UI_UNVERIFIED))
			allow(chat);
	} else if (!who && stranger(chat)) {
		if (screen_on)
			printf("?\t%s\t1\n", chat);
	} else if (!(flags & UI_OLD))
		bell(chat, flags & UI_NAMED);
	remember(chat, who, flags, text);
	if (omemo_timer)
		countdown(chat, who, flags);
	if (!who && !(flags & (UI_MINE | UI_UNVERIFIED | UI_OLD)))
		snprintf(owed, sizeof owed, "%s", chat);
	if (file_link(text))
		file_name(name, sizeof name, text);
	if (screen_on && (*omemo_id || file_link(text))) {
		printf("d\t");
		clean(omemo_id);
		putchar('\t');
		clean(omemo_fix);
		printf("\t%s\t%lu\n", file_link(text) ? sort(name)->name : "",
		    file_link(text) ? linked + 1 : 0);
	}
	if (screen_on) {
		printf("m\t%s\t%s\t%s\t%lu\t%d\t%lu\t", stamp(), chat, who ? who : "",
		    number, flags, omemo_box);
	} else {
		printf("%s %s ", flags & UI_MINE ? ">" : "<", chat);
		if (who)
			printf("%s: ", who);
		if (number)
			printf("[%lu] ", number);
		fputs(flags & UI_EDITED ? "(edited) " : "", stdout);
		fputs(flags & UI_UNVERIFIED ? "(unverified) " : "", stdout);
		fputs(flags & UI_CLASSIC ? "(not post-quantum) " : "", stdout);
		fputs(flags & UI_OPEN ? "(not encrypted) " : "", stdout);
	}
	if (file_link(text)) {
		free(links[++linked % LINKS]);
		links[linked % LINKS] = strdup(text);
		free(places[linked % LINKS]);
		places[linked % LINKS] = NULL;
		printf(screen_on ? "file %s\n" : "file %s, /get %lu to save it, /view %lu to open it\n",
		    name, linked, linked);
		return;
	}
	if (screen_on)
		collect(text);
	clean(text);
	putchar('\n');
}

void
ui_waiting(const char *chat, unsigned long box, const char *text)
{
	char name[128];

	if (!screen_on || (text && *text >= 1 && *text <= 4))
		return;
	if (!text) {
		printf("x\t%s\t%lu\n", chat, box);
		return;
	}
	if (*text == 5 && strchr(text, '\n'))
		text = strchr(text, '\n') + 1;
	if (*text == 6)
		text++;
	allow(chat);
	printf("q\t%s\t%s\t%lu\t", stamp(), chat, box);
	if (file_link(text)) {
		file_name(name, sizeof name, text);
		printf("file %s\n", name);
		return;
	}
	clean(text);
	putchar('\n');
}

void
ui_held(const char *chat, unsigned long box)
{
	if (screen_on)
		printf("=\t%s\t%lu\n", chat, box);
}

void
ui_state(const char *chat, unsigned long number, const char *state)
{
	printf(screen_on ? "s\t%s\t%lu\t%s\n" : "= %s [%lu] %s\n", chat, number, state);
}

void
ui_note(const char *chat, const char *text)
{
	if (screen_on)
		printf("n\t%s\t", stamp());
	else
		fputs("- ", stdout);
	clean(chat);
	fputs(screen_on ? "\t" : *chat ? ": " : "", stdout);
	clean(text);
	putchar('\n');
}

static void
alias(const char *chat)
{
	char key[256];

	if (!screen_on || snprintf(key, sizeof key, "open/%s", chat) >= (int)sizeof key ||
	    !*store_text(key))
		return;
	printf("#\t%s\t", chat);
	clean(store_text(key) + 1);
	putchar('\n');
}

void
ui_group(const char *chat, int open)
{
	if (screen_on)
		printf("c\t%s\t%d\n", chat, 1 + open);
	alias(chat);
}

void
ui_key(const char *chat, const char *state, int classic, const char *print)
{
	char line[256];

	if (screen_on) {
		printf("k\t%s\t%s\t%d\t%s\n", chat, state, classic, print);
		return;
	}
	snprintf(line, sizeof line, "%s%s %s", state, classic ? " (not post-quantum)" : "",
	    print);
	ui_note(chat, line);
}

void
ui_call(const char *chat, const char *what, int way, long seconds, int mic, int voice,
    int you, int them, int lost)
{
	static int was = 1, sounded = 1, rang;

	if (!screen_on && mic != was)
		ui_note(chat, mic ? "your microphone is on" : "your microphone is off");
	if (!screen_on && *what && voice != sounded)
		ui_note(chat, voice ? "you hear them again" : "you don't hear them now, they aren't told");
	was = mic;
	sounded = voice;
	if (!strcmp(what, "ringing") && !rang)
		bell(NULL, 0);
	rang = !strcmp(what, "ringing");
	if (screen_on)
		printf("v\t%s\t%s\t%d\t%ld\t%d\t%d\t%d\t%d\t%d\n", chat, what, way, seconds,
		    mic, voice, you, them, lost);
}

void
ui_share(const char *chat, const char *state, const char *what, const char *hear, const int *n)
{
	if (!screen_on)
		return;
	printf("$\t%s\t%s\t", chat, state);
	clean(what);
	putchar('\t');
	clean(!strcmp(hear, "*") ? "everything" : hear);
	printf("\t%d\t%d\t%d\t%d\t%d\t%d\n", n[0], n[1], n[2], n[3], n[4], n[5]);
}

void
ui_voice(const char *chat, const char *state, long seconds, int level)
{
	static int was;

	if (!strcmp(state, "starting"))
		was = 0;
	if (screen_on)
		printf("&\t%s\t%s\t%ld\t%d\n", chat, state, seconds, level);
	else if (!strcmp(state, "recording") && !was)
		ui_note(chat, "recording, /record sends it, /record off throws it away");
	was |= !strcmp(state, "recording");
}

void
ui_sound(const char *kind, const char *name, const char *about)
{
	printf("y\t%s\t", kind);
	clean(name);
	putchar('\t');
	clean(about);
	putchar('\n');
}

void
ui_picture(const char *who, const char *image)
{
	if (screen_on)
		printf("p\t%s\t%s\n", who, image);
}

void
ui_nick(const char *who, const char *given)
{
	char key[2048], nick[256];

	if (strlen(given) >= sizeof nick)
		return;
	strcpy(nick, given);
	text_plain(nick, 1);
	snprintf(key, sizeof key, "nick/%s", who);
	if (strlen(key) > 255 || !strcmp(store_text(key), nick))
		return;
	if (!save(key, nick) || !store_save())
		puts(store_error);
	if (!screen_on)
		return;
	printf("b\t%s\t", who);
	clean(nick);
	putchar('\n');
}

static void
option(const char *key, const char *value)
{
	if (screen_on)
		printf("o\t%s\t%s\n", key, value);
}

static void
accounts(void)
{
	char path[4096], *base, was = *account;
	struct dirent *e;
	size_t n;
	DIR *d;

	*account = 0;
	n = place(path, sizeof path);
	*account = was;
	if (!n)
		return;
	if (!access(path, F_OK))
		printf("@\tmain\t%d\n", !*account);
	base = strrchr(path, '/');
	base = base ? base + 1 : path;
	d = opendir(base == path ? "." : (base[-1] = 0, *path ? path : "/"));
	n = strlen(base);
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, base, n) && e->d_name[n] == '-' && named(e->d_name + n + 1))
			printf("@\t%s\t%d\n", e->d_name + n + 1, !strcmp(account, e->d_name + n + 1));
	if (d)
		closedir(d);
}

static int
change(const char *to)
{
	if (!named(to))
		puts("use: /account name, only a-z, 0-9 and dash. a new name makes a new account");
	else if (!strcmp(to, *account ? account : "main"))
		puts("you are using that one right now");
	else
		return strcpy(next, to) != NULL;
	return 0;
}

static void
contacts(const char *addr)
{
	size_t j;
	static const char *const from[] = { "room/", "pq/key/", "o2/key/", "o0/key/" };
	char key[256];
	const char *k = NULL, *s;
	int i;

	if (!screen_on)
		return;
	printf("i\t%s\n", addr);
	accounts();
	j = 0;
	do
		printf("h\t%s\t%s\t%s\n", kinds[j].name, kinds[j].ends, kinds[j].how);
	while (*kinds[j++].ends);
	for (i = 0; i < 4; i++)
		while ((k = store_next(from[i], k))) {
			s = k + strlen(from[i]);
			if (!i || *store_text(k) == 'v')
				printf("c\t%.*s\t%d\n", (int)strcspn(s, "/"), s, i ? 0 : omemo_room(s));
			else if (*store_text(k) == 't' && snprintf(key, sizeof key, "ok/%.*s",
			    (int)strcspn(s, "/"), s) < (int)sizeof key && *store_text(key))
				printf("c\t%s\t0\ng\t%s\t0\n", key + 3, key + 3);
		}
	while ((k = store_next("ok/", k))) {
		for (i = 1; i < 4; i++)
			if (snprintf(key, sizeof key, "%s%s/", from[i], k + 3) >=
			    (int)sizeof key || store_next(key, NULL))
				break;
		if (i == 4 && !omemo_room(k + 3))
			printf("c\t%s\t0\ng\t%s\t0\n", k + 3, k + 3);
	}
	while ((k = store_next("clear/", k)))
		printf("%%\t%s\t2\n", k + 6);
	while ((k = store_next("name/", k)))
		printf("a\t%s\t%s\n", k + 5, store_text(k));
	while ((k = store_next("mute/", k)))
		printf("u\t%s\t%s\n", k + 5, store_text(k));
	while ((k = store_next("nick/", k))) {
		printf("b\t%s\t", k + 5);
		clean(store_text(k));
		putchar('\n');
	}
	while ((k = store_next("face/", k)))
		ui_picture(k + 5, strchr(store_text(k), ' ') + 1);
	while ((k = store_next("block/", k)))
		printf("l\t%s\t1\n", k + 6);
	while ((k = store_next("timer/", k)))
		timer_shown(k + 6);
	expire();
	vanish();
	for (k = store_next("end/", NULL); k; k = s) {
		s = store_next("end/", k);
		snprintf(key, sizeof key, "%s", k);
		if (!logged(store_text(k)))
			store_put(key, "", 0);
	}
	recall();
	while ((k = store_next("new/", k)))
		printf("+\t%s\t%s\n", k + 4, store_text(k));
	while ((k = store_next("open/", k)))
		alias(k + 5);
	while ((k = store_next("pin/", k)))
		printf("^\t%s\t%s\n", k + 4, store_text(k));
	while ((k = store_next("away/", k)))
		printf("-\t%s\n", k + 5);
	for (i = 0; i < (int)(sizeof options / sizeof *options); i++)
		option(options[i], store_text(options[i]));
	option("stun", net_stun_now());
	option("sharp", getenv("DISPLAY") && !getenv("WAYLAND_DISPLAY") &&
	    screen_run("command -v ueberzugpp", NULL, "") ? "on" : "off");
}

static void
queued(void)
{
	static time_t swept, packed;
	static int last;

	if (time(NULL) - swept > 3600) {
		if (swept)
			expire();
		swept = time(NULL);
	}
	vanish();
	if (time(NULL) - packed > 300) {
		if (packed && !store_shrink())
			puts(store_error);
		packed = time(NULL);
	}
	if (*owed)
		owe(owed, "");
	*owed = 0;
	voice_flush();
	if (screen_on && omemo_waiting() != last)
		printf("w\t%d\n", last = omemo_waiting());
}

static int
barred(struct node *n)
{
	struct node *c, *m;

	if (blocked(node_attr(n, "from")))
		return 1;
	for (c = n->child; c; c = c->next)
		if ((m = node_get(node_get(c, "urn:xmpp:forward:0 forwarded"),
		    "jabber:client message")) && blocked(node_attr(m, "from")))
			return 1;
	return 0;
}

static void
handle(struct node *n)
{
	const char *type = node_attr(n, "type");
	char *id, *from;

	if (!strcmp(n->name, "jabber:client message") && barred(n))
		return;
	if (!strcmp(n->name, "jabber:client iq") && !strcmp(type, "error") &&
	    !strcmp(node_attr(n, "id"), "block"))
		ui_note("", "your server can't block, clove hides them itself");
	if (!strcmp(n->name, "jabber:client presence") && (!strcmp(type, "subscribe") ||
	    (!strcmp(type, "error") && !strchr(node_attr(n, "from"), '/'))))
		wants(n);
	omemo_handle(n);
	omemo_when = 0;
	file_handle(n);
	picture_handle(n);
	if (!strcmp(n->name, "jabber:client iq") && call_iq(n))
		return;
	if (!roster(n) && !strcmp(n->name, "jabber:client iq") &&
	    (!strcmp(type, "get") || !strcmp(type, "set")) && !omemo_disco(n)) {
		id = xmpp_escape(node_attr(n, "id"));
		from = xmpp_escape(node_attr(n, "from"));
		xmpp_stanza("<iq type='error' id='%s'%s%s%s><error type='cancel'>"
		    "<service-unavailable xmlns='urn:ietf:params:xml:ns:xmpp-stanzas'/>"
		    "</error></iq>", id, *from ? " to='" : "", from, *from ? "'" : "");
		free(id);
		free(from);
	}
}

static void
picture(const char *what)
{
	static unsigned char image[PICTURE];
	size_t len = strtoul(what, NULL, 10);

	if (!strcmp(what, "off"))
		picture_set(NULL, 0);
	else if (len && screen_pixels(image, len))
		picture_set(image, len);
}

static void
set(const char *key, const char *value)
{
	int i;

	for (i = sizeof options / sizeof *options; i-- && strcmp(options[i], key); )
		;
	if (i < 0)
		return;
	if (!save(key, value) || !store_save())
		puts(store_error);
	else if (!strcmp(key, "nick")) {
		picture_nick(value);
		picture_card(key, value);
	} else if (!strcmp(key, "fullname") || !strcmp(key, "website") || !strcmp(key, "email"))
		picture_card(key, value);
	else if (!strcmp(key, "status") || !strcmp(key, "about"))
		appear(1);
	else if (!strcmp(key, "asterisks"))
		hush();
	else if (!strcmp(key, "people"))
		omemo_release(NULL);
	else if (!strcmp(key, "tor") && tunnel() && !net_i2p(store_text("host"))) {
		file_stop();
		xmpp_hangup();
		redial = stale = 1;
	}
	else if (!strcmp(key, "history")) {
		expire();
		if (lasting() < 0) {
			forget("log/", 0);
			forget("new/", 0);
			if (!store_shrink())
				puts(store_error);
		}
	}
}

static void
mood(char *line)
{
	static const char *const modes[] = { "online", "away", "busy" };
	size_t i, n = strcspn(line, " ");
	char *about = line;

	for (i = 0; i < 3 && (strlen(modes[i]) != n || strncmp(line, modes[i], n)); i++)
		;
	if (i < 3)
		about += n + (line[n] == ' ');
	if (*line) {
		if (strlen(about) > 200) {
			puts("a status is at most 200 letters");
			return;
		}
		if ((i < 3 && !save("status", modes[i])) || !save("about", about) ||
		    !store_save()) {
			puts(store_error);
			return;
		}
		appear(1);
		option("status", store_text("status"));
		option("about", store_text("about"));
	}
	printf("you are %s%s", *store_text("status") ? store_text("status") : "online",
	    *store_text("about") ? ": " : "");
	clean(store_text("about"));
	puts(". only people you let see it with /share do, and the servers. /status online, "
	    "away or busy changes it, with a few words behind it if you like");
}

static void
polish(char *text)
{
	text_plain(text, 0);
	if (text_links(text))
		puts("took the tracking codes out of your link");
}

static void
prompt(int now, const char *why)
{
	static const char *const about[] = { "", "your normal passphrase first. only enter goes back",
		"typing this one instead deletes this account here at once. only enter: "
		"have no second one", "the second passphrase once more" };

	stage = now;
	if (!stage) {
		screen_unlock();
		if (*why)
			puts(why);
		return;
	}
	screen_ask(*why ? why : "second passphrase");
	screen_note(about[stage], 0);
	screen_typed(0);
}

static void
entry(char *name)
{
	char *s;
	int n = 0;

	for (s = name; *s; s++)
		if ((unsigned char)*s < 32 || *s == 127)
			*s = ' ';
	text_plain(name, 1);
	for (s = name; *s; s++)
		if ((*s & 0xc0) != 0x80 && n++ == 38)
			*s-- = 0;
	snprintf(pane[panes].name, sizeof pane[panes].name, "%s", name);
	panes++;
}

static int
voices(void)
{
	static char all[4096];
	char *s = all, *end;
	int i;

	for (panes = 0; panes < 2; panes++) {
		snprintf(pane[panes].id, sizeof pane[panes].id, "%s", panes ? "*" : "");
		snprintf(pane[panes].name, sizeof pane[panes].name, "%s", panes ? "everything but this call" : "nothing");
	}
	if (!sound_list(all, sizeof all))
		return 0;
	for (; *s && panes < PANES && (end = strchr(s, '\n')); s = end + 1) {
		*end = 0;
		for (i = 0; i < panes && strcmp(pane[i].id, s); i++)
			;
		if (i < panes || strlen(s) >= sizeof pane[panes].id)
			continue;
		strcpy(pane[panes].id, s);
		entry(s);
	}
	return panes;
}

static int
gather(void)
{
	static char all[16384];
	char *s = all, *end, *name;

	for (panes = 0; panes < 3; panes++) {
		snprintf(pane[panes].id, sizeof pane[panes].id, "%s", (const char *[]){ "", "all", "part" }[panes]);
		snprintf(pane[panes].name, sizeof pane[panes].name, "%s", (const char *[]){ "nothing",
		    "the whole screen", "a part, draw it with the mouse" }[panes]);
	}
	if (!share_windows(all, sizeof all))
		return panes;
	for (; *s && panes < PANES && (end = strchr(s, '\n')); s = end + 1) {
		*end = 0;
		if (!(name = strchr(s, ' ')) || name - s >= (int)sizeof pane[panes].id)
			continue;
		*name++ = 0;
		snprintf(pane[panes].id, sizeof pane[panes].id, "%.23s", s);
		entry(name);
	}
	return panes;
}

static void
choices(void)
{
	int i;

	for (i = 0; i < panes; i++)
		screen_pick(pane[i].name, i, i == looked);
	if (listening) {
		screen_note(!looked ? "they only see it" : looked == 1 ? "they hear all your programs, also ones you start "
		    "later. never clove itself" : "they hear this program, nothing else", 0);
		return;
	}
	screen_note(!looked ? "nobody sees anything" : looked == 1 ? "they see everything on it, also clove "
	    "and what pops up" : looked == 2 ? "they see whatever is in there, also what pops up" :
	    "they see this window, and what lies on top of it", 0);
}

static long long
clock_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void
film(const char *what)
{
	int i;

	if (share_on() || !share_ready() || (screen_on && strcmp(what, "ask"))) {
		if (share_on())
			share_stop("nobody sees your screen anymore");
		if (screen_on)
			puts("f");
		return;
	}
	gather();
	if (!screen_on) {
		if (*what) {
			snprintf(what_id, sizeof what_id, "%.*s", (int)strcspn(what, " "), what);
			what += strcspn(what, " ");
			share_offer(what_id, what_id, *what ? what + 1 : "");
			return;
		}
		puts("this shows them your screen. with the name of a program behind it they hear that too, with * all of them:");
		for (i = 1; i < panes; i++)
			printf("/screen %s   %s\n", pane[i].id, pane[i].name);
		return;
	}
	screen_lock();
	if (!screen_locked) {
		puts("could not ask what to show\nf");
		return;
	}
	filming = clock_ms();
	looked = listening = 0;
	screen_page("what should they see?", panes, "up, down, enter, esc shows nothing");
	choices();
}

static int
filmed(void)
{
	int c = picked(&looked, panes);

	if (clock_ms() - filming < CALM) {
		looked = 0;
		choices();
		return 1;
	}
	if (c >= 0 && c != 1) {
		choices();
		return 1;
	}
	if (c > 0 && !listening && looked) {
		snprintf(what_id, sizeof what_id, "%.23s", pane[looked].id);
		snprintf(what_name, sizeof what_name, "%s", looked == 2 ? "a part of the screen" : pane[looked].name);
		if (voices()) {
			filming = clock_ms();
			listening = 1;
			looked = 0;
			screen_page("what should they hear?", panes, "up, down, enter, esc shows nothing");
			choices();
			return 1;
		}
		looked = 0;
		listening = 1;
	}
	filming = 0;
	screen_unlock();
	if (c > 0 && listening)
		share_offer(what_id, what_name, pane[looked].id);
	else
		puts("nobody sees your screen");
	return 1;
}

static int
ready(const char *who, char *text)
{
	polish(text);
	if (*text) {
		befriend(who);
		owe(who, "2");
	}
	return *text;
}

static int
arrange(char *line)
{
	char key[2048], *who = strchr(line, ' '), *text, *rest, c;

	who = who ? who + 1 : line + strlen(line);
	if (!strcmp(line, "/lock")) {
		rung = 0;
		share_stop("locked, so the screen is not shown anymore");
		voice_keep();
		screen_lock();
		if (!screen_locked)
			puts("could not lock the screen\nf");
		if (!store_shrink())
			puts(store_error);
	} else if (!strcmp(line, "/second")) {
		screen_lock();
		if (screen_locked)
			prompt(1, "");
		else
			puts("could not lock the screen\nf");
	} else if (!strncmp(line, "/ring", 5)) {
		screen_run(notify, strcmp(line, "/ring call") ? "new message" : "incoming call",
		    NULL);
	} else if (!strcmp(line, "/sounds")) {
		call_sounds();
	} else if (!strncmp(line, "/look ", 6)) {
		picture_ask(who);
	} else if (!strcmp(line, "/show") || !strncmp(line, "/show ", 6)) {
		screen_show(who);
	} else if (!strcmp(line, "/face") || !strncmp(line, "/face ", 6)) {
		screen_face(who);
	} else if (!strncmp(line, "/picture ", 9)) {
		picture(who);
	} else if (!strncmp(line, "/visit ", 7)) {
		visit(who);
	} else if (!strncmp(line, "/copy ", 6)) {
		for (text = who; (text = strchr(text, '\v')); )
			*text = '\n';
		text_plain(who, 0);
		puts(screen_run(copier, NULL, who) ? "copied" : "could not copy, "
		    "that needs xclip, or wl-clipboard on wayland");
	} else if (!strncmp(line, "/mute ", 6) || !strncmp(line, "/unmute ", 8) ||
	    !strncmp(line, "/close ", 7) || !strncmp(line, "/reopen ", 8) ||
	    !strncmp(line, "/pin ", 5) || !strncmp(line, "/unpin ", 7)) {
		if ((text = strchr(who, ' ')))
			*text++ = 0;
		c = line[1] == 'u' ? line[3] : line[1];
		snprintf(key, sizeof key, "%s/%s", c == 'm' ? "mute" : c == 'p' ? "pin" : "away", who);
		if (strlen(key) > 255 || !save(key, strchr("mcp", line[1]) ? text ? text : "1" : "") ||
		    !store_save())
			puts("could not save that");
	} else if (!strncmp(line, "/mark ", 6) || !strncmp(line, "/unmark ", 8)) {
		mark(who, line[1] == 'm');
	} else if (!strncmp(line, "/clear ", 7)) {
		omemo_drop(who, 0);
		snprintf(key, sizeof key, "log/%s/", who);
		forget(key, 0);
		snprintf(key, sizeof key, "new/%s", who);
		if (strlen(key) > 255 || !save(key, "") || !store_shrink())
			puts(store_error);
	} else if (!strncmp(line, "/edit ", 6) && (text = strchr(who, ' '))) {
		*text++ = 0;
		for (rest = text; (rest = strchr(rest, '\v')); )
			*rest = '\n';
		if (*text == 1 && (rest = strchr(text, '\n'))) {
			polish(rest + 1);
			omemo_send(who, text);
		}
	} else if (!strncmp(line, "/reply ", 7) && (text = strchr(who, ' '))) {
		*text++ = 0;
		for (rest = text; (rest = strchr(rest, '\v')); )
			*rest = '\n';
		if (*text == 5 && (rest = strchr(text, '\n')) && ready(who, rest + 1) &&
		    !file_preview(who, text))
			omemo_send(who, text);
	} else if (!strncmp(line, "/drop ", 6) && (text = strchr(who, ' '))) {
		*text++ = 0;
		if (*text != '0')
			omemo_drop(who, strtoul(text, NULL, 10));
	} else if (!strncmp(line, "/unsend ", 8) && (text = strchr(who, ' '))) {
		*text = 0;
		snprintf(key, sizeof key, "\3%s", text + 1);
		omemo_send(who, key);
	} else if (!strncmp(line, "/react ", 7) && (text = strchr(who, ' ')) &&
	    (rest = strrchr(text + 1, ' ')) && strlen(rest) < 34) {
		*text++ = 0;
		*rest++ = 0;
		snprintf(key, sizeof key, "\4%s\n%s", text, rest);
		omemo_send(who, key);
	} else if (!strncmp(line, "/set ", 5) && (text = strchr(who, ' '))) {
		*text++ = 0;
		set(who, text);
	} else if (!strncmp(line, "/name ", 6)) {
		text = who + strcspn(who, " ");
		if (*text)
			*text++ = 0;
		snprintf(key, sizeof key, "name/%s", who);
		if (strlen(key) > 255 || !save(key, text) || !store_save())
			puts("could not save the name");
	} else {
		return 0;
	}
	return 1;
}

static void
block(const char *who, int on)
{
	char key[256], *s;

	if (!strchr(who, '@') || strpbrk(who, "/\t") ||
	    snprintf(key, sizeof key, "block/%s", who) >= (int)sizeof key) {
		puts("use: /block name@server, /unblock name@server");
		return;
	}
	if (!save(key, on ? "1" : "") || !store_save())
		puts(store_error);
	if (on && snprintf(key, sizeof key, "share/%s", who) < (int)sizeof key && *store_text(key))
		share(who, 0);
	s = xmpp_escape(who);
	xmpp_stanza("<iq type='set' id='block'><%s xmlns='urn:xmpp:blocking'>"
	    "<item jid='%s'/></%s></iq>", on ? "block" : "unblock", s, on ? "block" : "unblock");
	free(s);
	if (screen_on)
		printf("l\t%s\t%d\n", who, on);
	printf("%s is %s\n", who, on ? "blocked" : "not blocked anymore");
}

static void
trust(const char *who, const char *print, int on)
{
	int was = omemo_known(who);

	if (on)
		allow(who);
	omemo_verify(who, print, on);
	if (!was && omemo_known(who))
		start(who);
	if (screen_on)
		printf("g\t%s\t%d\n", who, omemo_known(who));
}

void
ui_plain(const char *chat, int state)
{
	if (screen_on)
		printf("%%\t%s\t%d\n", chat, state);
}

void
ui_known(const char *chat)
{
	start(chat);
	if (screen_on)
		printf("g\t%s\t1\n", chat);
}

static void
give(void)
{
	char *s = omemo_link();

	if (!screen_on)
		puts(s);
	else
		puts(screen_run(copier, NULL, s) ? "copied with your keys, give it to them in "
		    "person or over another app" : "could not copy, "
		    "that needs xclip, or wl-clipboard on wayland");
	free(s);
}

static int
arm(char *word)
{
	static char second[256];
	const char *why = "";
	int now = 0;

	if (stage == 2 && *word) {
		strcpy(second, word);
		now = 3;
	} else if (stage == 3 && strcmp(second, word)) {
		why = "they are different";
		now = 2;
	} else if (screen_ask("checking"), !store_second(word)) {
		why = store_error;
		now = 2;
	} else {
		why = *word ? "you have a second passphrase now. it doesn't delete backups, "
		    "downloads or your other accounts" : "there is no second passphrase now";
	}
	if (now != 3)
		OPENSSL_cleanse(second, sizeof second);
	OPENSSL_cleanse(word, sizeof phrase);
	prompt(now, why);
	return 1;
}

static int
again(void)
{
	char path[4096];

	screen_stop();
	fflush(stdout);
	execl(screen_self(path, sizeof path) ? path : "/proc/self/exe", "clove", "as", *next ? next : *account ? account : "main",
	    gone ? "delete" : plainly ? "plain" : NULL, (char *)NULL);
	return 0;
}

static int
ruin(void)
{
	char path[4096];

	store_close();
	if (place(path, sizeof path))
		burn(path);
	call_end();
	(void)voice_stop();
	file_stop();
	screen_run(stopper, NULL, "");
	fflush(stdout);
	if (ftruncate(1, 0))
		_exit(0);
	again();
	_exit(0);
}

static int
unlock(void)
{
	static char phrase[256];
	int ok = typed(phrase, sizeof phrase);

	if (ok < 0) {
		screen_stop();
		return 0;
	}
	if (!ok) {
		screen_typed(quiet ? 0 : letters(phrase));
		return 1;
	}
	if (stage > 1)
		return arm(phrase);
	if (stage && !*phrase) {
		prompt(0, "");
		return 1;
	}
	screen_ask("checking");
	ok = store_check(phrase);
	OPENSSL_cleanse(phrase, sizeof phrase);
	if (store_tripped())
		return ruin();
	if (stage)
		prompt(ok ? 2 : 1, ok ? "" : "wrong passphrase");
	else if (ok)
		screen_unlock();
	else
		screen_ask("wrong passphrase");
	return 1;
}

static int
command(void)
{
	static char line[65536];
	char *who = line, *rest, key[256];
	const char *to;
	int c;

	if (filming)
		return filmed();
	if (screen_locked)
		return unlock();
	if (!fgets(line, sizeof line, stdin)) {
		if (screen_on) {
			screen_stop();
			puts("closing");
		}
		return 0;
	}
	if (!strchr(line, '\n')) {
		while ((c = getchar()) != '\n' && c != EOF)
			;
		puts("too long, not sent");
		return 1;
	}
	line[strcspn(line, "\n")] = 0;
	if (*line == '/') {
		who = strchr(line, ' ');
		who = who ? who + 1 : line + strlen(line);
	}
	if (screen_on && arrange(line))
		return 1;
	for (rest = line; screen_on && *line != '/' && (rest = strchr(rest, '\v')); )
		*rest = '\n';
	if (strncmp(line, "/seen ", 6) && call_sure(line)) {
		if (!strcmp(line, "/yes"))
			voice_keep();
		return 1;
	}
	if (!strcmp(line, "/delete"))
		return !(gone = 1);
	if (!strcmp(line, "/status") || !strncmp(line, "/status ", 8)) {
		mood(who);
		return 1;
	}
	rest = strchr(who, ' ');
	if (rest)
		*rest++ = 0;
	for (c = 0; strchr(who, '@') && who[c]; c++)
		who[c] = tolower((unsigned char)who[c]);
	if (!strncmp(line, "/keys", 5))
		omemo_keys(who);
	else if (!strncmp(line, "/verify ", 8) && rest)
		trust(who, rest, 1);
	else if (!strncmp(line, "/plain ", 7) && strchr(who, '@')) {
		if (!rest || strcmp(rest, "off"))
			allow(who);
		omemo_plain(who, !rest ? 1 : !strcmp(rest, "off") ? 0 : 1 + !strcmp(rest, "yes"));
	}
	else if (!strncmp(line, "/share ", 7))
		share(who, !rest || strcmp(rest, "off"));
	else if (!strcmp(line, "/profile") || !strncmp(line, "/profile ", 9)) {
		if (*who && !strchr(who, '@'))
			puts("use: /profile name@server, or /profile for your own");
		else {
			snprintf(key, sizeof key, "%s@%s", store_text("name"), store_text("domain"));
			picture_profile(*who ? who : key);
		}
	}
	else if (!strncmp(line, "/older ", 7) && strchr(who, '@'))
		omemo_older(who, !rest || strcmp(rest, "off"));
	else if (!strcmp(line, "/link"))
		give();
	else if (!strncmp(line, "/pair ", 6) && rest) {
		if (!omemo_mine(who))
			allow(who);
		omemo_pair(who, rest);
	}
	else if (!strncmp(line, "/unverify ", 10) && rest)
		trust(who, rest, 0);
	else if (!strncmp(line, "/block ", 7) || !strncmp(line, "/unblock ", 9))
		block(who, line[1] == 'b');
	else if (!strncmp(line, "/forget ", 8) && *who)
		omemo_forget(who);
	else if (!strcmp(line, "/stun") || !strncmp(line, "/stun ", 6)) {
		if (!strcmp(who, "default"))
			who = "";
		else if (!*who || !net_stun(who)) {
			printf("%sstun server: %s. /stun 1.2.3.4:3478 changes it, "
			    "/stun default goes back\n", *who ? "not a public "
			    "address with a port, kept the old one. " : "", net_stun_now());
			return 1;
		}
		net_stun(who);
		if (!save("stun", who) || !store_save())
			puts(store_error);
		else
			printf("stun server: %s\n", net_stun_now());
		option("stun", net_stun_now());
	} else if (!strcmp(line, "/seen on") || !strcmp(line, "/seen off")) {
		if (!save("seen", who) || !store_save())
			puts(store_error);
	} else if (!strncmp(line, "/seen ", 6)) {
		begin(who);
		omemo_seen(who);
		if (snprintf(key, sizeof key, "new/%s", who) < (int)sizeof key && *store_text(key) &&
		    (!save(key, "") || !store_save()))
			puts(store_error);
	} else if ((!strncmp(line, "/timer ", 7) || !strncmp(line, "/send ", 6) ||
	    !strncmp(line, "/record ", 8) || !strncmp(line, "/forward ", 9)) &&
	    omemo_room(who) == 2)
		ui_note(who, "not in a public group. nothing disappears there, and a file could "
		    "be opened by everybody");
	else if (!strncmp(line, "/timer ", 7) && strchr(who, '@'))
		timer(who, rest ? rest : "");
	else if (!strncmp(line, "/call ", 6)) {
		voice_keep();
		call_start(who, rest ? rest : "");
	} else if (!strcmp(line, "/answer") || !strcmp(line, "/answer direct")) {
		voice_keep();
		call_answer(who);
	}
	else if (!strcmp(line, "/record") || !strcmp(line, "/record off")) {
		if ((to = voice_end(!*who))) {
			befriend(to);
			owe(to, "2");
		}
	} else if (!strncmp(line, "/record ", 8) && strchr(who, '@'))
		voice_start(who);
	else if (!strncmp(line, "/forward ", 9) && rest)
		forward(who, strtoul(rest, NULL, 10));
	else if (!strcmp(line, "/hangup"))
		call_end();
	else if (!strcmp(line, "/mic"))
		call_mic();
	else if (!strcmp(line, "/voice"))
		call_voice();
	else if (!strcmp(line, "/screen") || !strncmp(line, "/screen ", 8))
		film(who);
	else if (!strcmp(line, "/watch"))
		share_watch();
	else if (!strcmp(line, "/stream") || !strncmp(line, "/stream ", 8))
		share_set(who);
	else if (!strncmp(line, "/send ", 6) && rest) {
		befriend(who);
		owe(who, "2");
		file_send(who, rest);
	}
	else if (!strncmp(line, "/get ", 5) || !strncmp(line, "/view ", 6))
		get(strtoul(who, NULL, 10), line[1] == 'v');
	else if (!strcmp(line, "/stop"))
		puts(screen_run(stopper, NULL, "") ? "stopped" : "no music is playing");
	else if (!strncmp(line, "/accept ", 8))
		allow(who);
	else if (!strcmp(line, "/backup"))
		backup();
	else if (!strncmp(line, "/account ", 9))
		return !change(who);
	else if (!strncmp(line, "/join ", 6) || !strncmp(line, "/create ", 8) ||
	    !strncmp(line, "/public ", 8) ||
	    !strncmp(line, "/leave ", 7) || !strncmp(line, "/members ", 9) ||
	    ((!strncmp(line, "/invite ", 8) || !strncmp(line, "/remove ", 8)) && rest)) {
		who[-1] = 0;
		omemo_group(line + 1, who, rest ? rest : "");
	} else if (*line && (*line == '/' || !rest || !*rest || !ready(who, rest) ||
	    (!file_preview(who, rest) && !omemo_send(who, rest))))
		puts("use: name@server message, /keys name@server, "
		    "/verify name@server fingerprint, /unverify name@server "
		    "fingerprint, /plain name@server, /plain name@server off, /older name@server, /older name@server off, /status away words, /share name@server, /share name@server off, /profile name@server, /link, /pair name@server keys, /forget fingerprint, /block name@server, "
		    "/unblock name@server, /timer name@server 1 week, /seen on, /seen off, /seen name@server, "
		    "/create group@server, /join group@server, /public group@server name, "
		    "/leave group@server, "
		    "/members group@server, /invite group@server name@server, "
		    "/remove group@server name@server, "
		    "/send name@server file, /get number, /view number, /forward name@server number, /stop, "
		    "/record name@server, /record, /record off, "
		    "/account name, /accept name@server, /backup, "
		    "/call name@server i2p, /call name@server relay, /call name@server direct, "
		    "/answer, /answer direct, /hangup, /mic, /voice, /screen, /watch, /stream, /stun address:port, /delete");
	else if (*line)
		omemo_seen(who);
	return 1;
}

static int
idle(int seconds, int done)
{
	struct pollfd p[6];
	time_t end = time(NULL) + seconds, now = 0;
	int i;

	while (done >= 0 || (now = time(NULL)) < end) {
		queued();
		p[0].fd = 0;
		p[1].fd = done;
		p[2].fd = file_fd();
		p[3].fd = call_fd();
		p[4].fd = share_fd();
		p[5].fd = voice_fd();
		for (i = 0; i < 6; i++) {
			p[i].events = POLLIN;
			p[i].revents = 0;
		}
		if (poll(p, 6, done >= 0 ? -1 : (end - now) * 1000) <= 0)
			continue;
		if (p[0].revents) {
			if (!command())
				return 0;
		} else if (p[2].revents) {
			file_tick();
		} else if (p[3].revents) {
			call_tick();
		} else if (p[4].revents) {
			share_tick();
		} else if (p[5].revents) {
			voice_tick();
		} else if (p[1].revents) {
			return 1;
		}
	}
	return 1;
}

static void *
dial(void *arg)
{
	struct login *l = arg;

	l->ok = xmpp_connect(l->domain, l->host, l->route, l->key) ?
	    xmpp_login(l->domain, l->name, l->pass) : 0;
	if (write(l->done, "", 1) != 1)
		close(l->done);
	return NULL;
}

static int
reach(void)
{
	static struct login l;
	pthread_t t;
	int p[2];

	snprintf(l.domain, sizeof l.domain, "%s", store_text("domain"));
	snprintf(l.host, sizeof l.host, "%s", store_text("host"));
	snprintf(l.name, sizeof l.name, "%s", store_text("name"));
	snprintf(l.pass, sizeof l.pass, "%s", store_text("pass"));
	snprintf(l.key, sizeof l.key, "%s", store_text("key"));
	l.route = *store_text("route") ? SOCKS : SAM;
	if (pipe(p))
		return 0;
	l.done = p[1];
	if (pthread_create(&t, NULL, dial, &l)) {
		close(p[0]);
		close(p[1]);
		return 0;
	}
	if (!idle(0, p[0]))
		return -1;
	pthread_join(t, NULL);
	close(p[0]);
	close(p[1]);
	OPENSSL_cleanse(l.pass, sizeof l.pass);
	if (l.ok && (!save("key", xmpp_key) || !store_save()))
		puts(store_error);
	return l.ok;
}

static void
leave(int sig)
{
	(void)sig;
	_exit(0);
}

static int
bye(void)
{
	screen_run(stopper, NULL, "");
	if (voice_stop())
		puts("your voice message was not sent, it is gone");
	file_stop();
	if (omemo_waiting())
		printf("%d not sent yet, kept for next time\n", omemo_waiting());
	store_shrink();
	store_close();
	return gone || *next ? again() : 0;
}

static int
run(int plain)
{
	char path[4096], addr[1024], what_for[64];
	const char *why = account;
	struct node *n;
	int ok, wait = 5, what = 0;

	plainly = plain;
	snprintf(what_for, sizeof what_for, "passphrase%s%s", *account ? " for " : "", account);
	hush();
	if (!plain)
		screen_open();
	if (!place(path, sizeof path) || (access(path, F_OK) && !welcome())) {
		screen_close();
		return fail("no account yet, use: clove signup name@server");
	}
	while (!*store_text("name")) {
		if (screen_form)
			screen_page(why, 1, NULL);
		ok = enter(screen_form ? "passphrase" : what_for, "", phrase, sizeof phrase, 1);
		if (ok && screen_form)
			screen_page("checking", 1, NULL);
		if (ok && store_open(path, phrase))
			break;
		why = store_error;
		if (ok && store_tripped()) {
			burn(path);
			hush();
			OPENSSL_cleanse(phrase, sizeof phrase);
			if (welcome())
				break;
			screen_close();
			return fail("no account yet, use: clove signup name@server");
		}
		if (!ok || !screen_form || strcmp(why, "wrong passphrase")) {
			screen_close();
			return fail(*why ? why : "no passphrase");
		}
	}
	OPENSSL_cleanse(phrase, sizeof phrase);
	hush();
	screen_close();
	if (!*store_text("name"))
		return fail("there is no account in the account file, delete it and start again");
	signal(SIGHUP, SIG_IGN);
	if (!plain)
		screen_start();
	if (*store_error)
		puts(store_error);
	snprintf(addr, sizeof addr, "%s@%s", store_text("name"), store_text("domain"));
	net_stun(store_text("stun"));
	tunnel();
	xmpp_plain = *store_text("plain") != 0;
	contacts(addr);
	if (!omemo_open(addr))
		return fail("could not make or load your keys");
	stale = 1;
	for (;;) {
		redial = 0;
		if (stale)
			appear(0);
		puts(net_tor(-1) && !net_i2p(store_text("host")) ? "connecting over tor" : "connecting");
		if ((ok = reach()) < 0) {
			bye();
			fflush(stdout);
			_exit(0);
		}
		if (redial) {
			xmpp_close();
			continue;
		}
		if (ok) {
			printf("%s%s\n", ok == 2 ? "connected again" : "connected",
			    net_tor(-1) && !net_i2p(store_text("host")) ? " over tor" : "");
			if (xmpp_route == SOCKS && !*store_text("route"))
				puts("the private i2p connection failed, using the router's "
				    "shared proxy, so this can be linked to your other i2p traffic");
			wait = 5;
			if (ok == 2) {
				omemo_awake();
				if (stale)
					appear(1);
			} else {
				omemo_start();
				file_again();
			}
			stale = 0;
			while ((what = xmpp_wait(0, file_fd(), call_fd(), share_fd(), voice_fd()))) {
				if (what == 2 && !command())
					break;
				if (what == 4)
					file_tick();
				if (what == 5)
					call_tick();
				if (what == 6)
					share_tick();
				if (what == 7)
					voice_tick();
				omemo_tick();
				queued();
				if (what != 1)
					continue;
				if (!(n = xmpp_next()))
					break;
				handle(n);
				node_free(n);
			}
			if (what == 2) {
				call_end();
				file_stop();
				signal(SIGALRM, leave);
				alarm(15);
				for (ok = !gone && xmpp_send("</stream:stream>"); ok &&
				    (n = xmpp_next()); node_free(n))
					handle(n);
				xmpp_close();
				omemo_tick();
				alarm(0);
				return bye();
			}
		}
		xmpp_close();
		if (redial)
			continue;
		if (!strncmp(xmpp_error, "the server's key", 16))
			return fail(xmpp_error);
		printf("%s, trying again in %d seconds\n", xmpp_error, wait);
		if (!idle(wait, -1))
			return bye();
		wait = !strncmp(xmpp_error, "i2p is not running", 18) ||
		    !strncmp(xmpp_error, "tor is not running", 18) ? 10 :
		    wait < 150 ? wait * 2 : 300;
	}
}

int
main(int argc, char **argv)
{
	struct rlimit none = { 0, 0 };
	int signup;

	setrlimit(RLIMIT_CORE, &none);
	prctl(PR_SET_DUMPABLE, 0);
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stdout, NULL, _IOLBF, 0);
	setvbuf(stdin, NULL, _IONBF, 0);
	if (argc > 2 && !strcmp(argv[1], "as")) {
		if (!named(argv[2]))
			return fail("a name for an account is only a-z, 0-9 and dash");
		strcpy(account, strcmp(argv[2], "main") ? argv[2] : "");
		argc -= 2;
		argv += 2;
	}
	signup = argc > 2 && !strcmp(argv[1], "signup");
	if (argc == 1 || (argc == 2 && !strcmp(argv[1], "plain")))
		return run(argc == 2);
	if (argc == 2 && !strcmp(argv[1], "passphrase"))
		return repass();
	if (argc == 2 && !strcmp(argv[1], "delete"))
		return erase();
	if (argc == 2 && !strcmp(argv[1], "move"))
		return move();
	if (argc == 3 && !strcmp(argv[1], "restore"))
		return restore(argv[2]);
	if ((argc == 3 || argc == 4) && (signup || !strcmp(argv[1], "login"))) {
		if (screen_open()) {
			screen_page(signup ? "make a new account" : "use one you already have", 6,
			    "enter goes on, esc leaves");
			screen_field("address");
			screen_text(argv[2]);
		}
		signup = add(signup, argv[2], argv[3]);
		screen_close();
		if (*trouble)
			fail(trouble);
		else if (!signup)
			puts("saved, start clove to use it");
		return signup;
	}
	if ((argc == 3 || argc == 4) && !strcmp(argv[1], "check")) {
		if (!xmpp_connect(argv[2], argv[argc - 1], SAM, ""))
			return fail(xmpp_error);
		printf("alive, key %s\n", xmpp_key);
		return 0;
	}
	return fail("usage: clove\n"
	    "       clove plain\n"
	    "       clove passphrase\n"
	    "       clove move                     to another computer, deletes it here\n"
	    "       clove restore file             a backup, or a moved account\n"
	    "       clove delete\n"
	    "       clove signup name@server [address]\n"
	    "       clove login name@server [address]\n"
	    "       clove check server [address]\n"
	    "       clove as name [any of these]   another account, kept apart");
}
