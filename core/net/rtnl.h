/* Route netlink helpers: links, addresses, routes. */
#ifndef VOIDIX_RTNL_H
#define VOIDIX_RTNL_H
#include "netlink.h"
#include <stdint.h>

int rtnl_link_up(struct nlsock *s, int ifindex, int up);
int rtnl_set_mac(struct nlsock *s, int ifindex, const uint8_t mac[6]);
int rtnl_get_mac(struct nlsock *s, int ifindex, uint8_t mac[6]);
/* RFC 2863 operational state, the way wpa_supplicant does it: dormant
   link mode while there is no authorised connection, IF_OPER_UP once
   keys are in place. vdhcp waits for operstate "up". */
int rtnl_set_dormant_mode(struct nlsock *s, int ifindex);
int rtnl_set_operstate(struct nlsock *s, int ifindex, uint8_t operstate);

/* IPv4 address with lifetimes in seconds (0xffffffff = forever). */
int rtnl_addr4(struct nlsock *s, int add, int ifindex, uint32_t addr, int prefix,
	       uint32_t valid, uint32_t preferred);
/* Remove all addresses of a family (AF_INET / AF_INET6) from a link. */
int rtnl_addr_flush(struct nlsock *s, int ifindex, int family);
/* IPv4 route: dst/prefix via gw (0 = on-link). */
int rtnl_route4(struct nlsock *s, int add, int ifindex, uint32_t dst, int prefix, uint32_t gw);

/* Write a sysctl value under /proc/sys (e.g. "net/ipv6/conf/wlan0/use_tempaddr"). */
int sysctl_write(const char *path, const char *value);

#endif
