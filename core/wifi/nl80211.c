/* See nl80211.h. Kernel interface: include/uapi/linux/nl80211.h. */
#define _GNU_SOURCE
#include "nl80211.h"
#include "ie.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <linux/genetlink.h>
#include <linux/nl80211.h>

static void begin(struct wl *w, struct nlmsg *m, uint8_t cmd, uint16_t flags)
{
	genl_begin(m, w->fam, cmd, flags);
	if (w->ifindex) nla_put_u32(m, NL80211_ATTR_IFINDEX, w->ifindex);
}

struct ifctx { struct wl *w; const char *want; int found; };

static int if_cb(const struct nlmsghdr *h, void *ctx)
{
	struct ifctx *c = ctx;
	const struct nlattr *tb[NL80211_ATTR_MAX + 1];
	genl_parse(tb, NL80211_ATTR_MAX, h);
	if (c->found || !tb[NL80211_ATTR_IFINDEX] || !tb[NL80211_ATTR_IFNAME] || !tb[NL80211_ATTR_IFTYPE] ||
	    !tb[NL80211_ATTR_WIPHY])
		return 0;
	const char *name = nla_data(tb[NL80211_ATTR_IFNAME]);
	if (c->want ? strcmp(name, c->want) != 0 : nla_u32(tb[NL80211_ATTR_IFTYPE]) != NL80211_IFTYPE_STATION)
		return 0;
	c->w->ifindex = nla_u32(tb[NL80211_ATTR_IFINDEX]);
	c->w->wiphy = nla_u32(tb[NL80211_ATTR_WIPHY]);
	snprintf(c->w->ifname, sizeof c->w->ifname, "%s", name);
	c->found = 1;
	return 0;
}

static int ext_feature(const struct nlattr *a, int n)
{
	return a && (size_t)n / 8 < nla_len(a) && (((const uint8_t *)nla_data(a))[n / 8] >> (n % 8)) & 1;
}

static int wiphy_cb(const struct nlmsghdr *h, void *ctx)
{
	struct wl *w = ctx;
	const struct nlattr *tb[NL80211_ATTR_MAX + 1];
	genl_parse(tb, NL80211_ATTR_MAX, h);
	if (tb[NL80211_ATTR_FEATURE_FLAGS])
		w->random_scan = !!(nla_u32(tb[NL80211_ATTR_FEATURE_FLAGS]) & NL80211_FEATURE_SCAN_RANDOM_MAC_ADDR);
	if (tb[NL80211_ATTR_EXT_FEATURES]) {
		w->control_port_nl = ext_feature(tb[NL80211_ATTR_EXT_FEATURES],
						 NL80211_EXT_FEATURE_CONTROL_PORT_OVER_NL80211);
		w->live_mac = ext_feature(tb[NL80211_ATTR_EXT_FEATURES], NL80211_EXT_FEATURE_POWERED_ADDR_CHANGE);
	}
	if (tb[NL80211_ATTR_CIPHER_SUITES]) {
		const uint32_t *s = nla_data(tb[NL80211_ATTR_CIPHER_SUITES]);
		for (size_t i = 0; i < nla_len(tb[NL80211_ATTR_CIPHER_SUITES]) / 4; i++)
			if (s[i] == SUITE(CIPHER_BIP_CMAC)) w->have_bip = 1;
	}
	return 0;
}

int wl_open(struct wl *w, const char *ifname)
{
	memset(w, 0, sizeof *w);
	if (nl_open(&w->nl, NETLINK_GENERIC)) return -errno;
	struct genl_group g[2] = { { "scan", 0 }, { "mlme", 0 } };
	int r = genl_family(&w->nl, "nl80211", &w->fam, g, 2);
	if (r) return r;
	if (!g[0].id || !g[1].id) return -ENOENT;
	nl_join(&w->nl, g[0].id);
	nl_join(&w->nl, g[1].id);
	struct nlmsg m;
	struct ifctx c = { w, ifname, 0 };
	genl_begin(&m, w->fam, NL80211_CMD_GET_INTERFACE, NLM_F_DUMP);
	if ((r = nl_request(&w->nl, &m, if_cb, &c))) return r;
	if (!c.found) return -ENODEV;
	int ifi = w->ifindex;
	w->ifindex = 0;
	genl_begin(&m, w->fam, NL80211_CMD_GET_WIPHY, NLM_F_DUMP);
	nla_put_flag(&m, NL80211_ATTR_SPLIT_WIPHY_DUMP);
	nla_put_u32(&m, NL80211_ATTR_WIPHY, w->wiphy);
	r = nl_request(&w->nl, &m, wiphy_cb, w);
	w->ifindex = ifi;
	return r;
}

int wl_set_regdom(struct wl *w, const char *alpha2)
{
	struct nlmsg m;
	genl_begin(&m, w->fam, NL80211_CMD_REQ_SET_REG, 0);
	nla_put_str(&m, NL80211_ATTR_REG_ALPHA2, alpha2);
	return nl_request(&w->nl, &m, NULL, NULL);
}

int wl_scan(struct wl *w, int random_addr, const uint32_t *freqs, int nfreqs)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_TRIGGER_SCAN, 0);
	if (nfreqs) {                           /* (no name list at all = the card only listens) */
		size_t n = nla_nest_start(&m, NL80211_ATTR_SCAN_FREQUENCIES);
		for (int i = 0; i < nfreqs; i++) nla_put_u32(&m, i + 1, freqs[i]);
		nla_nest_end(&m, n);
	} else {
		size_t n = nla_nest_start(&m, NL80211_ATTR_SCAN_SSIDS);
		nla_put(&m, 1, NULL, 0);        /* wildcard only: never name saved networks */
		nla_nest_end(&m, n);
	}
	if (random_addr && w->random_scan)
		nla_put_u32(&m, NL80211_ATTR_SCAN_FLAGS, NL80211_SCAN_FLAG_RANDOM_ADDR);
	return nl_request(&w->nl, &m, NULL, NULL);
}

struct scanctx { struct bss *out; int max, n; };

static int scan_cb(const struct nlmsghdr *h, void *ctx)
{
	struct scanctx *c = ctx;
	const struct nlattr *tb[NL80211_ATTR_MAX + 1], *bt[NL80211_BSS_MAX + 1];
	genl_parse(tb, NL80211_ATTR_MAX, h);
	if (!tb[NL80211_ATTR_BSS] || c->n >= c->max) return 0;
	nla_parse(bt, NL80211_BSS_MAX, nla_data(tb[NL80211_ATTR_BSS]), nla_len(tb[NL80211_ATTR_BSS]));
	if (!bt[NL80211_BSS_BSSID] || nla_len(bt[NL80211_BSS_BSSID]) != 6 || !bt[NL80211_BSS_FREQUENCY])
		return 0;
	struct bss *b = &c->out[c->n];
	memset(b, 0, sizeof *b);
	memcpy(b->bssid, nla_data(bt[NL80211_BSS_BSSID]), 6);
	b->freq = nla_u32(bt[NL80211_BSS_FREQUENCY]);
	b->signal = bt[NL80211_BSS_SIGNAL_MBM] ? (int32_t)nla_u32(bt[NL80211_BSS_SIGNAL_MBM]) / 100 : -100;
	if (bt[NL80211_BSS_CAPABILITY]) b->capability = nla_u16(bt[NL80211_BSS_CAPABILITY]);
	if (bt[NL80211_BSS_STATUS]) b->associated = nla_u32(bt[NL80211_BSS_STATUS]) == NL80211_BSS_STATUS_ASSOCIATED;
	if (bt[NL80211_BSS_SEEN_MS_AGO]) b->seen_ms_ago = nla_u32(bt[NL80211_BSS_SEEN_MS_AGO]);
	if (bt[NL80211_BSS_INFORMATION_ELEMENTS] && nla_len(bt[NL80211_BSS_INFORMATION_ELEMENTS]) <= sizeof b->ies) {
		b->ies_len = nla_len(bt[NL80211_BSS_INFORMATION_ELEMENTS]);
		memcpy(b->ies, nla_data(bt[NL80211_BSS_INFORMATION_ELEMENTS]), b->ies_len);
	}
	if (bt[NL80211_BSS_BEACON_IES] && nla_len(bt[NL80211_BSS_BEACON_IES]) <= sizeof b->bies) {
		b->bies_len = nla_len(bt[NL80211_BSS_BEACON_IES]);
		memcpy(b->bies, nla_data(bt[NL80211_BSS_BEACON_IES]), b->bies_len);
	}
	const uint8_t *s = ie_find(b->ies, b->ies_len, IE_SSID);
	if (!s) s = ie_find(b->bies, b->bies_len, IE_SSID);
	if (s && s[1] <= 32) {
		b->ssid_len = s[1];
		memcpy(b->ssid, s + 2, s[1]);
	}
	c->n++;
	return 0;
}

int wl_scan_results(struct wl *w, struct bss *out, int max)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_GET_SCAN, NLM_F_DUMP);
	struct scanctx c = { out, max, 0 };
	int r = nl_request(&w->nl, &m, scan_cb, &c);
	return r ? r : c.n;
}

int wl_authenticate(struct wl *w, const struct bss *b, int auth_type, const uint8_t *sae, size_t sae_len)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_AUTHENTICATE, 0);
	nla_put(&m, NL80211_ATTR_MAC, b->bssid, 6);
	nla_put_u32(&m, NL80211_ATTR_WIPHY_FREQ, b->freq);
	nla_put(&m, NL80211_ATTR_SSID, b->ssid, b->ssid_len);
	nla_put_u32(&m, NL80211_ATTR_AUTH_TYPE, auth_type);
	if (sae_len) nla_put(&m, NL80211_ATTR_AUTH_DATA, sae, sae_len);
	return nl_request(&w->nl, &m, NULL, NULL);
}

int wl_associate(struct wl *w, const struct bss *b, const uint8_t *ies, size_t ies_len, int akm, int pmf)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_ASSOCIATE, 0);
	nla_put(&m, NL80211_ATTR_MAC, b->bssid, 6);
	nla_put_u32(&m, NL80211_ATTR_WIPHY_FREQ, b->freq);
	nla_put(&m, NL80211_ATTR_SSID, b->ssid, b->ssid_len);
	nla_put(&m, NL80211_ATTR_IE, ies, ies_len);
	uint32_t pairwise = SUITE(CIPHER_CCMP), group = SUITE(CIPHER_CCMP), akms = SUITE(akm);
	nla_put(&m, NL80211_ATTR_CIPHER_SUITES_PAIRWISE, &pairwise, 4);
	nla_put_u32(&m, NL80211_ATTR_CIPHER_SUITE_GROUP, group);
	nla_put(&m, NL80211_ATTR_AKM_SUITES, &akms, 4);
	nla_put_u32(&m, NL80211_ATTR_WPA_VERSIONS, akm == 8 ? NL80211_WPA_VERSION_3 : NL80211_WPA_VERSION_2);
	nla_put_u32(&m, NL80211_ATTR_USE_MFP, pmf ? NL80211_MFP_REQUIRED : NL80211_MFP_NO);
	/* Data frames stay blocked until wl_authorize (802.1X port control);
	   EAPOL frames go through our netlink socket only. */
	nla_put_flag(&m, NL80211_ATTR_CONTROL_PORT);
	nla_put_u16(&m, NL80211_ATTR_CONTROL_PORT_ETHERTYPE, 0x888e);
	nla_put_flag(&m, NL80211_ATTR_CONTROL_PORT_OVER_NL80211);
	nla_put_flag(&m, NL80211_ATTR_SOCKET_OWNER);
	return nl_request(&w->nl, &m, NULL, NULL);
}

int wl_deauthenticate(struct wl *w, const uint8_t bssid[6], uint16_t reason)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_DEAUTHENTICATE, 0);
	nla_put(&m, NL80211_ATTR_MAC, bssid, 6);
	nla_put_u16(&m, NL80211_ATTR_REASON_CODE, reason);
	return nl_request(&w->nl, &m, NULL, NULL);
}

int wl_tx_eapol(struct wl *w, const uint8_t dst[6], const uint8_t *frame, size_t len)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_CONTROL_PORT_FRAME, 0);
	nla_put(&m, NL80211_ATTR_MAC, dst, 6);
	nla_put_u16(&m, NL80211_ATTR_CONTROL_PORT_ETHERTYPE, 0x888e);
	nla_put(&m, NL80211_ATTR_FRAME, frame, len);
	nla_put_flag(&m, NL80211_ATTR_DONT_WAIT_FOR_ACK);
	return nl_request(&w->nl, &m, NULL, NULL);
}

int wl_new_key(struct wl *w, const uint8_t *mac, int idx, uint32_t cipher,
	       const uint8_t *key, size_t keylen, const uint8_t *seq, size_t seqlen)
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_NEW_KEY, 0);
	if (mac) nla_put(&m, NL80211_ATTR_MAC, mac, 6);
	size_t n = nla_nest_start(&m, NL80211_ATTR_KEY);
	nla_put(&m, NL80211_KEY_DATA, key, keylen);
	nla_put_u8(&m, NL80211_KEY_IDX, idx);
	nla_put_u32(&m, NL80211_KEY_CIPHER, cipher);
	if (seqlen) nla_put(&m, NL80211_KEY_SEQ, seq, seqlen);
	nla_put_u32(&m, NL80211_KEY_TYPE, mac ? NL80211_KEYTYPE_PAIRWISE : NL80211_KEYTYPE_GROUP);
	nla_nest_end(&m, n);
	int r = nl_request(&w->nl, &m, NULL, NULL);
	memset(m.buf, 0, sizeof m.buf);        /* the message held key material */
	return r;
}

int wl_authorize(struct wl *w, const uint8_t bssid[6])
{
	struct nlmsg m;
	begin(w, &m, NL80211_CMD_SET_STATION, 0);
	nla_put(&m, NL80211_ATTR_MAC, bssid, 6);
	struct nl80211_sta_flag_update f = { .mask = 1u << NL80211_STA_FLAG_AUTHORIZED,
					     .set = 1u << NL80211_STA_FLAG_AUTHORIZED };
	nla_put(&m, NL80211_ATTR_STA_FLAGS2, &f, sizeof f);
	return nl_request(&w->nl, &m, NULL, NULL);
}

int wl_next_event(struct wl *w, struct wl_ev *ev)
{
	static uint8_t buf[NL_BUFSZ];
	memset(ev, 0, sizeof *ev);
	for (;;) {
		int n = nl_next_event(&w->nl, buf, sizeof buf);
		if (n <= 0) return WL_EV_NONE;
		const struct nlmsghdr *h = (const struct nlmsghdr *)buf;
		if (h->nlmsg_type != w->fam || (size_t)n < NLMSG_HDRLEN + GENL_HDRLEN) continue;
		const struct nlattr *tb[NL80211_ATTR_MAX + 1];
		genl_parse(tb, NL80211_ATTR_MAX, h);
		if (!tb[NL80211_ATTR_IFINDEX] || (int)nla_u32(tb[NL80211_ATTR_IFINDEX]) != w->ifindex) continue;
		if (tb[NL80211_ATTR_MAC] && nla_len(tb[NL80211_ATTR_MAC]) == 6)
			memcpy(ev->mac, nla_data(tb[NL80211_ATTR_MAC]), 6);
		if (tb[NL80211_ATTR_FRAME]) {
			ev->frame = nla_data(tb[NL80211_ATTR_FRAME]);
			ev->frame_len = nla_len(tb[NL80211_ATTR_FRAME]);
		}
		ev->timed_out = !!tb[NL80211_ATTR_TIMED_OUT];
		uint8_t cmd = genl_cmd(h);
		/* Management frame events carry no MAC attribute: the sender is
		   the frame's second address. */
		if (!tb[NL80211_ATTR_MAC] && ev->frame && ev->frame_len >= 24 && cmd != NL80211_CMD_CONTROL_PORT_FRAME)
			memcpy(ev->mac, ev->frame + 10, 6);
		switch (cmd) {
		case NL80211_CMD_NEW_SCAN_RESULTS: ev->type = WL_EV_SCAN_DONE; break;
		case NL80211_CMD_SCAN_ABORTED: ev->type = WL_EV_SCAN_ABORTED; break;
		case NL80211_CMD_AUTHENTICATE: ev->type = WL_EV_AUTH; break;
		case NL80211_CMD_ASSOCIATE: ev->type = WL_EV_ASSOC; break;
		case NL80211_CMD_CONTROL_PORT_FRAME:
			ev->type = WL_EV_EAPOL;
			ev->unencrypted = !!tb[NL80211_ATTR_CONTROL_PORT_NO_ENCRYPT];
			if (!tb[NL80211_ATTR_CONTROL_PORT_ETHERTYPE] ||
			    nla_u16(tb[NL80211_ATTR_CONTROL_PORT_ETHERTYPE]) != 0x888e) continue;
			break;
		case NL80211_CMD_DISCONNECT:
			ev->type = WL_EV_DISCONNECT;
			if (tb[NL80211_ATTR_REASON_CODE]) ev->reason = nla_u16(tb[NL80211_ATTR_REASON_CODE]);
			ev->by_ap = !!tb[NL80211_ATTR_DISCONNECTED_BY_AP];
			break;
		case NL80211_CMD_DEAUTHENTICATE:
		case NL80211_CMD_DISASSOCIATE:
			/* Protected (or our own) deauth/disassoc. The frame's reason
			   code follows the 24-byte header. */
			ev->type = WL_EV_DISCONNECT;
			if (ev->frame && ev->frame_len >= 26) ev->reason = ev->frame[24] | ev->frame[25] << 8;
			ev->by_ap = 1;
			break;
		default:
			ev->type = WL_EV_OTHER;
		}
		return ev->type;
	}
}
