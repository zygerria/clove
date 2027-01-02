#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <arpa/nameser.h>
#include <resolv.h>
#include <poll.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "config.h"
#include "net.h"

char net_error[256];
static int session = -1, warm = -1, tor;
static char called[40];
static char circuit[33];
static char chosen[22];

static int
fail(int fd, const char *why)
{
	snprintf(net_error, sizeof net_error, "%s", why);
	if (fd >= 0)
		close(fd);
	return -1;
}

int
net_valid(const char *host)
{
	size_t n = strlen(host);

	return n && n < 254 && host[0] != '.' && host[n - 1] != '.' &&
	    !host[strspn(host, "abcdefghijklmnopqrstuvwxyz"
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")];
}

int
net_i2p(const char *host)
{
	size_t n = strlen(host);

	return n > 4 && !strcasecmp(host + n - 4, ".i2p");
}

int
net_onion(const char *host)
{
	size_t n = strlen(host);

	return n > 6 && !strcasecmp(host + n - 6, ".onion");
}

int
net_tor(int on)
{
	int was = tor;

	if (on >= 0)
		tor = on;
	return was;
}

void
net_patience(int fd, int seconds)
{
	struct timeval tv = { .tv_sec = seconds ? seconds : timeout };

	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

static int
tcp(const char *host, const char *port)
{
	struct addrinfo hints = { .ai_socktype = SOCK_STREAM }, *res, *p;
	int fd = -1;

	if (getaddrinfo(host, port, &hints, &res))
		return fail(-1, "address not found");
	for (p = res; p; p = p->ai_next) {
		if ((fd = socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC,
		    p->ai_protocol)) < 0)
			continue;
		net_patience(fd, 15);
		if (!connect(fd, p->ai_addr, p->ai_addrlen)) {
			net_patience(fd, 0);
			break;
		}
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	return fd < 0 ? fail(-1, "connection refused or timed out") : fd;
}

static int
put(int fd, const void *buf, size_t n)
{
	return send(fd, buf, n, MSG_NOSIGNAL) == (ssize_t)n;
}

static int
get(int fd, void *buf, size_t n)
{
	return recv(fd, buf, n, MSG_WAITALL) == (ssize_t)n;
}

static int
replied(int fd, char *reply, size_t size)
{
	size_t n = 0;

	while (n < size - 1 && get(fd, reply + n, 1) && reply[n] != '\n')
		n++;
	reply[n] = 0;
	return strstr(reply, " RESULT=OK") != NULL;
}

static int
ask(int fd, const char *cmd, char *reply, size_t size)
{
	return put(fd, cmd, strlen(cmd)) && replied(fd, reply, size);
}

static int
sam_open(char *reply, size_t size)
{
	int fd = tcp("127.0.0.1", sam_port);

	if (fd < 0)
		return fail(-1, "i2p is not running, or its sam bridge is off. calls need it");
	if (!ask(fd, "HELLO VERSION MIN=3.1 MAX=3.3\n", reply, size))
		return fail(fd, "the i2p router refused sam");
	return fd;
}

static int
sam_session(void)
{
	char cmd[512], reply[4096];
	int fd;

	if ((fd = sam_open(reply, sizeof reply)) < 0)
		return 0;
	snprintf(cmd, sizeof cmd, "SESSION CREATE STYLE=STREAM ID=c%ld "
	    "DESTINATION=TRANSIENT SIGNATURE_TYPE=7 "
	    "i2cp.leaseSetEncType=6,4 inbound.quantity=%s "
	    "outbound.quantity=%s\n", (long)getpid(), tunnels, tunnels);
	if (!ask(fd, cmd, reply, sizeof reply)) {
		fail(fd, "the i2p router made no session");
		return 0;
	}
	session = fd;
	return 1;
}

static int
sam_connect(const char *host, const char *port)
{
	char cmd[2048], reply[4096], *dest;
	int fd, tries, ok, fresh = session < 0;

	if (fresh && !sam_session())
		return -1;
	snprintf(cmd, sizeof cmd, "NAMING LOOKUP NAME=%s\n", host);
	for (tries = 0;; tries++) {
		if ((fd = sam_open(reply, sizeof reply)) < 0)
			return -1;
		ok = ask(fd, cmd, reply, sizeof reply);
		close(fd);
		if (ok)
			break;
		if (tries == 5)
			return fail(-1, "i2p name not found");
		sleep(5);
	}
	if (!(dest = strstr(reply, " VALUE=")))
		return fail(-1, "bad answer from the i2p router");
	dest += 7;
	dest[strcspn(dest, " \r")] = 0;
	if (snprintf(cmd, sizeof cmd, "STREAM CONNECT ID=c%ld DESTINATION=%s "
	    "SILENT=false TO_PORT=%s\n", (long)getpid(), dest, port) >= (int)sizeof cmd)
		return fail(-1, "i2p address too long");
	if ((fd = sam_open(reply, sizeof reply)) < 0)
		return -1;
	if (ask(fd, cmd, reply, sizeof reply))
		return fd;
	if (strstr(reply, "INVALID_ID")) {
		close(session);
		session = -1;
		if (!fresh) {
			close(fd);
			return sam_connect(host, port);
		}
	}
	return fail(fd, *reply ? reply : "no answer from the i2p router");
}

int
net_warm(int on)
{
	static int made;
	char cmd[512], reply[4096];
	int fd;

	if (on == (warm >= 0))
		return 1;
	if (!on) {
		close(warm);
		warm = -1;
		return 1;
	}
	if ((fd = sam_open(reply, sizeof reply)) < 0)
		return 0;
	snprintf(called, sizeof called, "s%ld-%d", (long)getpid(), ++made);
	snprintf(cmd, sizeof cmd, "SESSION CREATE STYLE=STREAM ID=%s "
	    "DESTINATION=TRANSIENT SIGNATURE_TYPE=7 "
	    "i2cp.leaseSetEncType=6,4 inbound.quantity=%s "
	    "outbound.quantity=%s\n", called, tunnels, tunnels);
	if (!put(fd, cmd, strlen(cmd)))
		return fail(fd, "the i2p router made no session") > 0;
	warm = fd;
	return 1;
}

int
net_warmed(void)
{
	return warm;
}

int
net_listen(char *out, size_t size)
{
	static const char me[] = "NAMING LOOKUP NAME=ME\n";
	char reply[4096], *p;

	if (!net_warm(1))
		return 0;
	if (put(warm, me, sizeof me - 1))
		while (replied(warm, reply, sizeof reply)) {
			if (strncmp(reply, "NAMING", 6) || !(p = strstr(reply, " VALUE=")))
				continue;
			p += 7;
			p[strcspn(p, " \r")] = 0;
			if (strlen(p) >= size)
				return fail(-1, "i2p address too long") > 0;
			strcpy(out, p);
			return 1;
		}
	(void)net_warm(0);
	return fail(-1, "the i2p router made no session") > 0;
}

int
net_accept(void)
{
	char cmd[128], reply[4096];
	int fd;

	if ((fd = sam_open(reply, sizeof reply)) < 0)
		return -1;
	snprintf(cmd, sizeof cmd, "STREAM ACCEPT ID=%s SILENT=false\n", called);
	if (!ask(fd, cmd, reply, sizeof reply))
		return fail(fd, *reply ? reply : "no answer from the i2p router");
	return fd;
}

int
net_meet(const char *dest)
{
	char cmd[2048], reply[4096];
	int fd;

	if (!*dest || dest[strspn(dest, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
	    "0123456789-~=")])
		return -1;
	if (snprintf(cmd, sizeof cmd, "STREAM CONNECT ID=%s DESTINATION=%s SILENT=false\n",
	    called, dest) >= (int)sizeof cmd)
		return fail(-1, "i2p address too long");
	if ((fd = sam_open(reply, sizeof reply)) < 0)
		return -1;
	if (!ask(fd, cmd, reply, sizeof reply))
		return fail(fd, *reply ? reply : "no answer from the i2p router");
	return fd;
}

void
net_forget(void)
{
	session = -1;
	*circuit = 0;
}

int
net_packet_port(void)
{
	return atoi(packet_port);
}

int
net_packets(int number, char *head, size_t max, char *dest, size_t size)
{
	struct sockaddr_in in = { .sin_family = AF_INET };
	socklen_t len = sizeof in;
	char cmd[512], reply[4096], *p;
	int fd, udp;

	in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if ((udp = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0 ||
	    bind(udp, (struct sockaddr *)&in, sizeof in) ||
	    getsockname(udp, (struct sockaddr *)&in, &len))
		return fail(udp, "no packet socket");
	if ((fd = sam_open(reply, sizeof reply)) < 0) {
		close(udp);
		return -1;
	}
	snprintf(cmd, sizeof cmd, "SESSION CREATE STYLE=RAW ID=v%ld-%d "
	    "DESTINATION=TRANSIENT SIGNATURE_TYPE=7 HOST=127.0.0.1 PORT=%d "
	    "i2cp.leaseSetEncType=6,4 inbound.quantity=%s outbound.quantity=%s\n",
	    (long)getpid(), number, ntohs(in.sin_port), call_tunnels, call_tunnels);
	if (!ask(fd, cmd, reply, sizeof reply) ||
	    !ask(fd, "NAMING LOOKUP NAME=ME\n", reply, sizeof reply) ||
	    !(p = strstr(reply, " VALUE="))) {
		close(udp);
		return fail(fd, "the i2p router made no session for the call");
	}
	p += 7;
	p[strcspn(p, " \r")] = 0;
	if (snprintf(dest, size, "%s", p) >= (int)size ||
	    snprintf(head, max, "3.0 v%ld-%d", (long)getpid(), number) >= (int)max) {
		close(udp);
		return fail(fd, "i2p address too long");
	}
	return udp;
}

int
net_address(struct sockaddr_in *out, const char *s)
{
	char ip[16];
	const char *p = strchr(s, ':');
	unsigned long a, port;

	memset(out, 0, sizeof *out);
	if (!p || (size_t)(p - s) >= sizeof ip || strlen(p + 1) > 5 || !p[1] ||
	    p[1 + strspn(p + 1, "0123456789")])
		return 0;
	memcpy(ip, s, p - s);
	ip[p - s] = 0;
	port = strtoul(p + 1, NULL, 10);
	if (inet_pton(AF_INET, ip, &out->sin_addr) != 1 || !port || port > 65535)
		return 0;
	out->sin_family = AF_INET;
	out->sin_port = htons(port);
	a = ntohl(out->sin_addr.s_addr);
	return a >> 24 != 0 && a >> 24 != 10 && a >> 24 != 127 && a >> 28 < 14 &&
	    a >> 16 != 0xa9fe && a >> 16 != 0xc0a8 && a >> 20 != 0xac1 &&
	    a >> 22 != 0x191;
}

const char *
net_stun_now(void)
{
	return *chosen ? chosen : stun;
}

int
net_stun(const char *addr)
{
	struct sockaddr_in to;

	if (*addr && (strlen(addr) >= sizeof chosen || !net_address(&to, addr)))
		return 0;
	strcpy(chosen, addr);
	return 1;
}

int
net_direct_ready(void)
{
	struct sockaddr_in to;

	return net_address(&to, net_stun_now());
}

int
net_relay(struct sockaddr_in *out, const char *host, const char *port)
{
	struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_DGRAM }, *res;
	char ip[INET_ADDRSTRLEN], at[32];
	int ok;

	if (tor || net_i2p(host) || net_onion(host) || !net_valid(host))
		return fail(-1, "the relay of your server has an address clove can't use") > 0;
	if (getaddrinfo(host, port, &hints, &res))
		return fail(-1, "the relay of your server was not found") > 0;
	ok = inet_ntop(AF_INET, &((struct sockaddr_in *)res->ai_addr)->sin_addr, ip, sizeof ip) &&
	    snprintf(at, sizeof at, "%s:%s", ip, port) < (int)sizeof at && net_address(out, at);
	freeaddrinfo(res);
	return ok || fail(-1, "the relay of your server has no public address") > 0;
}

int
net_direct(char *out, size_t size)
{
	unsigned char q[20] = { 0, 1, 0, 0, 0x21, 0x12, 0xa4, 0x42 }, r[1500], *p;
	struct sockaddr_in to, from;
	struct pollfd w;
	socklen_t len;
	ssize_t n;
	size_t part;
	int fd, i, mixed;

	if (!net_address(&to, net_stun_now()))
		return fail(-1, "no stun server set");
	if (RAND_bytes(q + 8, 12) != 1 ||
	    (fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0)
		return fail(-1, "no packet socket");
	for (i = 0; i < 10; i++) {
		sendto(fd, q, sizeof q, 0, (struct sockaddr *)&to, sizeof to);
		w.fd = fd;
		w.events = POLLIN;
		if (poll(&w, 1, 1000) <= 0)
			continue;
		len = sizeof from;
		n = recvfrom(fd, r, sizeof r, 0, (struct sockaddr *)&from, &len);
		if (n < 20 || from.sin_addr.s_addr != to.sin_addr.s_addr ||
		    from.sin_port != to.sin_port || r[0] != 1 || r[1] != 1 ||
		    memcmp(r + 4, q + 4, 16))
			continue;
		for (p = r + 20; r + n - p >= 12; p += 4 + part) {
			part = ((p[2] << 8 | p[3]) + 3) & ~3;
			mixed = p[0] == 0 && p[1] == 0x20;
			if ((mixed || (p[0] == 0 && p[1] == 1)) && p[5] == 1 && part >= 8) {
				if (mixed)
					for (i = 0; i < 6; i++)
						p[6 + i] ^= i < 2 ? q[4 + i] : q[2 + i];
				snprintf(out, size, "%d.%d.%d.%d:%d", p[8], p[9], p[10], p[11],
				    p[6] << 8 | p[7]);
				return net_address(&from, out) ? fd :
				    fail(fd, "the stun server gave no public address");
			}
			if (part + 4 > (size_t)(r + n - p))
				break;
		}
		return fail(fd, "the stun server gave no address");
	}
	return fail(fd, "the stun server does not answer");
}

static int
login(int fd)
{
	unsigned char raw[16], buf[100];
	int i, n;

	if (!*circuit) {
		if (RAND_bytes(raw, sizeof raw) != 1)
			return 0;
		for (i = 0; i < 16; i++)
			sprintf(circuit + i * 2, "%02x", raw[i]);
	}
	n = snprintf((char *)buf, sizeof buf, "\1%c%s\5clove", (int)strlen(circuit), circuit);
	return put(fd, buf, n) && get(fd, buf, 2) && !buf[1];
}

static int
socks_connect(const char *host, const char *port, int over)
{
	unsigned char buf[300] = { 5, 1, over ? 2 : 0 };
	size_t n = strlen(host);
	unsigned p;
	int fd;

	if (sscanf(port, "%u", &p) != 1 || p > 65535)
		return fail(-1, "bad port");
	if ((fd = tcp("127.0.0.1", over ? tor_port : socks_port)) < 0)
		return fail(-1, over ? "tor is not running, start it. clove does not connect without it" :
		    "i2p is not running, start i2pd");
	if (!put(fd, buf, 3) || !get(fd, buf, 2) || buf[0] != 5 || buf[1] != (over ? 2 : 0) ||
	    (over && !login(fd)))
		return fail(fd, over ? "tor refused" : "the socks proxy refused");
	memcpy(buf, "\5\1\0\3", 4);
	buf[4] = n;
	memcpy(buf + 5, host, n);
	buf[5 + n] = p >> 8;
	buf[6 + n] = p & 255;
	if (!put(fd, buf, 7 + n) || !get(fd, buf, 5) || buf[1])
		return fail(fd, over ? "the server can't be reached over tor, some servers don't allow it" :
		    "the server can't be reached over i2p. after a start i2p needs some minutes");
	n = buf[3] == 1 ? 5 : buf[3] == 4 ? 17 : buf[4] + 2;
	if (!get(fd, buf, n))
		return fail(fd, "the socks proxy hung up");
	return fd;
}

static int
records(const char *name, unsigned char *out, int size)
{
	unsigned char q[600];
	int fd, n;

	if (!tor)
		return res_query(name, ns_c_in, ns_t_srv, out, size);
	if ((n = res_mkquery(ns_o_query, name, ns_c_in, ns_t_srv, NULL, 0, NULL, q + 2,
	    sizeof q - 2)) < 0 || (fd = socks_connect(resolver, "53", 1)) < 0)
		return -1;
	net_patience(fd, 20);
	q[0] = n >> 8;
	q[1] = n & 255;
	n = put(fd, q, n + 2) && get(fd, out, 2) ? out[0] << 8 | out[1] : 0;
	if (n < 12 || n > size || !get(fd, out, n) || memcmp(out, q + 2, 2))
		n = -1;
	close(fd);
	return n;
}

int
net_places(const char *domain, struct place *out, int max)
{
	static const char *const kind[] = { "_xmpps-client", "_xmpp-client" };
	unsigned char all[8192];
	const unsigned char *p;
	char name[300];
	struct place one;
	ns_msg m;
	ns_rr rr;
	int i, k, len, at, n = 0;

	if (net_i2p(domain) || net_onion(domain))
		return 0;
	for (k = 0; k < 2; k++) {
		snprintf(name, sizeof name, "%s._tcp.%s.", kind[k], domain);
		if ((len = records(name, all, sizeof all)) < 0 ||
		    ns_initparse(all, len < (int)sizeof all ? len : (int)sizeof all, &m))
			continue;
		for (i = 0; i < ns_msg_count(m, ns_s_an); i++) {
			if (ns_parserr(&m, ns_s_an, i, &rr) || ns_rr_type(rr) != ns_t_srv ||
			    ns_rr_rdlen(rr) < 7)
				continue;
			p = ns_rr_rdata(rr);
			if (dn_expand(ns_msg_base(m), ns_msg_end(m), p + 6, one.host,
			    sizeof one.host) < 0 || !net_valid(one.host) || net_i2p(one.host))
				continue;
			one.order = p[0] << 8 | p[1];
			one.tls = !k;
			snprintf(one.port, sizeof one.port, "%d", p[4] << 8 | p[5]);
			for (at = n; at && out[at - 1].order > one.order; at--)
				if (at < max)
					out[at] = out[at - 1];
			if (at < max)
				out[at] = one;
			n += n < max;
		}
	}
	return n;
}

int
net_connect(const char *host, const char *port, int route)
{
	if (!net_valid(host))
		return fail(-1, "bad host name");
	if (net_i2p(host) != (route != DIRECT))
		return fail(-1, "wrong route for this host");
	return route == SAM ? sam_connect(host, port) :
	    route == SOCKS ? socks_connect(host, port, 0) :
	    tor || net_onion(host) ? socks_connect(host, port, 1) : tcp(host, port);
}
