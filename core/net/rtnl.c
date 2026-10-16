/* See rtnl.h. Kernel interface: include/uapi/linux/rtnetlink.h,
   if_link.h, if_addr.h. */
#define _GNU_SOURCE
#include "rtnl.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <linux/if.h>
#include <linux/if_addr.h>
#include <linux/if_link.h>
#include <linux/rtnetlink.h>

static void link_begin(struct nlmsg *m, int ifindex, unsigned flags, unsigned change)
{
	nl_begin(m, RTM_SETLINK, 0);
	struct ifinfomsg i = { .ifi_family = AF_UNSPEC, .ifi_index = ifindex,
			       .ifi_flags = flags, .ifi_change = change };
	nl_put(m, &i, sizeof i);
}

int rtnl_link_up(struct nlsock *s, int ifindex, int up)
{
	struct nlmsg m;
	link_begin(&m, ifindex, up ? IFF_UP : 0, IFF_UP);
	return nl_request(s, &m, NULL, NULL);
}

int rtnl_set_mac(struct nlsock *s, int ifindex, const uint8_t mac[6])
{
	struct nlmsg m;
	link_begin(&m, ifindex, 0, 0);
	nla_put(&m, IFLA_ADDRESS, mac, 6);
	return nl_request(s, &m, NULL, NULL);
}

struct macctx { uint8_t *mac; int found; };

static int mac_cb(const struct nlmsghdr *h, void *ctx)
{
	struct macctx *c = ctx;
	if (h->nlmsg_type != RTM_NEWLINK) return 0;
	const struct ifinfomsg *i = NLMSG_DATA(h);
	const struct nlattr *tb[IFLA_MAX + 1];
	nla_parse(tb, IFLA_MAX, (const uint8_t *)i + NLMSG_ALIGN(sizeof *i),
		  h->nlmsg_len - NLMSG_HDRLEN - NLMSG_ALIGN(sizeof *i));
	if (tb[IFLA_ADDRESS] && nla_len(tb[IFLA_ADDRESS]) == 6) {
		memcpy(c->mac, nla_data(tb[IFLA_ADDRESS]), 6);
		c->found = 1;
	}
	return 1;
}

int rtnl_get_mac(struct nlsock *s, int ifindex, uint8_t mac[6])
{
	struct nlmsg m;
	nl_begin(&m, RTM_GETLINK, 0);
	struct ifinfomsg i = { .ifi_family = AF_UNSPEC, .ifi_index = ifindex };
	nl_put(&m, &i, sizeof i);
	struct macctx c = { mac, 0 };
	int r = nl_request(s, &m, mac_cb, &c);
	if (r) return r;
	return c.found ? 0 : -ENOENT;
}

int rtnl_set_dormant_mode(struct nlsock *s, int ifindex)
{
	struct nlmsg m;
	link_begin(&m, ifindex, 0, 0);
	nla_put_u8(&m, IFLA_LINKMODE, IF_LINK_MODE_DORMANT);
	nla_put_u8(&m, IFLA_OPERSTATE, IF_OPER_DORMANT);
	return nl_request(s, &m, NULL, NULL);
}

int rtnl_set_operstate(struct nlsock *s, int ifindex, uint8_t operstate)
{
	struct nlmsg m;
	link_begin(&m, ifindex, 0, 0);
	nla_put_u8(&m, IFLA_OPERSTATE, operstate);
	return nl_request(s, &m, NULL, NULL);
}

int rtnl_addr4(struct nlsock *s, int add, int ifindex, uint32_t addr, int prefix,
	       uint32_t valid, uint32_t preferred)
{
	struct nlmsg m;
	nl_begin(&m, add ? RTM_NEWADDR : RTM_DELADDR, add ? NLM_F_CREATE | NLM_F_REPLACE : 0);
	struct ifaddrmsg a = { .ifa_family = AF_INET, .ifa_prefixlen = prefix,
			       .ifa_scope = RT_SCOPE_UNIVERSE, .ifa_index = ifindex };
	nl_put(&m, &a, sizeof a);
	nla_put(&m, IFA_LOCAL, &addr, 4);
	nla_put(&m, IFA_ADDRESS, &addr, 4);
	if (add) {
		if (prefix < 31) {
			uint32_t mask = prefix ? htonl(~0u << (32 - prefix)) : 0;
			uint32_t brd = addr | ~mask;
			nla_put(&m, IFA_BROADCAST, &brd, 4);
		}
		struct ifa_cacheinfo ci = { .ifa_prefered = preferred, .ifa_valid = valid };
		nla_put(&m, IFA_CACHEINFO, &ci, sizeof ci);
	}
	return nl_request(s, &m, NULL, NULL);
}

struct flushctx { int ifindex, family; uint8_t msgs[16][128]; size_t lens[16]; int n; };

static int flush_cb(const struct nlmsghdr *h, void *ctx)
{
	struct flushctx *c = ctx;
	if (h->nlmsg_type != RTM_NEWADDR) return 0;
	const struct ifaddrmsg *a = NLMSG_DATA(h);
	if ((int)a->ifa_index != c->ifindex || a->ifa_family != c->family) return 0;
	if (c->n < 16 && h->nlmsg_len <= sizeof c->msgs[0]) {
		memcpy(c->msgs[c->n], h, h->nlmsg_len);
		c->lens[c->n++] = h->nlmsg_len;
	}
	return 0;
}

int rtnl_addr_flush(struct nlsock *s, int ifindex, int family)
{
	static struct flushctx c;
	memset(&c, 0, sizeof c);
	c.ifindex = ifindex;
	c.family = family;
	struct nlmsg m;
	nl_begin(&m, RTM_GETADDR, NLM_F_DUMP);
	struct ifaddrmsg a = { .ifa_family = family };
	nl_put(&m, &a, sizeof a);
	int r = nl_request(s, &m, flush_cb, &c);
	if (r) return r;
	for (int i = 0; i < c.n; i++) {
		const struct nlmsghdr *h = (const struct nlmsghdr *)c.msgs[i];
		nl_begin(&m, RTM_DELADDR, 0);
		nl_put(&m, NLMSG_DATA(h), h->nlmsg_len - NLMSG_HDRLEN);
		nl_request(s, &m, NULL, NULL);
	}
	return 0;
}

int rtnl_route4(struct nlsock *s, int add, int ifindex, uint32_t dst, int prefix, uint32_t gw)
{
	struct nlmsg m;
	nl_begin(&m, add ? RTM_NEWROUTE : RTM_DELROUTE, add ? NLM_F_CREATE | NLM_F_REPLACE : 0);
	struct rtmsg r = { .rtm_family = AF_INET, .rtm_dst_len = prefix, .rtm_table = RT_TABLE_MAIN,
			   .rtm_protocol = RTPROT_DHCP, .rtm_scope = gw ? RT_SCOPE_UNIVERSE : RT_SCOPE_LINK,
			   .rtm_type = RTN_UNICAST };
	nl_put(&m, &r, sizeof r);
	if (prefix) nla_put(&m, RTA_DST, &dst, 4);
	if (gw) nla_put(&m, RTA_GATEWAY, &gw, 4);
	nla_put_u32(&m, RTA_OIF, ifindex);
	return nl_request(s, &m, NULL, NULL);
}

int sysctl_write(const char *path, const char *value)
{
	char p[256];
	snprintf(p, sizeof p, "/proc/sys/%s", path);
	int fd = open(p, O_WRONLY | O_CLOEXEC);
	if (fd < 0) return -errno;
	ssize_t n = write(fd, value, strlen(value));
	int e = n < 0 ? -errno : 0;
	close(fd);
	return e;
}
