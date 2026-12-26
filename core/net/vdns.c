/* vdns: the computer's DNS. Programs ask 127.0.0.1 / ::1 port 53 (glibc
   does this by itself when there is no /etc/resolv.conf); vdns forwards
   each question over one encrypted connection (DNS-over-TLS, RFC 7858) to
   Quad9 (dns.quad9.net, with malware blocking), checking the server's
   certificate against the system CA list. Nothing goes out unencrypted;
   if Quad9 can't be reached, lookups fail rather than fall back.

   Privacy: questions are padded to 128-byte blocks (RFC 8467) so their
   length doesn't hint at the name, and nothing about this computer is
   added (no EDNS client subnet; clients' own EDNS options are dropped).
   A small cache answers repeats until their TTL runs out.

   Runs as its own user with only the right to use port 53.
     vdns [--server IP[:PORT] --name HOSTNAME] [--ca FILE]   (tests)  */
#define _GNU_SOURCE
#include "clock.h"
#include "netlink.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/rtnetlink.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <psa/crypto.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CA_FILE      "/usr/share/ca-certificates/cacert.pem"
#define MAX_PENDING  256
#define MAX_TCP      16
#define MAX_CACHE    512
#define QUERY_MS     5000
#define CONNECT_MS   5000
#define IDLE_MS      60000
#define STALL_MS     3000               /* a question sent this long ago with nothing heard back: the connection is dead */
#define COMING_MS    15000              /* this long after connecting, an address may still be on its way */
#define PAD_BLOCK    128

struct server { struct sockaddr_storage addr; socklen_t len; };
static struct server servers[8];
static int nservers, cur_server;
static const char *server_name = "dns.quad9.net";
static const char *ca_file = CA_FILE;

static long long now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}

static unsigned get16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void put16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static void put32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }

/* ---- DNS messages -------------------------------------------------------- */

/* Offset after the name at off, or -1. */
static int skip_name(const uint8_t *m, size_t len, size_t off)
{
	for (int labels = 0; labels < 128; labels++) {
		if (off >= len) return -1;
		uint8_t c = m[off];
		if (c == 0) return off + 1;
		if ((c & 0xc0) == 0xc0) return off + 2 <= len ? (int)off + 2 : -1;
		if (c & 0xc0) return -1;
		off += 1 + c;
	}
	return -1;
}

struct rr { size_t start, end; unsigned type; size_t ttl_off; };

/* Walk all resource records after the question; calls back for each. */
static int walk_rrs(const uint8_t *m, size_t len, size_t qend, int (*cb)(const uint8_t *, struct rr *, int, void *), void *ctx)
{
	unsigned counts[3] = { get16(m + 6), get16(m + 8), get16(m + 10) };
	size_t off = qend;
	for (int sec = 0; sec < 3; sec++)
		for (unsigned i = 0; i < counts[sec]; i++) {
			struct rr r = { .start = off };
			int o = skip_name(m, len, off);
			if (o < 0 || (size_t)o + 10 > len) return -1;
			r.type = get16(m + o);
			r.ttl_off = o + 4;
			size_t rdlen = get16(m + o + 8);
			if ((size_t)o + 10 + rdlen > len) return -1;
			off = o + 10 + rdlen;
			r.end = off;
			if (cb && cb(m, &r, sec, ctx)) return -1;
		}
	return (int)off;
}

/* The question: offset where it ends, or -1. Exactly one question. */
static int question_end(const uint8_t *m, size_t len)
{
	if (len < 12 || get16(m + 4) != 1) return -1;
	int o = skip_name(m, len, 12);
	if (o < 0 || (size_t)o + 4 > len) return -1;
	return o + 4;
}

static size_t error_reply(const uint8_t *q, size_t qend, int rcode, uint8_t *out)
{
	memcpy(out, q, qend);
	out[2] = 0x80 | (q[2] & 0x79);          /* QR, keep opcode and RD */
	out[3] = 0x80 | rcode;                  /* RA */
	put16(out + 6, 0);
	put16(out + 8, 0);
	put16(out + 10, 0);
	return qend;
}

/* ---- the cache ------------------------------------------------------------ */

struct centry {
	uint8_t key[300]; size_t keylen;
	uint8_t *msg; size_t len;
	long long stored, expires;
};
static struct centry cache[MAX_CACHE];

/* Key: lower-case question (name as labels, type, class) and the DO bit. */
static size_t cache_key(const uint8_t *q, size_t qend, int dnssec_ok, uint8_t *key)
{
	size_t n = qend - 12;
	if (n + 1 > 300) return 0;
	for (size_t i = 0; i < n; i++) {
		uint8_t c = q[12 + i];
		key[i] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
	}
	key[n] = dnssec_ok;
	return n + 1;
}

static int min_ttl_cb(const uint8_t *m, struct rr *r, int sec, void *ctx)
{
	(void)sec;
	uint32_t *min = ctx;
	if (r->type == 41) return 0;            /* OPT has no TTL */
	uint32_t t = get32(m + r->ttl_off);
	if (t < *min) *min = t;
	return 0;
}

static void cache_store(const uint8_t *key, size_t keylen, const uint8_t *m, size_t len, size_t qend)
{
	int rcode = m[3] & 15;
	if ((rcode != 0 && rcode != 3) || (m[2] & 0x02)) return;     /* only answers and "no such name"; not truncated */
	uint32_t ttl = 3600;
	if (walk_rrs(m, len, qend, min_ttl_cb, &ttl) < 0) return;
	if (!get16(m + 6) && !get16(m + 8)) return;                  /* nothing to say how long it holds */
	if (ttl == 0) return;
	long long t = now_ms();
	int slot = 0;
	for (int i = 0; i < MAX_CACHE; i++) {
		if (cache[i].keylen == keylen && !memcmp(cache[i].key, key, keylen)) { slot = i; break; }
		if (cache[i].expires < cache[slot].expires) slot = i;
	}
	struct centry *e = &cache[slot];
	uint8_t *copy = malloc(len);
	if (!copy) return;
	free(e->msg);
	memcpy(copy, m, len);
	memcpy(e->key, key, keylen);
	e->keylen = keylen;
	e->msg = copy;
	e->len = len;
	e->stored = t;
	e->expires = t + ttl * 1000LL;
}

static int age_cb(const uint8_t *m, struct rr *r, int sec, void *ctx)
{
	(void)sec;
	uint32_t age = *(uint32_t *)ctx;
	if (r->type == 41) return 0;
	uint8_t *p = (uint8_t *)m + r->ttl_off;
	uint32_t t = get32(p);
	put32(p, t > age ? t - age : 0);
	return 0;
}

/* A copy of a cached answer with TTLs counted down, or NULL. */
static uint8_t *cache_find(const uint8_t *key, size_t keylen, size_t *len)
{
	long long t = now_ms();
	for (int i = 0; i < MAX_CACHE; i++) {
		struct centry *e = &cache[i];
		if (!e->msg || e->keylen != keylen || memcmp(e->key, key, keylen)) continue;
		if (e->expires <= t + 1000) return NULL;
		uint8_t *m = malloc(e->len);
		if (!m) return NULL;
		memcpy(m, e->msg, e->len);
		uint32_t age = (t - e->stored) / 1000;
		int qend = question_end(m, e->len);
		if (qend < 0 || walk_rrs(m, e->len, qend, age_cb, &age) < 0) { free(m); return NULL; }
		*len = e->len;
		return m;
	}
	return NULL;
}

/* ---- clients ---------------------------------------------------------------- */

struct pending {
	int used;
	uint64_t serial;
	uint16_t up_id, client_id;
	int udp_fd;                             /* >= 0: UDP client */
	struct sockaddr_storage from; socklen_t fromlen;
	int tcp;                                /* index into tcps, when udp_fd < 0 */
	unsigned tcp_gen;
	int had_opt;                            /* client sent EDNS */
	unsigned udp_size;
	uint8_t q[512]; size_t qend;            /* question, for errors and the cache */
	uint8_t key[300]; size_t keylen;
	long long deadline;
	int sent;                               /* written to the current connection */
	long long sent_at;
};
static struct pending pend[MAX_PENDING];

struct tcpc { int fd; uint8_t in[65537]; size_t inlen; long long idle_at; unsigned gen; };
static struct tcpc tcps[MAX_TCP];
static unsigned tcp_gen;

static void tcp_close(int i)
{
	close(tcps[i].fd);
	tcps[i].fd = -1;
	tcps[i].inlen = 0;
}

/* Send an answer back to whoever asked. */
static void answer(struct pending *p, uint8_t *m, size_t len)
{
	put16(m, p->client_id);
	if (p->udp_fd >= 0) {
		size_t limit = p->had_opt ? (p->udp_size < 512 ? 512 : p->udp_size > 1232 ? 1232 : p->udp_size) : 512;
		if (len > limit) {                  /* too big for UDP: tell it to ask over TCP */
			len = p->qend;
			m[2] |= 0x02;
			put16(m + 6, 0); put16(m + 8, 0); put16(m + 10, 0);
		}
		sendto(p->udp_fd, m, len, MSG_DONTWAIT, (struct sockaddr *)&p->from, p->fromlen);
	} else if (tcps[p->tcp].fd >= 0 && tcps[p->tcp].gen == p->tcp_gen) {
		uint8_t l[2];
		put16(l, len);
		struct iovec v[2] = { { l, 2 }, { m, len } };
		struct msghdr h = { .msg_iov = v, .msg_iovlen = 2 };
		if (sendmsg(tcps[p->tcp].fd, &h, MSG_DONTWAIT | MSG_NOSIGNAL) != (ssize_t)len + 2) tcp_close(p->tcp);
	}
}

static void answer_error(struct pending *p, int rcode)
{
	uint8_t m[512];
	size_t n = error_reply(p->q, p->qend, rcode, m);
	answer(p, m, n);
}

/* Remove a client's OPT record from an answer (it didn't use EDNS). */
struct strip { uint8_t *out; size_t olen; unsigned ar; };

static int strip_cb(const uint8_t *m, struct rr *r, int sec, void *ctx)
{
	struct strip *s = ctx;
	if (sec == 2 && r->type == 41) return 0;
	memcpy(s->out + s->olen, m + r->start, r->end - r->start);
	s->olen += r->end - r->start;
	if (sec == 2) s->ar++;
	return 0;
}

/* ---- the encrypted connection to the server --------------------------------- */

enum { UP_DOWN, UP_CONNECTING, UP_HANDSHAKE, UP_READY };
static int up_state = UP_DOWN, up_fd = -1;
static short handshake_events = POLLIN | POLLOUT;
static short write_events;
static uint8_t up_out[2 + 512 + 11 + 4 + PAD_BLOCK];
static size_t up_outlen;
static int up_out_slot = -1;
static uint64_t up_out_serial, next_pending_serial;
static long long up_deadline, up_idle_at, up_retry_at;
static int up_failures;
static long long up_last_rx;            /* when the server last sent anything on this connection */
static mbedtls_ssl_config conf;
static mbedtls_x509_crt ca;
static mbedtls_ssl_context ssl;
static int ssl_ready;
static uint8_t up_in[65537 + 2];
static size_t up_inlen;
static uint16_t next_id;

/* While the clock is only a lower bound of the real time (a reset hardware
   clock that vinit moved forward, net/clock.h), "not valid yet" can't be
   judged: accept it until vtime has checked the clock. Expired still counts,
   and the chain and the name are always checked. */
static int verify_cb(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
	(void)ctx; (void)crt; (void)depth;
	if (clock_unsure()) *flags &= ~MBEDTLS_X509_BADCERT_FUTURE;
	return 0;
}

static int bio_send(void *ctx, const unsigned char *b, size_t n)
{
	ssize_t r = send(*(int *)ctx, b, n, MSG_DONTWAIT | MSG_NOSIGNAL);
	if (r < 0) return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_NET_SEND_FAILED;
	return (int)r;
}

static int bio_recv(void *ctx, unsigned char *b, size_t n)
{
	ssize_t r = recv(*(int *)ctx, b, n, MSG_DONTWAIT);
	if (r < 0) return errno == EAGAIN ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_NET_RECV_FAILED;
	if (r == 0) return MBEDTLS_ERR_NET_CONN_RESET;
	return (int)r;
}

static void up_close(void)
{
	if (ssl_ready) { mbedtls_ssl_free(&ssl); ssl_ready = 0; }
	if (up_fd >= 0) close(up_fd);
	up_fd = -1;
	up_state = UP_DOWN;
	up_inlen = 0;
	up_outlen = 0;
	up_out_slot = -1;
	write_events = 0;
	for (int i = 0; i < MAX_PENDING; i++) pend[i].sent = 0;   /* resend on the next connection */
}

static void fail_all(int rcode)
{
	for (int i = 0; i < MAX_PENDING; i++)
		if (pend[i].used) { answer_error(&pend[i], rcode); pend[i].used = 0; }
}

static int quiet;                       /* failures already reported */
static char last_tls[96];               /* the last TLS failure reported */

/* Wi-Fi or a cable was connected at this time and there is no way out to the internet yet: the router takes about 3 seconds to
   hand out an address (0 = not waiting for one). */
static long long coming_since;

static void up_failed(const char *why)
{
	if (coming_since && now_ms() - coming_since < COMING_MS) {
		/* The questions of these seconds wait for the address (at most their own 5 s): right after waking, a page then opens
		   a moment later instead of failing. net_events() connects as soon as the address is there. */
		up_close();
		cur_server = (cur_server + 1) % nservers;
		if (++up_failures >= nservers) { up_failures = 0; up_retry_at = now_ms() + 1000; }
		return;
	}
	/* Offline, every lookup fails the same way: say it once, not every time. But a TLS failure (a certificate refused)
	   is always said when it is new: hidden behind "Network is unreachable", it kept the clock bug of 2026-12-15 out
	   of the log. */
	int tls = !strncmp(why, "certificate", 11) || !strncmp(why, "TLS", 3);
	if (!quiet || (tls && strcmp(why, last_tls))) say("%s: %s (will keep trying when asked)", server_name, why);
	if (tls) snprintf(last_tls, sizeof last_tls, "%s", why);
	quiet = 1;
	up_close();
	cur_server = (cur_server + 1) % nservers;
	if (++up_failures >= nservers) {        /* every address failed: answer "server failure" for now */
		fail_all(2);
		up_failures = 0;
		up_retry_at = now_ms() + 2000;
	}
}

static void up_connect(void)
{
	if (up_state != UP_DOWN || now_ms() < up_retry_at) return;
	struct server *s = &servers[cur_server];
	up_fd = socket(s->addr.ss_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (up_fd < 0) { up_failed(strerror(errno)); return; }
	int one = 1;
	setsockopt(up_fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
	unsigned uto = 10000;                   /* unacknowledged data for 10 s: the kernel gives the connection up */
	setsockopt(up_fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &uto, sizeof uto);
	if (connect(up_fd, (struct sockaddr *)&s->addr, s->len) && errno != EINPROGRESS) {
		up_failed(strerror(errno));
		return;
	}
	up_state = UP_CONNECTING;
	up_deadline = now_ms() + CONNECT_MS;
}

static void up_handshake(void)
{
	int r = mbedtls_ssl_handshake(&ssl);
	if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
		handshake_events = r == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT;
		return;
	}
	if (r) {
		char m[96];
		uint32_t flags = mbedtls_ssl_get_verify_result(&ssl);
		if (flags && flags != (uint32_t)-1) snprintf(m, sizeof m, "certificate not accepted (flags %#x)", (unsigned)flags);
		else snprintf(m, sizeof m, "TLS handshake failed (%d)", r);
		up_failed(m);
		return;
	}
	up_state = UP_READY;
	up_failures = 0;
	up_last_rx = now_ms();
	if (quiet) say("%s: reached again", server_name);
	quiet = 0;
	last_tls[0] = 0;
	up_idle_at = now_ms() + IDLE_MS;
}

/* Write every pending question not yet sent on this connection. */
static void up_send_pending(void)
{
	if (up_state != UP_READY || write_events) return;
	for (;;) {
		if (up_outlen) {
			/* Mbed TLS requires the same buffer and length on every retry. */
			int r = mbedtls_ssl_write(&ssl, up_out, up_outlen);
			if (r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_WANT_READ) {
				write_events = r == MBEDTLS_ERR_SSL_WANT_READ ? POLLIN : POLLOUT;
				return;
			}
			if (r != (int)up_outlen) { char m[48]; snprintf(m, sizeof m, "write failed (%d)", r); up_failed(m); return; }
			struct pending *p = &pend[up_out_slot];
			if (p->used && !p->sent && p->serial == up_out_serial) {
				p->sent = 1;
				p->sent_at = now_ms();
			}
			up_outlen = 0;
			up_out_slot = -1;
		}
		int slot = -1;
		for (int i = 0; i < MAX_PENDING; i++)
			if (pend[i].used && !pend[i].sent) { slot = i; break; }
		if (slot < 0) break;
		struct pending *p = &pend[slot];
		/* Question + an OPT record with padding to a 128-byte block. */
		uint8_t *m = up_out;
		uint8_t *q = m + 2;
		memcpy(q, p->q, p->qend);
		put16(q, p->up_id);
		put16(q + 6, 0); put16(q + 8, 0); put16(q + 10, 1);
		q[3] &= 0x30;                           /* keep only the AD and CD bits */
		uint8_t *o = q + p->qend;
		o[0] = 0;                               /* root name */
		put16(o + 1, 41);
		put16(o + 3, 1232);
		put32(o + 5, (p->keylen && p->key[p->keylen - 1]) ? 0x8000 : 0);   /* DO bit */
		size_t base = p->qend + 11 + 4;
		size_t pad = (PAD_BLOCK - base % PAD_BLOCK) % PAD_BLOCK;
		put16(o + 9, 4 + pad);
		put16(o + 11, 12);                      /* option: padding */
		put16(o + 13, pad);
		memset(o + 15, 0, pad);
		size_t len = base + pad;
		put16(m, len);
		up_outlen = len + 2;
		up_out_slot = slot;
		up_out_serial = p->serial;
	}
	up_idle_at = now_ms() + IDLE_MS;
}

static void up_got(uint8_t *m, size_t len)
{
	if (len < 12 || !(m[2] & 0x80)) return;
	uint16_t id = get16(m);
	struct pending *p = NULL;
	for (int i = 0; i < MAX_PENDING; i++)
		if (pend[i].used && pend[i].sent && pend[i].up_id == id) { p = &pend[i]; break; }
	if (!p) return;
	int qend = question_end(m, len);
	/* The answer must be to our question (names compared ignoring case). */
	int same = qend >= 0 && (size_t)qend == p->qend && !memcmp(m + qend - 4, p->q + qend - 4, 4);
	for (size_t i = 12; same && i < (size_t)qend - 4; i++) {
		uint8_t a = m[i], b = p->q[i];
		if (a >= 'A' && a <= 'Z') a += 32;
		if (b >= 'A' && b <= 'Z') b += 32;
		same = a == b;
	}
	if (!same) {
		answer_error(p, 2);
		p->used = 0;
		return;
	}
	if (walk_rrs(m, len, qend, NULL, NULL) < 0) { answer_error(p, 2); p->used = 0; return; }
	cache_store(p->key, p->keylen, m, len, qend);
	if (!p->had_opt) {
		static uint8_t out[65536];
		struct strip s = { out, qend, 0 };
		memcpy(out, m, qend);
		if (walk_rrs(m, len, qend, strip_cb, &s) < 0) { answer_error(p, 2); p->used = 0; return; }
		put16(out + 10, s.ar);
		answer(p, out, s.olen);
	} else {
		answer(p, m, len);
	}
	p->used = 0;
}

static void up_read(void)
{
	for (;;) {
		int r = mbedtls_ssl_read(&ssl, up_in + up_inlen, sizeof up_in - up_inlen);
		if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) break;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
		if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
		if (r <= 0) {
			int had = 0;
			for (int i = 0; i < MAX_PENDING; i++) had |= pend[i].used && pend[i].sent;
			up_close();                     /* the server closed: reconnect if anything waits */
			if (had) up_connect();
			return;
		}
		up_inlen += r;
		up_last_rx = now_ms();
		while (up_inlen >= 2 && up_inlen >= 2 + get16(up_in)) {
			size_t n = get16(up_in);
			up_got(up_in + 2, n);
			memmove(up_in, up_in + 2 + n, up_inlen - 2 - n);
			up_inlen -= 2 + n;
		}
	}
	up_idle_at = now_ms() + IDLE_MS;
}

static void up_writable(void)
{
	if (up_state == UP_CONNECTING) {
		int err = 0;
		socklen_t l = sizeof err;
		getsockopt(up_fd, SOL_SOCKET, SO_ERROR, &err, &l);
		if (err) { up_failed(strerror(err)); return; }
		mbedtls_ssl_init(&ssl);
		ssl_ready = 1;
		if (mbedtls_ssl_setup(&ssl, &conf) || mbedtls_ssl_set_hostname(&ssl, server_name)) { up_failed("TLS setup failed"); return; }
		mbedtls_ssl_set_bio(&ssl, &up_fd, bio_send, bio_recv, NULL);
		up_state = UP_HANDSHAKE;
		handshake_events = POLLIN | POLLOUT;
	}
	if (up_state == UP_HANDSHAKE) up_handshake();
	if (up_state == UP_READY) up_send_pending();
}

/* ---- the network comes and goes ------------------------------------------------ */

static struct nlsock net = { .fd = -1 };

static void net_open(void)
{
	if (nl_open(&net, NETLINK_ROUTE)) { net.fd = -1; return; }      /* (works without: a lost connection is then noticed after 3 s) */
	nl_join(&net, RTNLGRP_LINK);
	nl_join(&net, RTNLGRP_IPV4_ROUTE);
	nl_join(&net, RTNLGRP_IPV6_ROUTE);
	fcntl(net.fd, F_SETFL, O_NONBLOCK);
}

static void net_events(void)
{
	static uint8_t buf[NL_BUFSZ];
	static uint8_t linked[64];              /* by interface number */
	while (nl_next_event(&net, buf, sizeof buf) > 0) {
		const struct nlmsghdr *h = (const struct nlmsghdr *)buf;
		if (h->nlmsg_type == RTM_NEWLINK || h->nlmsg_type == RTM_DELLINK) {
			const struct ifinfomsg *i = NLMSG_DATA(h);
			const struct rtattr *a = IFLA_RTA(i);
			int left = IFLA_PAYLOAD(h), up = 0;
			for (; RTA_OK(a, left); a = RTA_NEXT(a, left))
				if (a->rta_type == IFLA_OPERSTATE) up = *(const uint8_t *)RTA_DATA(a) == IF_OPER_UP;
			up = up && h->nlmsg_type == RTM_NEWLINK && !(i->ifi_flags & IFF_LOOPBACK);
			uint8_t *was = &linked[(unsigned)i->ifi_index % sizeof linked];
			if (up && !*was) coming_since = now_ms();
			if (!up && *was) coming_since = 0;
			*was = up;
		} else if (h->nlmsg_type == RTM_NEWROUTE || h->nlmsg_type == RTM_DELROUTE) {
			const struct rtmsg *r = NLMSG_DATA(h);
			if (r->rtm_dst_len || r->rtm_type != RTN_UNICAST) continue;     /* only the way out to the internet */
			if (h->nlmsg_type == RTM_NEWROUTE) {
				/* An address: connect now, not when the pause after the last failure is over. (With IPv6 the address may
				   need another second until it can be used: keep waiting for either.) */
				if (r->rtm_family == AF_INET) coming_since = 0;
				up_retry_at = 0;
				up_failures = 0;
			} else if (up_state != UP_DOWN && servers[cur_server].addr.ss_family == r->rtm_family) {
				up_close();             /* the connection went with it: nothing will come back on it */
			}
		}
	}
}

/* ---- questions in ------------------------------------------------------------ */

static void question(const uint8_t *m, size_t len, int udp_fd, struct sockaddr_storage *from, socklen_t fromlen, int tcp)
{
	if (len < 12 || (m[2] & 0x80)) return;                       /* not a question */
	int qend = question_end(m, len);
	struct pending tmp = { .udp_fd = udp_fd, .tcp = tcp, .client_id = get16(m) };
	if (from) { tmp.from = *from; tmp.fromlen = fromlen; }
	if (tcp >= 0) tmp.tcp_gen = tcps[tcp].gen;
	if (qend < 0 || qend > 512) return;                          /* not something we can answer */
	if (((m[2] >> 3) & 15) != 0 || get16(m + 6) || get16(m + 8)) {  /* only standard queries */
		memcpy(tmp.q, m, qend);
		tmp.qend = qend;
		answer_error(&tmp, 4);
		return;
	}
	memcpy(tmp.q, m, qend);
	tmp.qend = qend;
	/* EDNS: note the client's OPT record (its UDP size and DO bit). */
	int dnssec_ok = 0;
	if (get16(m + 10) == 1) {
		int o = skip_name(m, len, qend);
		if (o >= 0 && (size_t)o + 10 <= len && get16(m + o) == 41) {
			tmp.had_opt = 1;
			tmp.udp_size = get16(m + o + 2);
			dnssec_ok = !!(m[o + 6] & 0x80);
		}
	}
	tmp.keylen = cache_key(m, qend, dnssec_ok, tmp.key);
	size_t clen;
	uint8_t *c = tmp.keylen ? cache_find(tmp.key, tmp.keylen, &clen) : NULL;
	if (c) {
		if (!tmp.had_opt) {
			static uint8_t out[65536];
			struct strip s = { out, qend, 0 };
			memcpy(out, c, qend);
			if (walk_rrs(c, clen, qend, strip_cb, &s) >= 0) { put16(out + 10, s.ar); answer(&tmp, out, s.olen); }
		} else {
			answer(&tmp, c, clen);
		}
		free(c);
		return;
	}
	int slot = -1;
	for (int i = 0; i < MAX_PENDING; i++) if (!pend[i].used) { slot = i; break; }
	if (slot < 0) { answer_error(&tmp, 2); return; }
	tmp.used = 1;
	tmp.serial = ++next_pending_serial;
	tmp.up_id = next_id++;
	tmp.deadline = now_ms() + QUERY_MS;
	pend[slot] = tmp;
	if (up_state == UP_DOWN) up_connect();
	else up_send_pending();
}

static int listen_on(int family, int type, const char *addr)
{
	int fd = socket(family, type | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	struct sockaddr_storage ss = { 0 };
	socklen_t l;
	if (family == AF_INET) {
		struct sockaddr_in *a = (struct sockaddr_in *)&ss;
		a->sin_family = AF_INET;
		a->sin_port = htons(53);
		inet_pton(AF_INET, addr, &a->sin_addr);
		l = sizeof *a;
	} else {
		setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
		struct sockaddr_in6 *a = (struct sockaddr_in6 *)&ss;
		a->sin6_family = AF_INET6;
		a->sin6_port = htons(53);
		inet_pton(AF_INET6, addr, &a->sin6_addr);
		l = sizeof *a;
	}
	if (bind(fd, (struct sockaddr *)&ss, l) || (type == SOCK_STREAM && listen(fd, 16))) { close(fd); return -1; }
	return fd;
}

static void add_server(const char *spec)
{
	if (nservers == 8) return;
	char host[64];
	int port = 853;
	snprintf(host, sizeof host, "%s", spec);
	char *colon = strrchr(host, ':');
	if (host[0] == '[') {                       /* [v6]:port */
		char *end = strchr(host, ']');
		if (end) { *end = 0; if (end[1] == ':') port = atoi(end + 2); memmove(host, host + 1, strlen(host)); }
	} else if (colon && strchr(host, ':') == colon) {
		*colon = 0;
		port = atoi(colon + 1);
	}
	struct server *s = &servers[nservers];
	memset(s, 0, sizeof *s);
	struct sockaddr_in *a4 = (struct sockaddr_in *)&s->addr;
	struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&s->addr;
	if (inet_pton(AF_INET, host, &a4->sin_addr) == 1) {
		a4->sin_family = AF_INET; a4->sin_port = htons(port); s->len = sizeof *a4;
	} else if (inet_pton(AF_INET6, host, &a6->sin6_addr) == 1) {
		a6->sin6_family = AF_INET6; a6->sin6_port = htons(port); s->len = sizeof *a6;
	} else return;
	nservers++;
}

int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--server") && i + 1 < argc) add_server(argv[++i]);
		else if (!strcmp(argv[i], "--name") && i + 1 < argc) server_name = argv[++i];
		else if (!strcmp(argv[i], "--ca") && i + 1 < argc) ca_file = argv[++i];
		else { fprintf(stderr, "usage: vdns [--server IP[:PORT]]... [--name HOSTNAME] [--ca FILE]\n"); return 2; }
	}
	if (!nservers) {                            /* Quad9, malware blocking */
		add_server("9.9.9.9");
		add_server("149.112.112.112");
		add_server("[2620:fe::fe]");
		add_server("[2620:fe::9]");
	}
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stderr, NULL, _IOLBF, 0);
	if (psa_crypto_init() != PSA_SUCCESS) { say("crypto init failed"); return 1; }
	mbedtls_x509_crt_init(&ca);
	int r = mbedtls_x509_crt_parse_file(&ca, ca_file);
	if (r < 0) { say("cannot read the CA list %s (%d)", ca_file, r); return 1; }
	mbedtls_ssl_config_init(&conf);
	if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) {
		say("TLS config failed");
		return 1;
	}
	mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
	mbedtls_ssl_conf_verify(&conf, verify_cb, NULL);
	mbedtls_ssl_conf_min_tls_version(&conf, MBEDTLS_SSL_VERSION_TLS1_2);
	mbedtls_ssl_conf_session_tickets(&conf, MBEDTLS_SSL_SESSION_TICKETS_DISABLED);
	int fds[4] = { listen_on(AF_INET, SOCK_DGRAM, "127.0.0.1"), listen_on(AF_INET6, SOCK_DGRAM, "::1"),
		       listen_on(AF_INET, SOCK_STREAM, "127.0.0.1"), listen_on(AF_INET6, SOCK_STREAM, "::1") };
	if (fds[0] < 0) { say("cannot use 127.0.0.1 port 53: %s", strerror(errno)); return 1; }
	for (int i = 0; i < MAX_TCP; i++) tcps[i].fd = -1;
	{
		uint8_t b[2];
		psa_generate_random(b, 2);
		next_id = b[0] << 8 | b[1];
	}
	net_open();
	say("forwarding to %s over TLS (%d address%s)", server_name, nservers, nservers == 1 ? "" : "es");
	for (;;) {
		struct pollfd p[6 + MAX_TCP];
		int n = 0;
		for (int i = 0; i < 4; i++) p[n++] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
		short ue = 0;
		if (up_state == UP_CONNECTING) ue = POLLOUT;
		else if (up_state == UP_HANDSHAKE) ue = handshake_events;
		else if (up_state == UP_READY) ue = write_events ? write_events : POLLIN;
		p[n++] = (struct pollfd){ .fd = up_state == UP_DOWN ? -1 : up_fd, .events = ue };
		for (int i = 0; i < MAX_TCP; i++) p[n++] = (struct pollfd){ .fd = tcps[i].fd, .events = POLLIN };
		p[n++] = (struct pollfd){ .fd = net.fd, .events = POLLIN };
		/* Sleep until something is due; with nothing asked and no connection open that is for ever (no idle wake-ups). */
		const long long never = 0x7fffffffffffffffLL;
		long long t = now_ms(), next = never;
		for (int i = 0; i < MAX_PENDING; i++) if (pend[i].used && pend[i].deadline < next) next = pend[i].deadline;
		if (up_state == UP_CONNECTING || up_state == UP_HANDSHAKE) { if (up_deadline < next) next = up_deadline; }
		if (up_state == UP_READY && up_idle_at < next) next = up_idle_at;
		if (up_state == UP_READY)
			for (int i = 0; i < MAX_PENDING; i++)
				if (pend[i].used && pend[i].sent && up_last_rx <= pend[i].sent_at &&
				    pend[i].sent_at + STALL_MS < next) next = pend[i].sent_at + STALL_MS;
		if (up_retry_at > t && up_retry_at < next) next = up_retry_at;
		for (int i = 0; i < MAX_TCP; i++) if (tcps[i].fd >= 0 && tcps[i].idle_at < next) next = tcps[i].idle_at;
		int wait = next == never ? -1 : next > t ? (next - t > 3600000 ? 3600000 : (int)(next - t)) : 0;
		if (up_state == UP_READY && !write_events && mbedtls_ssl_get_bytes_avail(&ssl)) wait = 0;
		if (poll(p, n, wait) < 0 && errno != EINTR) { say("poll: %s", strerror(errno)); return 1; }
		static uint8_t buf[65536];
		if (p[5 + MAX_TCP].revents) {
			net_events();
			if (up_state == UP_DOWN) p[4].revents = 0;      /* (it was about the connection just closed) */
		}
		for (int i = 0; i < 2; i++)
			if (p[i].revents & POLLIN) {
				struct sockaddr_storage from;
				socklen_t fl = sizeof from;
				ssize_t k;
				/* (at most 64 at a time: a program that never stops asking must not keep the answers from the others) */
				for (int left = 64; left > 0 && (k = recvfrom(fds[i], buf, sizeof buf, 0, (struct sockaddr *)&from, &fl)) > 0; left--) {
					question(buf, k, fds[i], &from, fl, -1);
					fl = sizeof from;
				}
			}
		for (int i = 2; i < 4; i++)
			if (p[i].revents & POLLIN) {
				int c = accept4(fds[i], NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
				if (c < 0) continue;
				int slot = -1;
				for (int j = 0; j < MAX_TCP; j++) if (tcps[j].fd < 0) { slot = j; break; }
				if (slot < 0) { close(c); continue; }
				tcps[slot].fd = c;
				tcps[slot].inlen = 0;
				tcps[slot].gen = ++tcp_gen;
				tcps[slot].idle_at = now_ms() + 10000;
			}
		if (up_state != UP_DOWN && (p[4].revents & (POLLIN | POLLOUT | POLLERR | POLLHUP))) {
			if (up_state == UP_READY && write_events) {
				write_events = 0;
				up_send_pending();
			} else if (up_state == UP_READY) up_read();
			if (up_state != UP_DOWN && up_state != UP_READY) up_writable();
			else if (up_state == UP_READY && !write_events) up_send_pending();
		} else if (up_state == UP_READY && !write_events && mbedtls_ssl_get_bytes_avail(&ssl)) {
			up_read();
		}
		for (int i = 0; i < MAX_TCP; i++) {
			struct tcpc *c = &tcps[i];
			if (c->fd < 0 || !(p[5 + i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
			ssize_t k = recv(c->fd, c->in + c->inlen, sizeof c->in - c->inlen, MSG_DONTWAIT);
			if (k <= 0) { if (k == 0 || errno != EAGAIN) tcp_close(i); continue; }
			c->inlen += k;
			c->idle_at = now_ms() + 10000;
			while (c->fd >= 0 && c->inlen >= 2 && c->inlen >= 2 + get16(c->in)) {
				size_t len = get16(c->in);
				question(c->in + 2, len, -1, NULL, 0, i);
				if (c->fd < 0) break;                   /* (it left without its answer: closed, nothing of it is kept) */
				memmove(c->in, c->in + 2 + len, c->inlen - 2 - len);
				c->inlen -= 2 + len;
			}
		}
		/* Timers. */
		t = now_ms();
		for (int i = 0; i < MAX_PENDING; i++)
			if (pend[i].used && pend[i].deadline <= t) { answer_error(&pend[i], 2); pend[i].used = 0; }
		if ((up_state == UP_CONNECTING || up_state == UP_HANDSHAKE) && up_deadline <= t) up_failed("no answer");
		/* A connection that went dead without a word (the Wi-Fi reconnected with a new address, a router forgot it): questions
		   on it are never answered. Seen as: a question sent STALL_MS ago and nothing heard since. Drop it and ask again on a
		   new one. */
		if (up_state == UP_READY) {
			int stalled = 0;
			for (int i = 0; i < MAX_PENDING; i++)
				if (pend[i].used && pend[i].sent && t - pend[i].sent_at >= STALL_MS && up_last_rx <= pend[i].sent_at) stalled = 1;
			if (stalled) {
				say("%s: no answer on the connection: making a new one", server_name);
				up_close();                     /* the questions are sent again on the new connection */
				up_connect();
			}
		}
		if (up_state == UP_READY && up_idle_at <= t) {
			int any = 0;
			for (int i = 0; i < MAX_PENDING; i++) any |= pend[i].used;
			if (!any) { mbedtls_ssl_close_notify(&ssl); up_close(); }
			else up_idle_at = t + IDLE_MS;
		}
		if (up_state == UP_DOWN) {
			int any = 0;
			for (int i = 0; i < MAX_PENDING; i++) any |= pend[i].used;
			if (any) up_connect();
		}
		for (int i = 0; i < MAX_TCP; i++) if (tcps[i].fd >= 0 && tcps[i].idle_at <= t) tcp_close(i);
	}
}
