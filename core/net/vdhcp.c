/* vdhcp: gets an IPv4 address for the Wi-Fi link from the router (DHCP,
   RFC 2131), following the anonymity profile (RFC 7844): no host name, no
   client identifier, no remembered address, a minimal request list. With
   vwifi's new random MAC address per connection, every connection looks
   like a new device.

   It waits for the link's operational state to become "up" (vwifi sets it
   once the Wi-Fi keys are in), and drops its address when the link goes
   down. IPv6 needs nothing here: the kernel configures random (privacy)
   addresses from router advertisements; vwifi sets that up.

   DHCP packets are sent and received on a packet socket (the address isn't
   there yet); renewals go to the server through a raw IP socket. Runs as
   its own user with the network-admin and raw-socket capabilities. */
#define _GNU_SOURCE
#include "netlink.h"
#include "rtnl.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/if.h>
#include <linux/if_ether.h>
#include <linux/if_link.h>
#include <linux/if_packet.h>
#include <linux/rtnetlink.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <netinet/udp.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

/* From <net/if.h>, which clashes with <linux/if.h>. */
extern unsigned int if_nametoindex(const char *name);

#define SERVER_PORT 67
#define CLIENT_PORT 68
#define MAGIC       0x63825363

enum { DISCOVER = 1, OFFER, REQUEST, DECLINE, ACK, NAK, RELEASE };
enum { S_DOWN, S_SELECTING, S_REQUESTING, S_BOUND, S_RENEWING, S_REBINDING };

struct dhcp {
	uint8_t op, htype, hlen, hops;
	uint32_t xid;
	uint16_t secs, flags;
	uint32_t ciaddr, yiaddr, siaddr, giaddr;
	uint8_t chaddr[16];
	uint8_t sname[64], file[128];
	uint32_t magic;
	uint8_t options[312];
} __attribute__((packed));

struct pkt {                    /* IP + UDP + DHCP, as sent on the packet socket */
	struct iphdr ip;
	struct udphdr udp;
	struct dhcp d;
} __attribute__((packed));

struct lease {
	uint32_t addr, mask, router, server;
	uint32_t time, t1, t2;          /* seconds */
};

static const char *ifname = "wlan0";
static int ifindex;
static uint8_t mac[6];
static struct nlsock rt, ev;
static int pfd = -1, rawfd = -1;
static int state = S_DOWN;
static uint32_t xid;
static struct lease offer, lease;
static long long deadline, bound_at, retry_ms;
static int tries;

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

static uint32_t rnd32(void)
{
	uint32_t v = 0;
	getrandom(&v, sizeof v, 0);
	return v;
}

static const char *ip(uint32_t a)
{
	static char b[4][16];
	static int i;
	i = (i + 1) % 4;
	inet_ntop(AF_INET, &a, b[i], sizeof b[i]);
	return b[i];
}

static uint16_t csum(const void *data, size_t len, uint32_t sum)
{
	const uint8_t *p = data;
	for (size_t i = 0; i + 1 < len; i += 2) sum += p[i] << 8 | p[i + 1];
	if (len & 1) sum += p[len - 1] << 8;
	while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
	return htons(~sum & 0xffff);
}

/* ---- building and parsing ------------------------------------------- */

static uint8_t *opt(uint8_t *p, int code, int len, const void *data)
{
	*p++ = code;
	*p++ = len;
	memcpy(p, data, len);
	return p + len;
}

static size_t build(struct dhcp *d, int type, uint32_t ciaddr, uint32_t req_ip, uint32_t server)
{
	memset(d, 0, sizeof *d);
	d->op = 1;
	d->htype = 1;
	d->hlen = 6;
	d->xid = xid;
	d->ciaddr = ciaddr;
	memcpy(d->chaddr, mac, 6);
	d->magic = htonl(MAGIC);
	uint8_t *p = d->options, t = type;
	p = opt(p, 53, 1, &t);
	if (req_ip) p = opt(p, 50, 4, &req_ip);
	if (server) p = opt(p, 54, 4, &server);
	if (type == DISCOVER || type == REQUEST) {
		static const uint8_t prl[] = { 1, 3 };      /* subnet mask, router: nothing more */
		p = opt(p, 55, sizeof prl, prl);
	}
	*p++ = 255;
	size_t len = (uint8_t *)p - (uint8_t *)d;
	return len < 300 ? 300 : len;               /* BOOTP minimum size, some servers insist */
}

/* Broadcast on the packet socket (no address yet, or rebinding). */
static int send_broadcast(int type, uint32_t ciaddr, uint32_t req_ip, uint32_t server)
{
	struct pkt k;
	memset(&k, 0, sizeof k);
	size_t dlen = build(&k.d, type, ciaddr, req_ip, server);
	size_t total = sizeof k.ip + sizeof k.udp + dlen;
	k.ip.version = 4;
	k.ip.ihl = 5;
	k.ip.tot_len = htons(total);
	k.ip.ttl = 64;
	k.ip.protocol = IPPROTO_UDP;
	k.ip.saddr = ciaddr;
	k.ip.daddr = INADDR_BROADCAST;
	k.ip.check = csum(&k.ip, sizeof k.ip, 0);
	k.udp.source = htons(CLIENT_PORT);
	k.udp.dest = htons(SERVER_PORT);
	k.udp.len = htons(sizeof k.udp + dlen);
	/* UDP checksum over the pseudo-header. */
	uint32_t ph = 0;
	ph += ntohs(k.ip.saddr & 0xffff) + ntohs(k.ip.saddr >> 16);
	ph += ntohs(k.ip.daddr & 0xffff) + ntohs(k.ip.daddr >> 16);
	ph += IPPROTO_UDP + sizeof k.udp + dlen;
	k.udp.check = csum(&k.udp, sizeof k.udp + dlen, ph);
	if (!k.udp.check) k.udp.check = 0xffff;
	struct sockaddr_ll to = { .sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_IP), .sll_ifindex = ifindex,
				  .sll_halen = 6, .sll_addr = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff } };
	return sendto(pfd, &k, total, 0, (struct sockaddr *)&to, sizeof to) < 0 ? -errno : 0;
}

/* Renewal: unicast to the server from our address (kernel routes it). */
static int send_unicast(int type, uint32_t ciaddr, uint32_t server)
{
	struct { struct iphdr ip; struct udphdr udp; struct dhcp d; } __attribute__((packed)) k;
	memset(&k, 0, sizeof k);
	size_t dlen = build(&k.d, type, ciaddr, 0, 0);
	size_t total = sizeof k.ip + sizeof k.udp + dlen;
	k.ip.version = 4;
	k.ip.ihl = 5;
	k.ip.tot_len = htons(total);
	k.ip.ttl = 64;
	k.ip.protocol = IPPROTO_UDP;
	k.ip.saddr = ciaddr;
	k.ip.daddr = server;
	k.udp.source = htons(CLIENT_PORT);
	k.udp.dest = htons(SERVER_PORT);
	k.udp.len = htons(sizeof k.udp + dlen);
	uint32_t ph = ntohs(ciaddr & 0xffff) + ntohs(ciaddr >> 16) + ntohs(server & 0xffff) + ntohs(server >> 16) +
		      IPPROTO_UDP + sizeof k.udp + dlen;
	k.udp.check = csum(&k.udp, sizeof k.udp + dlen, ph);
	if (!k.udp.check) k.udp.check = 0xffff;
	struct sockaddr_in to = { .sin_family = AF_INET, .sin_addr.s_addr = server };
	return sendto(rawfd, &k, total, 0, (struct sockaddr *)&to, sizeof to) < 0 ? -errno : 0;
}

/* Parse a reply; returns its message type or 0 if it isn't for us. */
static int parse(const uint8_t *buf, size_t n, struct lease *l)
{
	if (n < sizeof(struct iphdr) + sizeof(struct udphdr)) return 0;
	const struct iphdr *iph = (const struct iphdr *)buf;
	size_t ihl = iph->ihl * 4;
	if (iph->version != 4 || ihl < 20 || iph->protocol != IPPROTO_UDP || ntohs(iph->tot_len) > n ||
	    (ntohs(iph->frag_off) & 0x3fff))
		return 0;
	n = ntohs(iph->tot_len);
	if (n < ihl + sizeof(struct udphdr)) return 0;
	const struct udphdr *u = (const struct udphdr *)(buf + ihl);
	if (ntohs(u->dest) != CLIENT_PORT || ntohs(u->source) != SERVER_PORT) return 0;
	size_t ulen = ntohs(u->len);
	if (ulen < sizeof *u || ihl + ulen > n) return 0;
	const struct dhcp *d = (const struct dhcp *)(u + 1);
	size_t dlen = ulen - sizeof *u;
	if (dlen < offsetof(struct dhcp, options) + 4) return 0;
	if (d->op != 2 || d->xid != xid || memcmp(d->chaddr, mac, 6) || ntohl(d->magic) != MAGIC) return 0;
	memset(l, 0, sizeof *l);
	l->addr = d->yiaddr;
	int type = 0;
	const uint8_t *p = d->options, *end = (const uint8_t *)d + dlen;
	while (p < end && *p != 255) {
		if (*p == 0) { p++; continue; }
		if (end - p < 2 || end - p < 2 + p[1]) break;
		int code = p[0], len = p[1];
		const uint8_t *v = p + 2;
		uint32_t x;
		if (len == 4) memcpy(&x, v, 4);
		if (code == 53 && len == 1) type = v[0];
		else if (code == 1 && len == 4) l->mask = x;
		else if (code == 3 && len >= 4) memcpy(&l->router, v, 4);
		else if (code == 54 && len == 4) l->server = x;
		else if (code == 51 && len == 4) l->time = ntohl(x);
		else if (code == 58 && len == 4) l->t1 = ntohl(x);
		else if (code == 59 && len == 4) l->t2 = ntohl(x);
		p += 2 + len;
	}
	return type;
}

static int prefix_of(uint32_t mask)
{
	uint32_t m = ntohl(mask);
	int n = 0;
	while (m & 0x80000000u) { n++; m <<= 1; }
	return m ? -1 : n;              /* holes in the mask: invalid */
}

/* ---- states ------------------------------------------------------------ */

static void forget_address(void)
{
	if (lease.addr) {
		rtnl_route4(&rt, 0, ifindex, 0, 0, lease.router);
		rtnl_addr4(&rt, 0, ifindex, lease.addr, prefix_of(lease.mask), 0, 0);
		say("address %s removed", ip(lease.addr));
	}
	memset(&lease, 0, sizeof lease);
}

static void discover(void)
{
	/* The packet socket keeps a "network is down" error from when the
	   link last went down; read it away so the first send works. */
	int e;
	socklen_t el = sizeof e;
	getsockopt(pfd, SOL_SOCKET, SO_ERROR, &e, &el);
	state = S_SELECTING;
	xid = rnd32();
	tries = 0;
	retry_ms = 2000;
	int r = send_broadcast(DISCOVER, 0, 0, 0);
	if (r) say("sending failed: %s", strerror(-r));
	deadline = now_ms() + retry_ms + rnd32() % 1000;
}

static void apply(const struct lease *l)
{
	int pfx = prefix_of(l->mask);
	if (pfx < 1 || pfx > 30) pfx = 24;
	uint32_t valid = l->time ? l->time : 3600;
	if (lease.addr && lease.addr != l->addr) forget_address();
	int r = rtnl_addr4(&rt, 1, ifindex, l->addr, pfx, valid, valid);
	if (r) say("cannot set address: %s", strerror(-r));
	if (l->router) {
		r = rtnl_route4(&rt, 1, ifindex, 0, 0, l->router);
		if (r) say("cannot set route: %s", strerror(-r));
	}
	if (!lease.addr || lease.addr != l->addr)
		say("address %s/%d, router %s, lease %u s", ip(l->addr), pfx, ip(l->router), valid);
	lease = *l;
	lease.time = valid;
	if (!lease.t1 || lease.t1 >= valid) lease.t1 = valid / 2;
	if (!lease.t2 || lease.t2 >= valid || lease.t2 <= lease.t1) lease.t2 = valid * 7 / 8;
	bound_at = now_ms();
	state = S_BOUND;
	deadline = bound_at + lease.t1 * 1000LL;
}

static void got_packet(const uint8_t *buf, size_t n)
{
	struct lease l;
	int type = parse(buf, n, &l);
	if (!type) return;
	if (state == S_SELECTING && type == OFFER && l.addr && l.server) {
		offer = l;
		state = S_REQUESTING;
		tries = 0;
		retry_ms = 2000;
		send_broadcast(REQUEST, 0, offer.addr, offer.server);
		deadline = now_ms() + retry_ms;
	} else if ((state == S_REQUESTING || state == S_RENEWING || state == S_REBINDING) && type == ACK) {
		if (!l.addr || (state == S_REQUESTING && l.addr != offer.addr)) return;
		if (!l.server) l.server = state == S_REQUESTING ? offer.server : lease.server;
		apply(&l);
	} else if ((state == S_REQUESTING || state == S_RENEWING || state == S_REBINDING) && type == NAK) {
		say("the router refused our address request; starting again");
		forget_address();
		discover();
	}
}

static void timer(void)
{
	long long t = now_ms();
	switch (state) {
	case S_SELECTING:
	case S_REQUESTING:
		if (++tries >= 4) { discover(); break; }          /* start over */
		retry_ms = retry_ms * 2 > 32000 ? 32000 : retry_ms * 2;
		if (state == S_SELECTING) send_broadcast(DISCOVER, 0, 0, 0);
		else send_broadcast(REQUEST, 0, offer.addr, offer.server);
		deadline = t + retry_ms + rnd32() % 1000;
		break;
	case S_BOUND:
	case S_RENEWING:
	case S_REBINDING: {
		long long since = t - bound_at;
		if (since >= lease.time * 1000LL) {
			say("lease expired");
			forget_address();
			discover();
			break;
		}
		if (since >= lease.t2 * 1000LL) {
			if (state != S_REBINDING) xid = rnd32();
			state = S_REBINDING;
			send_broadcast(REQUEST, lease.addr, 0, 0);
		} else {
			if (state != S_RENEWING) xid = rnd32();
			state = S_RENEWING;
			int r = send_unicast(REQUEST, lease.addr, lease.server);
			if (r) say("renewal failed to send: %s", strerror(-r));
		}
		/* Retry at half the remaining time to the next step, at least 60 s. */
		long long next = (state == S_RENEWING ? lease.t2 : lease.time) * 1000LL - since;
		deadline = t + (next / 2 > 60000 ? next / 2 : next < 60000 ? next : 60000);
		break;
	}
	}
}

/* ---- link state --------------------------------------------------------- */

static int link_up;

static void link_changed(int up)
{
	if (up == link_up) return;
	link_up = up;
	if (up) {
		rtnl_get_mac(&rt, ifindex, mac);
		rtnl_addr_flush(&rt, ifindex, AF_INET);
		memset(&lease, 0, sizeof lease);
		say("link up: asking for an address");
		discover();
	} else {
		forget_address();
		rtnl_addr_flush(&rt, ifindex, AF_INET);
		state = S_DOWN;
		deadline = 0;
	}
}

static int link_cb(const struct nlmsghdr *h, void *ctx)
{
	(void)ctx;
	if (h->nlmsg_type != RTM_NEWLINK && h->nlmsg_type != RTM_DELLINK) return 0;
	const struct ifinfomsg *i = NLMSG_DATA(h);
	const struct nlattr *tb[IFLA_MAX + 1];
	nla_parse(tb, IFLA_MAX, (const uint8_t *)i + NLMSG_ALIGN(sizeof *i), h->nlmsg_len - NLMSG_HDRLEN - NLMSG_ALIGN(sizeof *i));
	if (!tb[IFLA_IFNAME] || strcmp(nla_data(tb[IFLA_IFNAME]), ifname)) return 0;
	ifindex = i->ifi_index;
	int up = h->nlmsg_type == RTM_NEWLINK && tb[IFLA_OPERSTATE] && nla_u8(tb[IFLA_OPERSTATE]) == IF_OPER_UP &&
		 (i->ifi_flags & IFF_UP);
	link_changed(up);
	return 0;
}

static int open_packet(void)
{
	pfd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, htons(ETH_P_IP));
	if (pfd < 0) return -errno;
	/* Only UDP to port 68 reaches us: ip proto 17, not a fragment, udp dst 68. */
	struct sock_filter f[] = {
		BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 9),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_UDP, 0, 6),
		BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 6),
		BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x1fff, 4, 0),
		BPF_STMT(BPF_LDX | BPF_B | BPF_MSH, 0),
		BPF_STMT(BPF_LD | BPF_H | BPF_IND, 2),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, CLIENT_PORT, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, 0xffff),
		BPF_STMT(BPF_RET | BPF_K, 0),
	};
	struct sock_fprog prog = { sizeof f / sizeof f[0], f };
	if (setsockopt(pfd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof prog)) return -errno;
	struct sockaddr_ll a = { .sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_IP), .sll_ifindex = ifindex };
	if (bind(pfd, (struct sockaddr *)&a, sizeof a)) return -errno;
	return 0;
}

int main(int argc, char **argv)
{
	if (argc > 1) ifname = argv[1];
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stderr, NULL, _IOLBF, 0);
	if (nl_open(&rt, NETLINK_ROUTE) || nl_open(&ev, NETLINK_ROUTE)) { say("netlink: %s", strerror(errno)); return 1; }
	nl_join(&ev, RTNLGRP_LINK);
	rawfd = socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_RAW);
	if (rawfd < 0) { say("raw socket: %s", strerror(errno)); return 1; }
	/* Wait for the interface to exist: the kernel says when a link appears (no looking every second). */
	while (!(ifindex = if_nametoindex(ifname))) {
		static uint8_t skip[NL_BUFSZ];
		struct pollfd w = { .fd = ev.fd, .events = POLLIN };
		if (poll(&w, 1, -1) < 0 && errno != EINTR) { say("poll: %s", strerror(errno)); return 1; }
		while (nl_next_event(&ev, skip, sizeof skip) > 0) {}
	}
	int r = open_packet();
	if (r) { say("packet socket: %s", strerror(-r)); return 1; }
	struct nlmsg m;
	nl_begin(&m, RTM_GETLINK, NLM_F_DUMP);
	struct ifinfomsg i = { .ifi_family = AF_UNSPEC };
	nl_put(&m, &i, sizeof i);
	nl_request(&rt, &m, link_cb, NULL);
	for (;;) {
		struct pollfd p[2] = { { .fd = ev.fd, .events = POLLIN }, { .fd = pfd, .events = POLLIN } };
		int wait = -1;
		if (deadline) { long long d = deadline - now_ms(); wait = d < 0 ? 0 : d > 86400000 ? 86400000 : (int)d; }   /* (sleeps until the lease needs renewing) */
		if (poll(p, 2, wait) < 0 && errno != EINTR) { say("poll: %s", strerror(errno)); return 1; }
		static uint8_t buf[NL_BUFSZ];
		int n;
		while ((n = nl_next_event(&ev, buf, sizeof buf)) > 0) link_cb((const struct nlmsghdr *)buf, NULL);
		/* When the link goes down the kernel leaves an error ("network is down") on the packet socket, and poll() reports it
		   at once every time until it is read: without this, vdhcp ran a whole processor core at 100% from the moment vwifi
		   took the link down (a new random address before every search) until a network was joined, so for as long as no
		   saved network was in range. */
		if (p[1].revents & POLLERR) {
			int e;
			socklen_t el = sizeof e;
			getsockopt(pfd, SOL_SOCKET, SO_ERROR, &e, &el);
		}
		if (p[1].revents & POLLIN) {
			ssize_t k;
			for (int left = 64; left > 0 && (k = recv(pfd, buf, sizeof buf, 0)) > 0; left--)      /* (the timers run between floods) */
				if (state != S_DOWN) got_packet(buf, k);
		}
		if (deadline && now_ms() >= deadline) timer();
	}
}
