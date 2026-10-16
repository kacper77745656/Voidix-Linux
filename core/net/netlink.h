/* Minimal netlink (no libnl): generic netlink for nl80211, route netlink
   for links, addresses and routes. Shared by vwifi and vdhcp. */
#ifndef VOIDIX_NETLINK_H
#define VOIDIX_NETLINK_H
#include <stdint.h>
#include <stddef.h>
#include <linux/netlink.h>

#define NL_BUFSZ 65536

struct nlmsg {                 /* a message being built */
	uint8_t buf[8192];
	size_t len;
};

struct nlsock {
	int fd;
	uint32_t seq;
	uint32_t pid;              /* our port id */
	/* Messages that arrived while waiting for a reply (events etc.). */
	uint8_t *queue;
	size_t qlen, qcap;
};

int nl_open(struct nlsock *s, int protocol);
void nl_close(struct nlsock *s);
int nl_join(struct nlsock *s, uint32_t group);

/* Building messages. */
void nl_begin(struct nlmsg *m, uint16_t type, uint16_t flags);
void nl_put(struct nlmsg *m, const void *data, size_t len);          /* raw payload */
void genl_begin(struct nlmsg *m, uint16_t family, uint8_t cmd, uint16_t flags);
void nla_put(struct nlmsg *m, uint16_t type, const void *data, size_t len);
void nla_put_u8(struct nlmsg *m, uint16_t type, uint8_t v);
void nla_put_u16(struct nlmsg *m, uint16_t type, uint16_t v);
void nla_put_u32(struct nlmsg *m, uint16_t type, uint32_t v);
void nla_put_flag(struct nlmsg *m, uint16_t type);
void nla_put_str(struct nlmsg *m, uint16_t type, const char *s);
size_t nla_nest_start(struct nlmsg *m, uint16_t type);
void nla_nest_end(struct nlmsg *m, size_t at);

/* Send a request and wait for its ACK/error. For dumps or replies, cb is
   called with each reply message (return nonzero to stop collecting).
   Other messages that arrive meanwhile are queued for nl_next_event.
   Returns 0, or -errno from the kernel. */
typedef int (*nl_cb)(const struct nlmsghdr *h, void *ctx);
int nl_request(struct nlsock *s, struct nlmsg *m, nl_cb cb, void *ctx);
/* Next queued or newly received message (non-blocking). Copies into buf;
   returns length, 0 if none. */
int nl_next_event(struct nlsock *s, uint8_t *buf, size_t max);

/* Attributes. */
struct nla_iter { const uint8_t *p, *end; };
void nla_iter_init(struct nla_iter *it, const void *data, size_t len);
const struct nlattr *nla_next(struct nla_iter *it);
static inline const void *nla_data(const struct nlattr *a) { return (const uint8_t *)a + NLA_HDRLEN; }
static inline size_t nla_len(const struct nlattr *a) { return a->nla_len - NLA_HDRLEN; }
static inline uint8_t nla_u8(const struct nlattr *a) { return *(const uint8_t *)nla_data(a); }
static inline uint16_t nla_u16(const struct nlattr *a) { return *(const uint16_t *)nla_data(a); }
static inline uint32_t nla_u32(const struct nlattr *a) { return *(const uint32_t *)nla_data(a); }
/* Index attributes of a block by type (tb has max+1 entries). */
void nla_parse(const struct nlattr **tb, int max, const void *data, size_t len);
/* Attributes of a generic netlink message (after the genl header). */
void genl_parse(const struct nlattr **tb, int max, const struct nlmsghdr *h);
uint8_t genl_cmd(const struct nlmsghdr *h);

/* Resolve a generic netlink family; fills multicast group ids by name. */
struct genl_group { const char *name; uint32_t id; };
int genl_family(struct nlsock *s, const char *name, uint16_t *id, struct genl_group *groups, int ngroups);

#endif
