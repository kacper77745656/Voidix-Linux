/* vtime: keeps the clock right with Network Time Security (NTS, RFC 8915):
   a TLS 1.3 key exchange (NTS-KE) with each time server, checked against
   the system CA list, then NTP packets authenticated with AES-SIV, so the
   time can't be faked by the network. It runs when the computer gets a
   network address and every 12 hours, never constantly. With two servers
   it uses both and refuses to change the clock if they disagree. The
   result is written back to the hardware clock in UK local time.

   Runs as its own user with only the set-the-clock capability (and the
   hardware clock device handed to it by vinit).
     vtime [--server HOST[=IP][:PORT]]... [--ca FILE] [--once] [--dry-run]
   (=IP connects to that address but checks the certificate for HOST;
    --once and --dry-run are for tests.) */
#define _GNU_SOURCE
#include "aes_siv.h"
#include "clock.h"
#include "netlink.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/rtc.h>
#include <linux/rtnetlink.h>
#include <math.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <netdb.h>
#include <poll.h>
#include <psa/crypto.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define CA_FILE      "/usr/share/ca-certificates/cacert.pem"
#define KE_PORT      4460
#define AEAD_SIV     15
#define NTP_UNIX     2208988800LL   /* seconds from 1900 to 1970 */
#define SAMPLES      3
#define EVERY_S      (12 * 3600)
/* Default servers (Netnod, Sweden; PTB, Germany). */
#ifndef VTIME_SERVER1
#define VTIME_SERVER1 "nts.netnod.se"
#endif
#ifndef VTIME_SERVER2
#define VTIME_SERVER2 "ptbtime1.ptb.de"
#endif

struct server { char name[256]; char ip[256]; int port; };
static struct server servers[4];
static int nservers;
static const char *ca_file = CA_FILE;
static int once, dry_run;
static mbedtls_x509_crt ca;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static double now_real(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static long long now_boot(void)
{
	struct timespec t;
	clock_gettime(CLOCK_BOOTTIME, &t);
	return t.tv_sec;
}

static int random_bytes(void *p, size_t n) { return psa_generate_random(p, n) == PSA_SUCCESS ? 0 : -1; }

static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void put16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

/* ---- connections ---------------------------------------------------------- */

static int tcp_connect(const char *host, int port)
{
	char ps[8];
	snprintf(ps, sizeof ps, "%d", port);
	struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM, .ai_flags = AI_ADDRCONFIG }, *res, *ai;
	int r = getaddrinfo(host, ps, &hints, &res);
	if (r) { say("%s: cannot look up the name (%s)", host, gai_strerror(r)); return -1; }
	int fd = -1;
	for (ai = res; ai; ai = ai->ai_next) {
		fd = socket(ai->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (fd < 0) continue;
		if (connect(fd, ai->ai_addr, ai->ai_addrlen) && errno != EINPROGRESS) { close(fd); fd = -1; continue; }
		struct pollfd p = { fd, POLLOUT, 0 };
		int err = 0;
		socklen_t l = sizeof err;
		if (poll(&p, 1, 5000) == 1 && !getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &l) && !err) break;
		close(fd);
		fd = -1;
	}
	freeaddrinfo(res);
	if (fd < 0) { say("%s: cannot connect", host); return -1; }
	fcntl(fd, F_SETFL, 0);
	struct timeval tv = { 10, 0 };
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	return fd;
}

static int bio_send(void *ctx, const unsigned char *b, size_t n)
{
	ssize_t r = send(*(int *)ctx, b, n, MSG_NOSIGNAL);
	return r < 0 ? MBEDTLS_ERR_NET_SEND_FAILED : (int)r;
}

static int bio_recv(void *ctx, unsigned char *b, size_t n)
{
	ssize_t r = recv(*(int *)ctx, b, n, 0);
	if (r < 0) return errno == EAGAIN ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_NET_RECV_FAILED;
	return r ? (int)r : MBEDTLS_ERR_NET_CONN_RESET;
}

/* While the clock is only a lower bound of the real time (net/clock.h), a
   certificate that looks "not valid yet" can't be judged by it: accept it.
   Expired still counts, and the chain and the name are always checked. */
static int verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
	(void)ctx; (void)crt; (void)depth;
	if (clock_unsure()) *flags &= ~MBEDTLS_X509_BADCERT_FUTURE;
	return 0;
}

/* ---- NTS key exchange ----------------------------------------------------- */

struct nts {
	uint8_t c2s[32], s2c[32];
	uint8_t cookie[8][256]; size_t cookie_len[8]; int ncookies;
	char ntp_host[256]; int ntp_port;
};

static int ntske(const struct server *sv, struct nts *n)
{
	memset(n, 0, sizeof *n);
	int fd = tcp_connect(sv->ip[0] ? sv->ip : sv->name, sv->port);
	if (fd < 0) return -1;
	mbedtls_ssl_config conf;
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config_init(&conf);
	mbedtls_ssl_init(&ssl);
	static const char *alpn[] = { "ntske/1", NULL };
	int ret = -1, r;
	if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) goto out;
	mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
	mbedtls_ssl_conf_verify(&conf, verify_cb, NULL);
	mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_3);   /* NTS requires TLS 1.3 */
	mbedtls_ssl_conf_max_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_3);
	mbedtls_ssl_conf_session_tickets(&conf, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
	if (mbedtls_ssl_conf_alpn_protocols(&conf, alpn)) goto out;
	if (mbedtls_ssl_setup(&ssl, &conf) || mbedtls_ssl_set_hostname(&ssl, sv->name)) goto out;
	mbedtls_ssl_set_bio(&ssl, &fd, bio_send, bio_recv, NULL);
	if ((r = mbedtls_ssl_handshake(&ssl))) {
		uint32_t f = mbedtls_ssl_get_verify_result(&ssl);
		if (f && f != (uint32_t)-1) say("%s: certificate not accepted (flags %#x)", sv->name, (unsigned)f);
		else say("%s: TLS handshake failed (%d)", sv->name, r);
		goto out;
	}
	const char *proto = mbedtls_ssl_get_alpn_protocol(&ssl);
	if (!proto || strcmp(proto, "ntske/1")) { say("%s: not an NTS server", sv->name); goto out; }
	/* Request: NTPv4, AES-SIV-CMAC-256, end. */
	static const uint8_t req[] = { 0x80, 1, 0, 2, 0, 0,  0x80, 4, 0, 2, 0, AEAD_SIV,  0x80, 0, 0, 0 };
	if (mbedtls_ssl_write(&ssl, req, sizeof req) != (int)sizeof req) { say("%s: write failed", sv->name); goto out; }
	static uint8_t buf[16384];
	size_t len = 0;
	int ok_proto = 0, ok_aead = 0, done = 0;
	while (!done) {
		r = mbedtls_ssl_read(&ssl, buf + len, sizeof buf - len);
		if (r == MBEDTLS_ERR_SSL_WANT_READ) continue;
		/* A TLS 1.3 server may send a session ticket first; Mbed TLS reports it even with tickets off. Read on: as
		   "cut short (-31488)" it failed every key exchange with Netnod, so only PTB's time was ever used. */
		if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
		if (r <= 0) { say("%s: key exchange cut short (%d)", sv->name, r); goto out; }
		len += r;
		size_t off = 0;
		while (!done && len - off >= 4 && len - off >= 4 + get16(buf + off + 2)) {
			unsigned type = get16(buf + off) & 0x7fff, crit = buf[off] >> 7, bl = get16(buf + off + 2);
			const uint8_t *b = buf + off + 4;
			switch (type) {
			case 0: done = 1; break;
			case 1: for (unsigned i = 0; i + 1 < bl; i += 2) ok_proto |= get16(b + i) == 0; break;
			case 2: say("%s: server reported error %u", sv->name, bl >= 2 ? get16(b) : 0); goto out;
			case 3: say("%s: server warning %u", sv->name, bl >= 2 ? get16(b) : 0); goto out;
			case 4: for (unsigned i = 0; i + 1 < bl; i += 2) ok_aead |= get16(b + i) == AEAD_SIV; break;
			case 5:
				if (n->ncookies < 8 && bl && bl <= sizeof n->cookie[0]) {
					memcpy(n->cookie[n->ncookies], b, bl);
					n->cookie_len[n->ncookies++] = bl;
				}
				break;
			case 6:
				if (bl && bl < sizeof n->ntp_host) { memcpy(n->ntp_host, b, bl); n->ntp_host[bl] = 0; }
				break;
			case 7: if (bl == 2) n->ntp_port = get16(b); break;
			default:
				if (crit) { say("%s: unknown critical record %u", sv->name, type); goto out; }
			}
			off += 4 + bl;
		}
		memmove(buf, buf + off, len - off);
		len -= off;
		if (len == sizeof buf) goto out;
	}
	if (!ok_proto || !ok_aead || !n->ncookies) { say("%s: key exchange incomplete", sv->name); goto out; }
	uint8_t ctx[5] = { 0, 0, 0, AEAD_SIV, 0 };
	static const char label[] = "EXPORTER-network-time-security";
	if (mbedtls_ssl_export_keying_material(&ssl, n->c2s, 32, label, sizeof label - 1, ctx, 5, 1)) goto out;
	ctx[4] = 1;
	if (mbedtls_ssl_export_keying_material(&ssl, n->s2c, 32, label, sizeof label - 1, ctx, 5, 1)) goto out;
	mbedtls_ssl_close_notify(&ssl);
	ret = 0;
out:
	mbedtls_ssl_free(&ssl);
	mbedtls_ssl_config_free(&conf);
	close(fd);
	return ret;
}

/* ---- authenticated NTP ---------------------------------------------------- */

static double ntp_time(const uint8_t *p, double near)
{
	/* Seconds since 1900 wrap in 2036; take the era closest to our clock. */
	uint32_t s = get32(p);
	long long base = (long long)near + NTP_UNIX;
	long long full = base + (int32_t)(s - (uint32_t)base);
	return (double)(full - NTP_UNIX) + get32(p + 4) / 4294967296.0;
}

struct sample { double offset, delay; };

static int ntp_query(int fd, const struct nts *n, int ci, const char *name, struct sample *out)
{
	uint8_t pkt[48 + 36 + 4 + 260 + 40], uid[32], nonce[16], xmit[8], tag[16];
	memset(pkt, 0, 48);
	pkt[0] = 0x23;                                  /* version 4, client */
	if (random_bytes(xmit, 8) || random_bytes(uid, 32) || random_bytes(nonce, 16)) return -1;
	memcpy(pkt + 40, xmit, 8);                      /* random, so it says nothing about our clock */
	size_t off = 48;
	put16(pkt + off, 0x0104); put16(pkt + off + 2, 36);            /* unique identifier */
	memcpy(pkt + off + 4, uid, 32);
	off += 36;
	size_t cl = n->cookie_len[ci], padded = (cl + 3) & ~(size_t)3;
	put16(pkt + off, 0x0204); put16(pkt + off + 2, 4 + padded);   /* cookie */
	memset(pkt + off + 4, 0, padded);
	memcpy(pkt + off + 4, n->cookie[ci], cl);
	off += 4 + padded;
	if (aes_siv_seal(n->c2s, pkt, off, nonce, 16, NULL, 0, tag)) return -1;
	put16(pkt + off, 0x0404); put16(pkt + off + 2, 40);            /* authenticator */
	put16(pkt + off + 4, 16); put16(pkt + off + 6, 16);
	memcpy(pkt + off + 8, nonce, 16);
	memcpy(pkt + off + 24, tag, 16);
	off += 40;
	double t1 = now_real();
	if (send(fd, pkt, off, 0) != (ssize_t)off) return -1;
	uint8_t r[2048];
	for (;;) {
		struct pollfd p = { fd, POLLIN, 0 };
		double left = 3.0 - (now_real() - t1);
		if (left <= 0 || poll(&p, 1, (int)(left * 1000) + 1) != 1) { say("%s: no answer", name); return -1; }
		ssize_t k = recv(fd, r, sizeof r, 0);
		double t4 = now_real();
		if (k < 48 || (r[0] & 7) != 4 || memcmp(r + 24, xmit, 8)) continue;   /* not the answer to this */
		if (r[1] == 0) {
			say("%s: refused (%.4s)", name, (const char *)r + 12);
			return -1;
		}
		/* Extension fields: our identifier, then the authenticator. */
		size_t o = 48;
		int uid_ok = 0, auth_ok = 0;
		while (o + 4 <= (size_t)k && !auth_ok) {
			unsigned type = get16(r + o), len = get16(r + o + 2);
			if (len < 4 || len % 4 || o + len > (size_t)k) break;
			if (type == 0x0104 && len == 36 && !memcmp(r + o + 4, uid, 32)) uid_ok = 1;
			if (type == 0x0404 && len >= 8) {
				unsigned nl = get16(r + o + 4), cln = get16(r + o + 6);
				size_t np = (nl + 3) & ~3u, cp = (cln + 3) & ~3u;
				if (8 + np + cp > len || cln < 16) break;
				static uint8_t plain[2048];
				if (aes_siv_open(n->s2c, r, o, r + o + 8, nl, r + o + 8 + np, cln, plain)) {
					say("%s: answer failed authentication", name);
					return -1;
				}
				auth_ok = 1;
			}
			o += len;
		}
		if (!uid_ok || !auth_ok) { say("%s: answer not authenticated", name); return -1; }
		int li = r[0] >> 6, stratum = r[1];
		double root = ((get32(r + 4) / 65536.0) / 2) + get32(r + 8) / 65536.0;
		if (li == 3 || stratum > 15 || root > 1.0) { say("%s: server not synchronised", name); return -1; }
		double t2 = ntp_time(r + 32, t1), t3 = ntp_time(r + 40, t1);
		out->offset = ((t2 - t1) + (t3 - t4)) / 2;
		out->delay = (t4 - t1) - (t3 - t2);
		if (out->delay < 0 || out->delay > 2) { say("%s: odd round trip %.3f s", name, out->delay); return -1; }
		return 0;
	}
}

static int udp_connect(const char *host, int port)
{
	char ps[8];
	snprintf(ps, sizeof ps, "%d", port);
	struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_DGRAM, .ai_flags = AI_ADDRCONFIG }, *res;
	if (getaddrinfo(host, ps, &hints, &res)) return -1;
	int fd = socket(res->ai_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen)) { close(fd); fd = -1; }
	freeaddrinfo(res);
	return fd;
}

/* One server: key exchange, then a few samples; the one with the shortest
   round trip wins. */
static int measure(const struct server *sv, struct sample *best)
{
	static struct nts n;
	if (ntske(sv, &n)) return -1;
	const char *host = n.ntp_host[0] ? n.ntp_host : sv->ip[0] ? sv->ip : sv->name;
	int fd = udp_connect(host, n.ntp_port ? n.ntp_port : 123);
	if (fd < 0) { say("%s: cannot reach its time service", sv->name); memset(&n, 0, sizeof n); return -1; }
	int got = 0;
	for (int i = 0; i < SAMPLES && i < n.ncookies; i++) {
		struct sample s;
		if (i) sleep(2);                         /* be polite to public servers */
		if (ntp_query(fd, &n, i, sv->name, &s)) continue;
		if (!got || s.delay < best->delay) *best = s;
		got++;
	}
	close(fd);
	memset(&n, 0, sizeof n);
	if (got) say("%s: offset %+.3f s (round trip %.0f ms, %d sample%s)", sv->name, best->offset, best->delay * 1000,
		     got, got == 1 ? "" : "s");
	return got ? 0 : -1;
}

/* ---- the clocks ------------------------------------------------------------ */

static void write_rtc(void)
{
	int fd = open("/dev/rtc0", O_RDONLY | O_CLOEXEC);
	if (fd < 0) { say("hardware clock: %s", strerror(errno)); return; }
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	struct timespec wait = { 0, 1000000000L - t.tv_nsec };    /* to the next full second */
	nanosleep(&wait, NULL);
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);                                   /* UK local time (TZ from vinit) */
	struct rtc_time r = { .tm_sec = tm.tm_sec, .tm_min = tm.tm_min, .tm_hour = tm.tm_hour, .tm_mday = tm.tm_mday,
			      .tm_mon = tm.tm_mon, .tm_year = tm.tm_year, .tm_wday = tm.tm_wday, .tm_yday = tm.tm_yday };
	if (ioctl(fd, RTC_SET_TIME, &r)) say("hardware clock: %s", strerror(errno));
	else say("hardware clock set to %04d-%02d-%02d %02d:%02d:%02d (%s)", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
		 tm.tm_hour, tm.tm_min, tm.tm_sec, tm.tm_isdst > 0 ? "BST" : "GMT");
	close(fd);
}

/* Keep the checked time for the next start-up (vinit never sets the clock
   earlier), and tell vdns and ourselves that the clock is right now. */
static void save_time(void)
{
	char tmp[sizeof CLOCK_SAVED + 8];
	snprintf(tmp, sizeof tmp, "%s.new", CLOCK_SAVED);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	char line[32];
	int n = snprintf(line, sizeof line, "%lld\n", (long long)time(NULL));
	if (fd < 0 || write(fd, line, n) != n || fsync(fd) || rename(tmp, CLOCK_SAVED)) say("cannot save the time: %s", strerror(errno));
	if (fd >= 0) close(fd);
	fd = open(CLOCK_SYNCED, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	if (fd >= 0) close(fd);
}

static void apply(double offset)
{
	if (dry_run) { say("dry run: would correct the clock by %+.3f s", offset); return; }
	if (fabs(offset) >= 0.1) {
		struct timespec t;
		clock_gettime(CLOCK_REALTIME, &t);
		double s = t.tv_sec + t.tv_nsec / 1e9 + offset;
		t.tv_sec = (time_t)floor(s);
		t.tv_nsec = (long)((s - floor(s)) * 1e9);
		if (clock_settime(CLOCK_REALTIME, &t)) { say("cannot set the clock: %s", strerror(errno)); return; }
		say("clock corrected by %+.3f s", offset);
	} else {
		struct timeval tv = { (time_t)floor(offset), (long)((offset - floor(offset)) * 1e6) };
		if (adjtime(&tv, NULL)) { say("cannot adjust the clock: %s", strerror(errno)); return; }
		say("clock eased by %+.3f s", offset);
	}
	save_time();
	write_rtc();
}

static int sync_once(void)
{
	struct sample s[4];
	int ok[4] = { 0 }, nok = 0;
	for (int i = 0; i < nservers; i++) if (!measure(&servers[i], &s[i])) { ok[i] = 1; nok++; }
	if (!nok) return -1;
	double sum = 0;
	int first = -1;
	for (int i = 0; i < nservers; i++) {
		if (!ok[i]) continue;
		if (first >= 0 && fabs(s[i].offset - s[first].offset) > 1.0) {
			say("servers disagree by %.3f s; clock left alone", fabs(s[i].offset - s[first].offset));
			return -1;
		}
		if (first < 0) first = i;
		sum += s[i].offset;
	}
	apply(sum / nok);
	return 0;
}

/* HOST, HOST:PORT, HOST=IP, HOST=IP:PORT, HOST=[IPv6]:PORT */
static void add_server(const char *spec)
{
	if (nservers == 4) return;
	struct server *s = &servers[nservers];
	memset(s, 0, sizeof *s);
	s->port = KE_PORT;
	char tmp[256];
	snprintf(tmp, sizeof tmp, "%s", spec);
	char *eq = strchr(tmp, '=');
	char *hp = eq ? eq + 1 : tmp, *addr = hp;
	if (eq) *eq = 0;
	if (hp[0] == '[') {
		char *close = strchr(hp, ']');
		if (!close) return;
		*close = 0;
		if (close[1] == ':') s->port = atoi(close + 2);
		addr = hp + 1;
	} else {
		char *c = strrchr(hp, ':');
		if (c && c == strchr(hp, ':')) { *c = 0; s->port = atoi(c + 1); }
	}
	if (eq) {
		snprintf(s->name, sizeof s->name, "%s", tmp);
		snprintf(s->ip, sizeof s->ip, "%s", addr);
	} else {
		snprintf(s->name, sizeof s->name, "%s", addr);
	}
	if (s->port <= 0 || s->port > 65535) return;
	nservers++;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--server") && i + 1 < argc) add_server(argv[++i]);
		else if (!strcmp(argv[i], "--ca") && i + 1 < argc) ca_file = argv[++i];
		else if (!strcmp(argv[i], "--once")) once = 1;
		else if (!strcmp(argv[i], "--dry-run")) dry_run = 1;
		else { fprintf(stderr, "usage: vtime [--server HOST[=IP][:PORT]]... [--ca FILE] [--once] [--dry-run]\n"); return 2; }
	}
	if (!nservers) {
		add_server(VTIME_SERVER1);
		add_server(VTIME_SERVER2);
	}
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stderr, NULL, _IOLBF, 0);
	if (psa_crypto_init() != PSA_SUCCESS) { say("crypto init failed"); return 1; }
	mbedtls_x509_crt_init(&ca);
	if (mbedtls_x509_crt_parse_file(&ca, ca_file) < 0) { say("cannot read the CA list %s", ca_file); return 1; }
	if (once) return sync_once() ? 1 : 0;
	chmod("/run/vtime", 0755);              /* vdns looks for CLOCK_SYNCED in it */

	/* Network addresses appearing (Wi-Fi connected) trigger a sync. */
	struct nlsock ev;
	if (nl_open(&ev, NETLINK_ROUTE)) { say("netlink: %s", strerror(errno)); return 1; }
	nl_join(&ev, RTNLGRP_IPV4_IFADDR);
	nl_join(&ev, RTNLGRP_IPV6_IFADDR);
	long long next = now_boot() + 5, last_try = -1000000, backoff = 30;
	for (;;) {
		long long t = now_boot();
		struct pollfd p = { ev.fd, POLLIN, 0 };
		/* Sleeps until the next sync is due (up to the whole 12 hours: no hourly wake-up). The time asleep with the lid closed
		   does not count for poll, but a wake brings the Wi-Fi back with a new address, and that asks for a sync anyway. */
		int wait = next > t ? (int)((next - t) > EVERY_S ? EVERY_S * 1000 : (next - t) * 1000) : 0;
		poll(&p, 1, wait);
		static uint8_t buf[NL_BUFSZ];
		int n;
		while ((n = nl_next_event(&ev, buf, sizeof buf)) > 0) {
			const struct nlmsghdr *h = (const struct nlmsghdr *)buf;
			if (h->nlmsg_type != RTM_NEWADDR) continue;
			const struct ifaddrmsg *a = NLMSG_DATA(h);
			if (a->ifa_scope != RT_SCOPE_UNIVERSE) continue;       /* not loopback or link-local */
			if (now_boot() - last_try > 300) next = now_boot() + 3;
		}
		if (now_boot() < next) continue;
		last_try = now_boot();
		if (sync_once()) {
			next = now_boot() + backoff;
			backoff = backoff * 2 > 1800 ? 1800 : backoff * 2;
		} else {
			next = now_boot() + EVERY_S;
			backoff = 30;
		}
	}
}
