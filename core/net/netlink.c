/* See netlink.h. Kernel interface: include/uapi/linux/netlink.h,
   genetlink.h. */
#define _GNU_SOURCE
#include "netlink.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <linux/genetlink.h>

int nl_open(struct nlsock *s, int protocol)
{
	memset(s, 0, sizeof *s);
	s->fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, protocol);
	if (s->fd < 0) return -1;
	int on = 1, big = 1 << 20;
	setsockopt(s->fd, SOL_NETLINK, NETLINK_EXT_ACK, &on, sizeof on);
	setsockopt(s->fd, SOL_NETLINK, NETLINK_CAP_ACK, &on, sizeof on);
	setsockopt(s->fd, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);
	struct sockaddr_nl a = { .nl_family = AF_NETLINK };
	if (bind(s->fd, (struct sockaddr *)&a, sizeof a)) { close(s->fd); return -1; }
	socklen_t al = sizeof a;
	getsockname(s->fd, (struct sockaddr *)&a, &al);
	s->pid = a.nl_pid;
	s->seq = (uint32_t)getpid() << 16;
	return 0;
}

void nl_close(struct nlsock *s)
{
	if (s->fd >= 0) close(s->fd);
	free(s->queue);
	memset(s, 0, sizeof *s);
	s->fd = -1;
}

int nl_join(struct nlsock *s, uint32_t group)
{
	return setsockopt(s->fd, SOL_NETLINK, NETLINK_ADD_MEMBERSHIP, &group, sizeof group);
}

static struct nlmsghdr *hdr(struct nlmsg *m) { return (struct nlmsghdr *)m->buf; }

void nl_begin(struct nlmsg *m, uint16_t type, uint16_t flags)
{
	memset(m->buf, 0, NLMSG_HDRLEN);
	m->len = NLMSG_HDRLEN;
	hdr(m)->nlmsg_type = type;
	hdr(m)->nlmsg_flags = NLM_F_REQUEST | flags;
}

void nl_put(struct nlmsg *m, const void *data, size_t len)
{
	size_t al = NLMSG_ALIGN(len);
	if (m->len + al > sizeof m->buf) return;
	memcpy(m->buf + m->len, data, len);
	memset(m->buf + m->len + len, 0, al - len);
	m->len += al;
}

void genl_begin(struct nlmsg *m, uint16_t family, uint8_t cmd, uint16_t flags)
{
	nl_begin(m, family, flags);
	struct genlmsghdr g = { .cmd = cmd, .version = 1 };
	nl_put(m, &g, sizeof g);
}

void nla_put(struct nlmsg *m, uint16_t type, const void *data, size_t len)
{
	size_t total = NLA_ALIGN(NLA_HDRLEN + len);
	if (m->len + total > sizeof m->buf) return;
	struct nlattr *a = (struct nlattr *)(m->buf + m->len);
	a->nla_type = type;
	a->nla_len = NLA_HDRLEN + len;
	if (len) memcpy((uint8_t *)a + NLA_HDRLEN, data, len);
	memset((uint8_t *)a + NLA_HDRLEN + len, 0, total - NLA_HDRLEN - len);
	m->len += total;
}

void nla_put_u8(struct nlmsg *m, uint16_t t, uint8_t v) { nla_put(m, t, &v, 1); }
void nla_put_u16(struct nlmsg *m, uint16_t t, uint16_t v) { nla_put(m, t, &v, 2); }
void nla_put_u32(struct nlmsg *m, uint16_t t, uint32_t v) { nla_put(m, t, &v, 4); }
void nla_put_flag(struct nlmsg *m, uint16_t t) { nla_put(m, t, NULL, 0); }
void nla_put_str(struct nlmsg *m, uint16_t t, const char *s) { nla_put(m, t, s, strlen(s) + 1); }

size_t nla_nest_start(struct nlmsg *m, uint16_t type)
{
	size_t at = m->len;
	nla_put(m, type | NLA_F_NESTED, NULL, 0);
	return at;
}

void nla_nest_end(struct nlmsg *m, size_t at)
{
	struct nlattr *a = (struct nlattr *)(m->buf + at);
	a->nla_len = m->len - at;
}

static void enqueue(struct nlsock *s, const struct nlmsghdr *h)
{
	size_t need = s->qlen + NLMSG_ALIGN(h->nlmsg_len);
	if (need > s->qcap) {
		size_t cap = s->qcap ? s->qcap * 2 : 65536;
		while (cap < need) cap *= 2;
		uint8_t *q = realloc(s->queue, cap);
		if (!q) return;
		s->queue = q;
		s->qcap = cap;
	}
	memcpy(s->queue + s->qlen, h, h->nlmsg_len);
	s->qlen += NLMSG_ALIGN(h->nlmsg_len);
}

int nl_request(struct nlsock *s, struct nlmsg *m, nl_cb cb, void *ctx)
{
	struct nlmsghdr *h = hdr(m);
	h->nlmsg_len = m->len;
	h->nlmsg_seq = ++s->seq;
	h->nlmsg_flags |= NLM_F_ACK;
	h->nlmsg_pid = 0;
	struct sockaddr_nl to = { .nl_family = AF_NETLINK };
	if (sendto(s->fd, m->buf, m->len, 0, (struct sockaddr *)&to, sizeof to) < 0) return -errno;
	static uint8_t buf[NL_BUFSZ];
	int stop = 0, done = 0, result = 0;
	while (!done) {
		struct pollfd p = { .fd = s->fd, .events = POLLIN };
		if (poll(&p, 1, 5000) <= 0) return -ETIMEDOUT;
		ssize_t n = recv(s->fd, buf, sizeof buf, 0);
		if (n < 0) {
			if (errno == EINTR || errno == ENOBUFS) continue;   /* ENOBUFS: events were dropped */
			return -errno;
		}
		/* Go through the whole buffer: anything that isn't our reply is an
		   event and is kept, in order, for nl_next_event. */
		for (struct nlmsghdr *r = (struct nlmsghdr *)buf; NLMSG_OK(r, (size_t)n); r = NLMSG_NEXT(r, n)) {
			if (done || r->nlmsg_seq != h->nlmsg_seq || r->nlmsg_pid != s->pid) {
				enqueue(s, r);
				continue;
			}
			if (r->nlmsg_type == NLMSG_ERROR) {
				const struct nlmsgerr *e = NLMSG_DATA(r);
				result = e->error;                /* 0 = ACK */
				done = 1;
			} else if (r->nlmsg_type == NLMSG_DONE) {
				/* A dump ends here: the kernel sends no ACK after a dump. */
				if (r->nlmsg_len >= NLMSG_HDRLEN + sizeof(int)) result = *(const int *)NLMSG_DATA(r);
				done = 1;
			} else if (cb && !stop) {
				stop = cb(r, ctx);
			}
		}
	}
	return result;
}

int nl_next_event(struct nlsock *s, uint8_t *out, size_t max)
{
	static uint8_t buf[NL_BUFSZ];
	if (!s->qlen) {
		ssize_t n = recv(s->fd, buf, sizeof buf, MSG_DONTWAIT);
		if (n <= 0) return 0;
		for (struct nlmsghdr *r = (struct nlmsghdr *)buf; NLMSG_OK(r, (size_t)n); r = NLMSG_NEXT(r, n))
			enqueue(s, r);
		if (!s->qlen) return 0;
	}
	struct nlmsghdr *h = (struct nlmsghdr *)s->queue;
	size_t l = h->nlmsg_len, al = NLMSG_ALIGN(l);
	if (l > max) l = max;
	memcpy(out, h, l);
	memmove(s->queue, s->queue + al, s->qlen - al);
	s->qlen -= al;
	return (int)l;
}

void nla_iter_init(struct nla_iter *it, const void *data, size_t len)
{
	it->p = data;
	it->end = (const uint8_t *)data + len;
}

const struct nlattr *nla_next(struct nla_iter *it)
{
	if (it->p + NLA_HDRLEN > it->end) return NULL;
	const struct nlattr *a = (const struct nlattr *)it->p;
	if (a->nla_len < NLA_HDRLEN || it->p + a->nla_len > it->end) return NULL;
	it->p += NLA_ALIGN(a->nla_len);
	return a;
}

void nla_parse(const struct nlattr **tb, int max, const void *data, size_t len)
{
	memset(tb, 0, sizeof *tb * (max + 1));
	struct nla_iter it;
	nla_iter_init(&it, data, len);
	const struct nlattr *a;
	while ((a = nla_next(&it))) {
		int t = a->nla_type & NLA_TYPE_MASK;
		if (t <= max) tb[t] = a;
	}
}

void genl_parse(const struct nlattr **tb, int max, const struct nlmsghdr *h)
{
	const uint8_t *d = (const uint8_t *)NLMSG_DATA(h) + GENL_HDRLEN;
	size_t len = h->nlmsg_len - NLMSG_HDRLEN - GENL_HDRLEN;
	nla_parse(tb, max, d, len);
}

uint8_t genl_cmd(const struct nlmsghdr *h)
{
	return ((const struct genlmsghdr *)NLMSG_DATA(h))->cmd;
}

struct famctx { uint16_t id; struct genl_group *g; int ng; };

static int fam_cb(const struct nlmsghdr *h, void *ctx)
{
	struct famctx *f = ctx;
	const struct nlattr *tb[CTRL_ATTR_MAX + 1];
	genl_parse(tb, CTRL_ATTR_MAX, h);
	if (tb[CTRL_ATTR_FAMILY_ID]) f->id = nla_u16(tb[CTRL_ATTR_FAMILY_ID]);
	if (tb[CTRL_ATTR_MCAST_GROUPS]) {
		struct nla_iter it;
		nla_iter_init(&it, nla_data(tb[CTRL_ATTR_MCAST_GROUPS]), nla_len(tb[CTRL_ATTR_MCAST_GROUPS]));
		const struct nlattr *g;
		while ((g = nla_next(&it))) {
			const struct nlattr *gt[CTRL_ATTR_MCAST_GRP_MAX + 1];
			nla_parse(gt, CTRL_ATTR_MCAST_GRP_MAX, nla_data(g), nla_len(g));
			if (!gt[CTRL_ATTR_MCAST_GRP_NAME] || !gt[CTRL_ATTR_MCAST_GRP_ID]) continue;
			for (int i = 0; i < f->ng; i++)
				if (!strcmp(f->g[i].name, nla_data(gt[CTRL_ATTR_MCAST_GRP_NAME])))
					f->g[i].id = nla_u32(gt[CTRL_ATTR_MCAST_GRP_ID]);
		}
	}
	return 0;
}

int genl_family(struct nlsock *s, const char *name, uint16_t *id, struct genl_group *groups, int ngroups)
{
	struct nlmsg m;
	genl_begin(&m, GENL_ID_CTRL, CTRL_CMD_GETFAMILY, 0);
	nla_put_str(&m, CTRL_ATTR_FAMILY_NAME, name);
	struct famctx f = { 0, groups, ngroups };
	int r = nl_request(s, &m, fam_cb, &f);
	if (r) return r;
	if (!f.id) return -ENOENT;
	*id = f.id;
	return 0;
}
