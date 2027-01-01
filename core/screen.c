#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <linux/sockios.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#include "picture.h"
#include "screen.h"

#if defined(__x86_64__)
#define ARCH AUDIT_ARCH_X86_64
#elif defined(__aarch64__)
#define ARCH AUDIT_ARCH_AARCH64
#else
#define ARCH 0
#endif

#define LOAD(what) BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, what))
#define WHEN(op, value, yes, no) BPF_JUMP(BPF_JMP | op | BPF_K, value, yes, no)
#define END(what) BPF_STMT(BPF_RET | BPF_K, what)

enum { SIDE = 960, BOX = 42, FACE = 96, SLOTS = 48 };

int screen_on, screen_locked, screen_form;
static int pixels = -1, image = -1, brush = -1, turn, faces[SLOTS + 1];
static pid_t painter;
static struct winsize drawn;
static int tty = -1, wire = -1, field[2], left, foot;
static pid_t child;
static struct termios old;

static int
offline(void)
{
	static const unsigned banned[] = { SYS_socket, SYS_connect, SYS_io_uring_setup,
		SYS_ptrace, SYS_process_vm_readv, SYS_process_vm_writev, SYS_pidfd_getfd,
#ifdef SYS_fork
		SYS_fork, SYS_vfork,
#endif
#ifdef SYS_chmod
		SYS_chmod, SYS_chown, SYS_lchown, SYS_utime, SYS_utimes, SYS_futimesat,
#endif
#ifdef SYS_fchmodat2
		SYS_fchmodat2,
#endif
#ifdef SYS_setxattrat
		SYS_setxattrat, SYS_removexattrat,
#endif
#ifdef SYS_file_setattr
		SYS_file_setattr,
#endif
		SYS_fchmod, SYS_fchmodat, SYS_fchown, SYS_fchownat, SYS_utimensat,
		SYS_setxattr, SYS_lsetxattr, SYS_fsetxattr, SYS_removexattr,
		SYS_lremovexattr, SYS_fremovexattr, SYS_kill, SYS_tkill, SYS_tgkill,
		SYS_rt_sigqueueinfo, SYS_rt_tgsigqueueinfo, SYS_pidfd_send_signal,
		SYS_unshare, SYS_setns,
	};
	static const unsigned second[][2] = { { SYS_ioctl, TIOCSTI },
		{ SYS_ioctl, FIOSETOWN }, { SYS_ioctl, SIOCSPGRP },
		{ SYS_fcntl, F_SETOWN }, { SYS_fcntl, F_SETOWN_EX } };
	struct sock_filter f[2 * sizeof banned / sizeof *banned +
	    5 * sizeof second / sizeof *second + 14];
	struct sock_fprog all = { 0, f };
	size_t i, n = 0;

	f[n++] = (struct sock_filter)LOAD(arch);
	f[n++] = (struct sock_filter)WHEN(BPF_JEQ, ARCH, 1, 0);
	f[n++] = (struct sock_filter)END(SECCOMP_RET_KILL_PROCESS);
	f[n++] = (struct sock_filter)LOAD(nr);
	f[n++] = (struct sock_filter)WHEN(BPF_JGE, 0x40000000, 0, 1);
	f[n++] = (struct sock_filter)END(SECCOMP_RET_ERRNO | EPERM);
	for (i = 0; i < sizeof banned / sizeof *banned; i++) {
		f[n++] = (struct sock_filter)WHEN(BPF_JEQ, banned[i], 0, 1);
		f[n++] = (struct sock_filter)END(SECCOMP_RET_ERRNO | EPERM);
	}
	f[n++] = (struct sock_filter)WHEN(BPF_JEQ, SYS_clone3, 0, 1);
	f[n++] = (struct sock_filter)END(SECCOMP_RET_ERRNO | ENOSYS);
	f[n++] = (struct sock_filter)WHEN(BPF_JEQ, SYS_clone, 0, 4);
	f[n++] = (struct sock_filter)LOAD(args[0]);
	f[n++] = (struct sock_filter)WHEN(BPF_JSET, CLONE_THREAD, 1, 0);
	f[n++] = (struct sock_filter)END(SECCOMP_RET_ERRNO | EPERM);
	f[n++] = (struct sock_filter)END(SECCOMP_RET_ALLOW);
	for (i = 0; i < sizeof second / sizeof *second; i++) {
		f[n++] = (struct sock_filter)LOAD(nr);
		f[n++] = (struct sock_filter)WHEN(BPF_JEQ, second[i][0], 0, 3);
		f[n++] = (struct sock_filter)LOAD(args[1]);
		f[n++] = (struct sock_filter)WHEN(BPF_JEQ, second[i][1], 0, 1);
		f[n++] = (struct sock_filter)END(SECCOMP_RET_ERRNO | EPERM);
	}
	f[n++] = (struct sock_filter)END(SECCOMP_RET_ALLOW);
	all.len = n;
	return ARCH && !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) &&
	    !prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &all);
}

static long
landlock(void)
{
	return syscall(SYS_landlock_create_ruleset, NULL, 0,
	    LANDLOCK_CREATE_RULESET_VERSION);
}

static int
readonly(void)
{
	struct landlock_ruleset_attr a = { 0 };
	long abi = landlock();
	int fd;

	if (abi < 1)
		return 1;
	a.handled_access_fs = LANDLOCK_ACCESS_FS_WRITE_FILE |
	    LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
	    LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |
	    LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |
	    LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
	    LANDLOCK_ACCESS_FS_MAKE_SYM |
	    (abi > 1 ? LANDLOCK_ACCESS_FS_REFER : 0) |
	    (abi > 2 ? LANDLOCK_ACCESS_FS_TRUNCATE : 0);
	fd = syscall(SYS_landlock_create_ruleset, &a, sizeof a.handled_access_fs, 0);
	return fd >= 0 && !prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) &&
	    !syscall(SYS_landlock_restrict_self, fd, 0) && !close(fd);
}

int
screen_seal(void)
{
	return readonly() && offline();
}

static void
clear(void)
{
	char path[64];

	if (painter <= 0)
		return;
	close(brush);
	kill(painter, SIGKILL);
	waitpid(painter, NULL, 0);
	snprintf(path, sizeof path, "/dev/shm/ueberzugpp-%d.socket", (int)painter);
	unlink(path);
	painter = 0;
	brush = -1;
}

static void
paint(void)
{
	struct winsize now;
	int p[2], fd, i;

	if (image < 0 || !getenv("DISPLAY") || ioctl(tty, TIOCGWINSZ, &now) ||
	    (painter > 0 && !memcmp(&now, &drawn, sizeof now)))
		return;
	clear();
	drawn = now;
	for (i = 0; i <= SLOTS; i++)
		if (!faces[i])
			faces[i] = memfd_create("face", MFD_CLOEXEC);
	if (pipe2(p, O_CLOEXEC))
		return;
	if (!(painter = fork())) {
		dup2(p[0], 0);
		fd = open("/dev/null", O_RDWR);
		dup2(fd, 1);
		dup2(fd, 2);
		fd = fcntl(image, F_DUPFD, 5 + SLOTS);
		for (i = 0; i <= SLOTS; i++)
			faces[i] = fcntl(faces[i], F_DUPFD, 5 + SLOTS);
		dup2(fd, 3);
		for (i = 0; i <= SLOTS; i++)
			dup2(faces[i], 4 + i);
		for (fd = 5 + SLOTS; fd < 1024; fd++)
			close(fd);
		setenv("UEBERZUGPP_TMPDIR", "/dev/shm", 1);
		execlp("ueberzugpp", "ueberzugpp", "layer", "--silent", "--no-cache",
		    "-o", "x11", (char *)NULL);
		_exit(1);
	}
	close(p[0]);
	brush = p[1];
}

int
screen_self(char *path, size_t size)
{
	ssize_t n = readlink("/proc/self/exe", path, size - 1);

	if (n <= 0 || n >= (ssize_t)size - 1)
		return 0;
	path[n] = 0;
	if (n > 10 && !strcmp(path + n - 10, " (deleted)"))
		path[n - 10] = 0;
	return !access(path, X_OK);
}

static void
hung(int sig)
{
	if (screen_on)
		kill(child, sig);
}

void
screen_start(void)
{
	char path[4096];
	int p[2], fd;

	if (!isatty(0) || !isatty(1) || tcgetattr(0, &old))
		return;
	pixels = memfd_create("pixels", MFD_CLOEXEC);
	image = memfd_create("image", MFD_CLOEXEC);
	if (!screen_self(path, sizeof path - 7) || access(strcat(path, "-screen"), X_OK) ||
	    pixels < 0 || ftruncate(pixels, (SIDE * SIDE + SLOTS * FACE * FACE) * 3) ||
	    socketpair(AF_UNIX, SOCK_STREAM, 0, p)) {
		puts("clove-screen can't start, is it next to clove? this is the plain version");
		return;
	}
	fflush(stdout);
	if ((child = fork()) < 0) {
		close(p[0]);
		close(p[1]);
		return;
	}
	if (!child) {
		pixels = fcntl(pixels, F_DUPFD, 5);
		if (p[1] != 3)
			dup2(p[1], 3);
		dup2(pixels, 4);
		for (fd = 5; fd < 1024; fd++)
			close(fd);
		signal(SIGHUP, SIG_DFL);
		if (readonly() && offline())
			execl(path, path, (char *)NULL);
		fputs("the screen could not start, use: clove plain\n", stderr);
		_exit(1);
	}
	close(p[1]);
	tty = fcntl(1, F_DUPFD_CLOEXEC, 3);
	for (fd = 0; fd < 3; fd++)
		dup2(p[0], fd);
	close(p[0]);
	screen_on = 1;
	signal(SIGHUP, hung);
	atexit(screen_stop);
	if (landlock() < 1)
		puts("this kernel has no landlock, so nothing keeps the screen from writing files");
}

void
screen_stop(void)
{
	int fd, status = 0, i, locked = screen_locked;

	if (!screen_on)
		return;
	if (locked)
		kill(child, SIGKILL);
	screen_unlock();
	screen_on = 0;
	fflush(stdout);
	shutdown(0, SHUT_WR);
	for (i = 0; i < 100 && !waitpid(child, &status, WNOHANG); i++)
		usleep(20000);
	if (i == 100) {
		kill(child, SIGKILL);
		waitpid(child, &status, 0);
	}
	if (WIFSIGNALED(status) && !locked)
		dprintf(tty, "\033[?1006l\033[?1003l\033[?1002l\033[?1004l\033[?2004l\033[?1049l\033[?25h");
	clear();
	for (fd = 0; fd < 3; fd++)
		dup2(tty, fd);
	close(tty);
	tcsetattr(0, TCSADRAIN, &old);
}

static void
bloom(int y, int x)
{
	static const char *const logo[] = {
		".....aaa.....",
		"...aaaaaaa...",
		"..aaaaaaaaa..",
		"..aaaaaaaaa..",
		"b.aaaaaaaaa.b",
		"bb.aaaaaaa.bb",
		"bbbbaaaaabbbb",
		".bbbbbbbbbbb.",
		"..bbbbbbbbb..",
		"...bbbbbbb...",
		"....bbbbb....",
		"....bbbbb....",
		"....bbbbb....",
		".....bbb.....",
		".....bbb.....",
		".....bbb.....",
	};
	size_t i, n;
	char up, down;

	for (i = 0; i < sizeof logo / sizeof *logo; i += 2) {
		dprintf(tty, "\033[%d;%dH", y + (int)i / 2, x);
		for (n = 0; (up = logo[i][n]); n++) {
			down = logo[i + 1][n];
			if (up == '.' && down == '.')
				dprintf(tty, " ");
			else if (up == down)
				dprintf(tty, "\033[48;5;%dm \033[0m", up == 'a' ? 173 : 130);
			else if (up == '.' || down == '.')
				dprintf(tty, "\033[38;5;%dm%s\033[0m", up == 'a' || down == 'a' ?
				    173 : 130, up == '.' ? "▄" : "▀");
			else
				dprintf(tty, "\033[38;5;%d;48;5;%dm▀\033[0m",
				    up == 'a' ? 173 : 130, down == 'a' ? 173 : 130);
		}
	}
}

void
screen_page(const char *title, int rows, const char *hint)
{
	struct winsize w = { 0 };
	int y, high = rows + (hint ? 7 : 2);

	clear();
	ioctl(tty, TIOCGWINSZ, &w);
	left = w.ws_col > BOX ? (w.ws_col - BOX) / 2 + 1 : 1;
	dprintf(tty, "\033[?1049h\033[2J");
	if (w.ws_row >= high + 10 && w.ws_col > BOX) {
		y = (w.ws_row - high - 10) / 2 + 1;
		bloom(y, (w.ws_col - 13) / 2 + 1);
		y += 10;
	} else {
		y = w.ws_row > high ? (w.ws_row - high) / 2 + 1 : 1;
	}
	dprintf(tty, "\033[%d;%dH\033[1mclove\033[0m  %s", y, left, title);
	field[0] = y + 1;
	foot = y + 3 + rows;
	if (hint)
		dprintf(tty, "\033[%d;%dH\033[2m%s\033[0m", foot + 4, left, hint);
}

void
screen_field(const char *label)
{
	dprintf(tty, "\033[%d;%dH\033[?25h%s", ++field[0], left, label);
	field[1] = left + 12;
	screen_typed(0);
}

static int
pixelate(const void *raw, size_t len, unsigned wide, unsigned high, unsigned char *out,
    unsigned *w, unsigned *h)
{
	char path[4096], size[2][16];
	unsigned char head[4];
	struct pollfd p;
	size_t n = 0, all = sizeof head;
	ssize_t got = 0;
	int in = memfd_create("puzzle", MFD_CLOEXEC), to[2], fd;
	pid_t pid;

	if (in < 0 || write(in, raw, len) != (ssize_t)len || lseek(in, 0, SEEK_SET) ||
	    !screen_self(path, sizeof path - 7) || pipe2(to, O_CLOEXEC)) {
		close(in);
		return 0;
	}
	strcat(path, "-screen");
	snprintf(size[0], sizeof size[0], "%u", wide);
	snprintf(size[1], sizeof size[1], "%u", high);
	if (!(pid = fork())) {
		dup2(in, 0);
		dup2(to[1], 1);
		if ((fd = open("/dev/null", O_RDWR)) >= 0)
			dup2(fd, 2);
		for (fd = 3; fd < 1024; fd++)
			close(fd);
		if (readonly() && offline())
			execl(path, path, "picture", size[0], size[1], (char *)NULL);
		_exit(1);
	}
	close(in);
	close(to[1]);
	p.fd = to[0];
	p.events = POLLIN;
	while (pid > 0 && n < all && poll(&p, 1, 10000) > 0 &&
	    (got = read(to[0], n < sizeof head ? head + n : out + n - sizeof head,
	    (n < sizeof head ? sizeof head : all) - n)) > 0)
		if ((n += got) == sizeof head) {
			*w = head[0] << 8 | head[1];
			*h = head[2] << 8 | head[3];
			if (!*w || !*h || *w > wide || *h > high)
				break;
			all += *w * *h * 3;
		}
	close(to[0]);
	if (pid > 0) {
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
	}
	return n > sizeof head && n == all;
}

static void
stroke(int file, const char *name, const unsigned *at, const unsigned char *raw,
    unsigned wide, unsigned high)
{
	char head[32];
	size_t len = wide * high * 3, n = sprintf(head, "P6\n%u %u\n255\n", wide, high);

	if (pwrite(file < 0 ? image : faces[file], head, n, 0) == (ssize_t)n &&
	    pwrite(file < 0 ? image : faces[file], raw, len, n) == (ssize_t)len)
		dprintf(brush, "{\"action\":\"add\",\"identifier\":\"%s\",\"x\":%u,"
		    "\"y\":%u,\"max_width\":%u,\"max_height\":%u,"
		    "\"path\":\"/proc/self/fd/%d\"}\n", name, at[0], at[1], at[2], at[3], 4 + file);
}

static void
cell(const unsigned char *dots, unsigned w, unsigned h, unsigned x, unsigned y)
{
	int c[2][2][3] = { { { 0 } } }, off[2] = { 0, 0 }, pass, way, i, k, d, v;

	for (pass = 0; pass < 2; pass++)
		for (k = 0; k < 24; k++) {
			i = k % 2;
			d = k / 2 % 4;
			v = dots[((y + d < h ? y + d : h - 1) * w +
			    (x + i < w ? x + i : w - 1)) * 3 + k / 8];
			for (way = 0; way < 2; way++)
				if (pass)
					off[way] += abs(v - c[way][way ? i : d / 2][k / 8] / 4);
				else
					c[way][way ? i : d / 2][k / 8] += v;
		}
	way = off[1] < off[0];
	dprintf(tty, "\033[38;2;%d;%d;%d;48;2;%d;%d;%dm%s", c[way][0][0] / 4, c[way][0][1] / 4,
	    c[way][0][2] / 4, c[way][1][0] / 4, c[way][1][1] / 4, c[way][1][2] / 4,
	    way ? "▌" : "▀");
}

int
screen_puzzle(const void *raw, size_t len, const char *url)
{
	static unsigned char dots[SIDE * SIDE * 3];
	struct winsize s = { 0 };
	unsigned w = 0, h = 0, wide, high, x, y, at;
	int ok;

	clear();
	ioctl(tty, TIOCGWINSZ, &s);
	wide = s.ws_col > SIDE / 2 ? SIDE : s.ws_col * 2;
	high = s.ws_row < 13 ? 0 : s.ws_row > SIDE / 4 ? SIDE : (s.ws_row - 12) * 4;
	ok = raw && wide && high && pixelate(raw, len, wide, high, dots, &w, &h);
	left = s.ws_col > BOX ? (s.ws_col - BOX) / 2 + 1 : 1;
	dprintf(tty, "\033[?1049h\033[2J\033[1;%dH\033[1mclove\033[0m  are you a human?", left);
	wide = (w + 1) / 2;
	high = (h + 3) / 4;
	at = (s.ws_col - wide) / 2;
	for (y = 0; ok && y < h; y += 4) {
		dprintf(tty, "\033[%u;%uH", 3 + y / 4, at + 1);
		for (x = 0; x < w; x += 2)
			cell(dots, w, h, x, y);
		dprintf(tty, "\033[0m");
	}
	field[0] = 2 + (ok ? high + 1 : 0);
	foot = field[0] + 3;
	if (*url)
		dprintf(tty, "\033[%d;1H%.*s", foot + 3, s.ws_col * 2, url);
	dprintf(tty, "\033[%d;%dH\033[2menter goes on, esc goes back\033[0m", foot + 5, left);
	if (ok)
		paint();
	x = wide * (s.ws_xpixel ? s.ws_xpixel / s.ws_col : 8);
	y = high * (s.ws_ypixel ? s.ws_ypixel / s.ws_row : 16);
	if (ok && brush >= 0 && pixelate(raw, len, x < SIDE ? x : SIDE, y < SIDE ? y : SIDE,
	    dots, &w, &h))
		stroke(-1, turn ? "0" : "1", (unsigned[]){ at, 2, wide, high }, dots, w, h);
	return ok;
}

void
screen_back(int n)
{
	for (; n--; field[0]--)
		dprintf(tty, "\033[%d;%dH%*s", field[0], left, BOX, "");
}

void
screen_note(const char *text, int bad)
{
	int i;
	size_t n;

	for (i = 0; i < 3; i++) {
		if ((n = strlen(text)) > BOX)
			for (n = BOX; n && text[n] != ' '; n--)
				;
		n = n || !*text ? n : BOX;
		dprintf(tty, "\033[%d;%dH\033[%sm%.*s\033[0m%*s", foot + i, left,
		    bad ? "38;5;167" : "2", (int)n, text, BOX - (int)n, "");
		text += n + (text[n] == ' ');
	}
}

void
screen_pick(const char *name, int row, int on)
{
	dprintf(tty, "\033[%d;%dH\033[?25l%s %s\033[0m", field[0] + 1 + row, left,
	    on ? "\033[38;5;173;1m>" : " ", name);
}

void
screen_ask(const char *why)
{
	screen_page(why, 1, NULL);
	screen_field("passphrase");
}

void
screen_typed(int n)
{
	n = n < BOX - 18 ? n : BOX - 18;
	dprintf(tty, "\033[%d;%dH%.*s%*s\033[%d;%dH", field[0], field[1], n,
	    "************************", BOX - 18 - n, "", field[0], field[1] + n);
}

void
screen_text(const char *text)
{
	const char *s;
	int n = 0;

	for (s = text; *s; s++)
		n += (*s & 0xc0) != 0x80;
	for (; n > BOX - 13; n--)
		while ((*++text & 0xc0) == 0x80)
			;
	dprintf(tty, "\033[%d;%dH%s%*s\033[%d;%dH", field[0], field[1], text,
	    BOX - 12 - n, "", field[0], field[1] + n);
}

static void
leave(int sig)
{
	screen_close();
	_exit(128 + sig);
}

int
screen_open(void)
{
	struct termios new;

	if (!isatty(0) || !isatty(2) || tcgetattr(0, &old) ||
	    (tty = fcntl(2, F_DUPFD_CLOEXEC, 3)) < 0)
		return 0;
	image = memfd_create("image", MFD_CLOEXEC);
	new = old;
	new.c_iflag &= ~IXON;
	new.c_lflag &= ~(ECHO | ICANON);
	new.c_cc[VMIN] = 1;
	new.c_cc[VTIME] = 0;
	new.c_cc[VSUSP] = new.c_cc[VQUIT] = _POSIX_VDISABLE;
	screen_form = 1;
	signal(SIGINT, leave);
	signal(SIGTERM, leave);
	signal(SIGHUP, leave);
	tcsetattr(0, TCSAFLUSH, &new);
	return 1;
}

void
screen_close(void)
{
	static const char end[] = "\033[2J\033[?25h\033[?1049l";

	if (!screen_form)
		return;
	screen_form = 0;
	clear();
	close(image);
	image = -1;
	(void)!write(tty, end, sizeof end - 1);
	tcsetattr(0, TCSAFLUSH, &old);
	close(tty);
	tty = -1;
	signal(SIGINT, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
}

void
screen_bell(void)
{
	dprintf(tty, "\a");
}

void
screen_lock(void)
{
	struct termios quiet = old;
	int hidden, status;

	if (screen_locked || (hidden = memfd_create("hidden", MFD_CLOEXEC)) < 0)
		return;
	fflush(stdout);
	if ((wire = fcntl(0, F_DUPFD_CLOEXEC, 3)) < 0 || kill(child, SIGSTOP) ||
	    waitpid(child, &status, WUNTRACED) != child || !WIFSTOPPED(status)) {
		kill(child, SIGCONT);
		close(wire);
		close(hidden);
		return;
	}
	clear();
	dup2(tty, 0);
	dup2(hidden, 1);
	close(hidden);
	quiet.c_iflag &= ~IXON;
	quiet.c_lflag &= ~(ECHO | ISIG | ICANON);
	quiet.c_cc[VMIN] = 1;
	quiet.c_cc[VTIME] = 0;
	tcsetattr(tty, TCSAFLUSH, &quiet);
	screen_locked = 1;
	screen_ask("locked");
}

void
screen_unlock(void)
{
	char buf[4096];
	ssize_t n;
	int hidden;

	if (!screen_locked)
		return;
	fflush(stdout);
	dprintf(tty, "\033[2J\033[?1049l");
	screen_locked = 0;
	tcsetattr(tty, TCSAFLUSH, &old);
	hidden = dup(1);
	dup2(wire, 0);
	dup2(wire, 1);
	close(wire);
	kill(child, SIGCONT);
	lseek(hidden, 0, SEEK_SET);
	while ((n = read(hidden, buf, sizeof buf)) > 0)
		fwrite(buf, 1, n, stdout);
	close(hidden);
	puts("f");
}

int
screen_run(const char *run, const char *arg, const char *input)
{
	pid_t p;
	int fd, in, end = 1;

	if (!*run || (p = fork()) < 0)
		return 0;
	if (!p) {
		in = input ? memfd_create("text", 0) : open("/dev/null", O_RDWR);
		if (input && (write(in, input, strlen(input)) < 0 || lseek(in, 0, SEEK_SET)))
			_exit(1);
		dup2(in, 0);
		for (fd = 1; fd < 1024; fd++)
			close(fd);
		if ((input || !fork()) && open("/dev/null", O_RDWR) == 1 && dup(1) == 2)
			execl("/bin/sh", "sh", "-c", run, "sh", arg, (char *)NULL);
		_exit(0);
	}
	waitpid(p, &end, 0);
	return !end;
}

int
screen_read(const char *run, const char *arg, char *out, size_t size)
{
	size_t len = 0;
	ssize_t n = 0;
	pid_t p;
	int fd, pipes[2], end = 1;

	*out = 0;
	if (pipe(pipes))
		return 0;
	if ((p = fork()) < 0) {
		close(pipes[0]);
		close(pipes[1]);
		return 0;
	}
	if (!p) {
		if (dup2(pipes[1], 1) != 1)
			_exit(1);
		for (fd = 0; fd < 1024; fd++)
			if (fd != 1)
				close(fd);
		if (!open("/dev/null", O_RDWR) && dup(0) == 2)
			execl("/bin/sh", "sh", "-c", run, "sh", arg, (char *)NULL);
		_exit(1);
	}
	close(pipes[1]);
	while (len + 1 < size && (n = read(pipes[0], out + len, size - 1 - len)) != 0)
		if (n > 0)
			len += n;
		else if (errno != EINTR)
			break;
	out[len] = 0;
	close(pipes[0]);
	waitpid(p, &end, 0);
	return !end;
}

int
screen_pixels(unsigned char *out, size_t len)
{
	return len <= PICTURE && pread(pixels, out, len, 0) == (ssize_t)len;
}

void
screen_show(const char *where)
{
	static unsigned char raw[SIDE * SIDE * 3];
	unsigned at[4], wide, high;
	size_t len;

	if (*where)
		paint();
	if (brush < 0)
		return;
	if (sscanf(where, "%u %u %u %u %u %u", at, at + 1, at + 2, at + 3, &wide, &high) == 6 &&
	    wide && high && wide <= SIDE && high <= SIDE && (len = wide * high * 3) &&
	    pread(pixels, raw, len, 0) == (ssize_t)len)
		stroke(-1, turn ? "0" : "1", at, raw, wide, high);
	dprintf(brush, "{\"action\":\"remove\",\"identifier\":\"%d\"}\n", turn);
	turn = !turn;
}

static void
push(void)
{
	static const unsigned char raw[FACE * FACE * 3];
	unsigned at[4] = { drawn.ws_col + 2, 0, FACE, FACE };

	if (brush >= 0)
		stroke(SLOTS, "push", at, raw, FACE, FACE);
}

void
screen_face(const char *where)
{
	unsigned char raw[FACE * FACE * 3];
	unsigned n, at[4];
	char name[16];
	int all = sscanf(where, "%u %u %u %u %u", &n, at, at + 1, at + 2, at + 3);

	if (!*where) {
		push();
		return;
	}
	if (all < 1 || n >= SLOTS)
		return;
	if (all == 5)
		paint();
	if (brush < 0)
		return;
	snprintf(name, sizeof name, "face%u", n);
	if (all < 5)
		dprintf(brush, "{\"action\":\"remove\",\"identifier\":\"%s\"}\n", name);
	else if (pread(pixels, raw, sizeof raw, (SIDE * SIDE + n * FACE * FACE) * 3) ==
	    (ssize_t)sizeof raw)
		stroke(n, name, at, raw, FACE, FACE);
}
