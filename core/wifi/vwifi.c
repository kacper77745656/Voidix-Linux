/* vwifi: joins saved Wi-Fi networks (WPA2/WPA3-Personal, password
   networks only) and keeps the connection up.

   - Every connection attempt uses a new random MAC address; scans use a
     random address too. Scans never name saved networks (no directed
     probes), so they don't announce where you have been.
   - Authentication, association and the key handshakes are done here (the
     kernel's user-space MLME mode); EAPOL frames come over netlink only.
   - Data is blocked by the kernel until the keys are in and we open the
     port; then the link's operational state goes "up", which vdhcp waits for.
   - Saved networks: /var/lib/voidix/wifi/networks (mode 600, owner vwifi).
   - The channels where they were last heard: the file `channels` next to it.
     Connecting listens there first, which takes a fraction of a second and
     sends nothing; only then are all channels searched (over 3 s).
   - Control: /run/vwifi/control, a line protocol used by the `wifi` command
     and by vpower (`pause sleep|airplane|user`, `resume sleep|airplane|user`: while
     any reason is active the Wi-Fi is disconnected and stays so; "user" is the
     Wi-Fi switch of the desktop's quick panel).
   - Logs name networks by their number in the saved list and never print
     router (BSSID) addresses, so a shared log doesn't reveal locations.

   Runs as its own user with only the network-admin capability. */
#define _GNU_SOURCE
#include "chans.h"
#include "eapol.h"
#include "ie.h"
#include "nl80211.h"
#include "sae.h"
#include "wpa_crypto.h"
#include "../net/rtnl.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <linux/if.h>
#include <linux/nl80211.h>

#ifndef NET_DIR                         /* (the test sets its own) */
#define NET_DIR   "/var/lib/voidix/wifi"
#endif
#define NET_FILE  NET_DIR "/networks"
#define CHAN_FILE NET_DIR "/channels"
#define CTL_PATH  "/run/vwifi/control"
#define MAX_NETS  64
#define MAX_BSS   96
#define MAX_CLIENTS 8

struct net {
	uint8_t ssid[32]; size_t ssid_len;
	char pass[65];
	uint8_t pmk[32];
	int bad_password;               /* not tried again until re-added */
	int suspect;                    /* handshakes that died after message 2 */
	struct chans ch;                /* where it was last heard */
};

enum { ST_OFF, ST_IDLE, ST_SCAN, ST_AUTH, ST_ASSOC, ST_4WAY, ST_UP, ST_WAIT, ST_PAUSED };
static const char *const state_names[] = { "off", "idle", "scanning", "connecting", "connecting",
					   "connecting", "connected", "waiting", "paused" };
#define PAUSE_SLEEP    1
#define PAUSE_AIRPLANE 2
#define PAUSE_USER     4
static int pause_mask;                  /* why the Wi-Fi is paused (0 = running) */

static struct net nets[MAX_NETS];
static int nnets;
static struct wl wl;
static struct nlsock rt;
static int have_wl;
static struct bss bsses[MAX_BSS];
static int nbss;

static int state = ST_OFF;
static long long deadline;
static struct bss cur;
static int curnet = -1;                 /* index into nets */
static int cur_akm, cur_pmf;
static struct supp supp;
static uint8_t own_mac[6];
static int sent_m2;
static struct sae *sae;                 /* WPA3 password exchange in progress */
static int sae_h2e, sae_stage, sae_tokens;   /* stage 1: commit sent, 2: confirm sent */
static uint8_t sae_early_confirm[64];
static size_t sae_early_len;
static int attempts;
static char note[160];
static struct { uint8_t bssid[6]; long long until; } avoid[16];

static struct client { int fd; char in[1024]; size_t inlen; int want_scan; int watch; } clients[MAX_CLIENTS];
static int ctl_fd = -1;
static int user_scan;                   /* a scan for `wifi scan` is running */
static int quick;                       /* the search that runs listens on the known channels only (2: for the second time) */
static long long scan_at;               /* when it began */
static int card_on;                     /* the link is up: the card takes a new address while it runs */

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

static const char *band(uint32_t freq)
{
	return freq >= 5925 ? "6 GHz" : freq >= 4900 ? "5 GHz" : "2.4 GHz";
}

static void hexstr(char *out, const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", p[i]);
	out[2 * n] = 0;
}

static int unhex(const char *s, uint8_t *out, size_t max)
{
	size_t n = strlen(s);
	if (n % 2 || n / 2 > max) return -1;
	for (size_t i = 0; i < n / 2; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
		out[i] = v;
	}
	return n / 2;
}

/* ---- saved networks ---------------------------------------------------- */

static int find_net(const uint8_t *ssid, size_t len)
{
	for (int i = 0; i < nnets; i++)
		if (nets[i].ssid_len == len && !memcmp(nets[i].ssid, ssid, len)) return i;
	return -1;
}

static void load_networks(void)
{
	FILE *f = fopen(NET_FILE, "r");
	if (!f) return;
	char line[256];
	while (fgets(line, sizeof line, f) && nnets < MAX_NETS) {
		char a[80], b[140];
		if (line[0] == '#' || sscanf(line, "%79s %139s", a, b) != 2) continue;
		struct net *n = &nets[nnets];
		memset(n, 0, sizeof *n);
		int sl = unhex(a, n->ssid, 32), pl = unhex(b, (uint8_t *)n->pass, 64);
		if (sl < 1 || pl < 8) continue;
		n->ssid_len = sl;
		n->pass[pl] = 0;
		if (wpa_psk(n->pass, n->ssid, n->ssid_len, n->pmk)) { wc_wipe(n, sizeof *n); continue; }
		nnets++;
	}
	wc_wipe(line, sizeof line);
	fclose(f);
	say("%d saved network%s", nnets, nnets == 1 ? "" : "s");
}

static int save_networks(void)
{
	int fd = open(NET_FILE ".new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) { say("cannot save networks: %s", strerror(errno)); return -1; }
	FILE *f = fdopen(fd, "w");
	fprintf(f, "# Saved Wi-Fi networks (vwifi): name and password, hex-encoded.\n");
	for (int i = 0; i < nnets; i++) {
		char a[65], b[129];
		hexstr(a, nets[i].ssid, nets[i].ssid_len);
		hexstr(b, (const uint8_t *)nets[i].pass, strlen(nets[i].pass));
		fprintf(f, "%s %s\n", a, b);
		wc_wipe(b, sizeof b);
	}
	fflush(f);
	int ok = !ferror(f) && !fsync(fd);
	fclose(f);
	if (!ok || rename(NET_FILE ".new", NET_FILE)) { say("cannot save networks: %s", strerror(errno)); return -1; }
	int d = open(NET_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (d >= 0) { fsync(d); close(d); }
	return 0;
}

/* ---- where saved networks were last heard ----------------------------- */

static unsigned used_seq;

/* The file: one line for each network, the one used last first: its name (hex) and its channels in MHz. */
static char chan_file[MAX_NETS * 90 + 1];       /* as it is on the disk */

static size_t chan_text(char *text, size_t size)
{
	size_t n = 0;
	text[0] = 0;
	for (unsigned below = ~0u;;) {
		const struct net *b = NULL;
		for (int i = 0; i < nnets; i++)
			if (nets[i].ch.used && nets[i].ch.used < below && (!b || nets[i].ch.used > b->ch.used)) b = &nets[i];
		if (!b) return n;
		below = b->ch.used;
		hexstr(text + n, b->ssid, b->ssid_len);
		n += 2 * b->ssid_len;
		for (int i = 0; i < b->ch.n; i++) n += snprintf(text + n, size - n, " %u", b->ch.f[i]);
		n += snprintf(text + n, size - n, "\n");
	}
}

static void load_channels(void)
{
	FILE *f = fopen(CHAN_FILE, "r");
	if (!f) return;
	char line[160];
	int order[MAX_NETS], n = 0;
	while (fgets(line, sizeof line, f) && n < MAX_NETS) {
		uint8_t ssid[32];
		char *t = strtok(line, " \n");
		int sl = t ? unhex(t, ssid, sizeof ssid) : -1, i = sl > 0 ? find_net(ssid, sl) : -1;
		if (i < 0 || nets[i].ch.n) continue;
		uint32_t fr[CHANS_NET];
		int k = 0;
		while (k < CHANS_NET && (t = strtok(NULL, " \n"))) {
			unsigned long v = strtoul(t, NULL, 10);
			if (v >= 2400 && v <= 7200) fr[k++] = v;
		}
		if (!k) continue;
		chans_learn(&nets[i].ch, fr, k);
		order[n++] = i;
	}
	fclose(f);
	for (int i = n - 1; i >= 0; i--) nets[order[i]].ch.used = ++used_seq;
	chan_text(chan_file, sizeof chan_file);
}

/* Written only when something is new: at home that is once. Losing it costs one full search, so it need not reach the disk at once. */
static void save_channels(void)
{
	char text[sizeof chan_file];
	size_t n = chan_text(text, sizeof text);
	if (!strcmp(text, chan_file)) return;
	int fd = open(CHAN_FILE ".new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	int ok = fd >= 0 && write(fd, text, n) == (ssize_t)n;
	if (fd >= 0) close(fd);
	if (ok && !rename(CHAN_FILE ".new", CHAN_FILE)) memcpy(chan_file, text, n + 1);
	else unlink(CHAN_FILE ".new");
}

/* 5/6 GHz: several times faster and less crowded, so when strong enough it wins however strong 2.4 GHz is (with 10 dB more for
   it, as until 2026-12-27, the desk next to the router got 2.4 GHz). */
static int score(const struct bss *b)
{
	return b->signal + (b->freq < 4900 ? 0 : b->signal >= CHANS_STRONG ? 60 : 10);
}

/* Remember the channels on which the saved network was heard in the last search. */
static void learn(struct net *n)
{
	uint32_t f[CHANS_NET];
	int k = 0;
	while (k < CHANS_NET) {
		const struct bss *best = NULL;
		for (int i = 0; i < nbss; i++) {
			const struct bss *b = &bsses[i];
			int have = b->ssid_len != n->ssid_len || memcmp(b->ssid, n->ssid, n->ssid_len);
			for (int j = 0; j < k; j++) have |= f[j] == b->freq;
			if (!have && (!best || score(b) > score(best))) best = b;
		}
		if (!best) break;
		f[k++] = best->freq;
	}
	chans_learn(&n->ch, f, k);
}

/* ---- security of a network ------------------------------------------- */

enum { SEC_OPEN, SEC_WPA1, SEC_TKIP, SEC_ENTERPRISE, SEC_WPA2, SEC_WPA2_WPA3, SEC_WPA3, SEC_OTHER };
static const char *const sec_names[] = { "open", "wpa1", "tkip", "enterprise", "wpa2", "wpa2/wpa3", "wpa3", "other" };

static const uint8_t *bss_ie(const struct bss *b, int id)
{
	const uint8_t *e = ie_find(b->ies, b->ies_len, id);
	return e ? e : ie_find(b->bies, b->bies_len, id);
}

/* What kind of network this is, and how we would join it (akm, pmf; 0
   akm = we can't). */
/* allow_sae: we have a password (SAE can't use a raw 64-hex-digit key). */
static int security(const struct bss *b, int allow_sae, int *akm, int *pmf)
{
	*akm = *pmf = 0;
	const uint8_t *rsn = bss_ie(b, IE_RSN);
	if (!rsn) {
		const uint8_t *it = b->ies, *e;
		while ((e = ie_next(&it, b->ies + b->ies_len)))
			if (e[0] == IE_VENDOR && e[1] >= 4 && !memcmp(e + 2, "\x00\x50\xf2\x01", 4)) return SEC_WPA1;
		return (b->capability & 0x10) ? SEC_WPA1 : SEC_OPEN;
	}
	struct rsn_info r;
	if (rsn_parse(rsn, &r)) return SEC_OTHER;
	int psk = !!(r.akms & 1u << AKM_PSK), sha = !!(r.akms & 1u << AKM_PSK_SHA256), sae = !!(r.akms & 1u << AKM_SAE);
	int kind = sae && (psk || sha) ? SEC_WPA2_WPA3 : sae ? SEC_WPA3 : (psk || sha) ? SEC_WPA2 :
		   (r.akms & (1u << 1 | 1u << 5)) ? SEC_ENTERPRISE : SEC_OTHER;
	if (r.group != CIPHER_CCMP || !(r.pairwise & 1u << CIPHER_CCMP))
		return kind == SEC_OTHER || kind == SEC_ENTERPRISE ? kind : SEC_TKIP;
	int mfpc = !!(r.caps & RSN_CAP_MFPC), mfpr = !!(r.caps & RSN_CAP_MFPR);
	int bip_ok = wl.have_bip && (r.group_mgmt == 0 || r.group_mgmt == CIPHER_BIP_CMAC);
	/* WPA3 (SAE) first; it always uses protected management frames. */
	if (sae && mfpc && bip_ok && allow_sae) { *akm = AKM_SAE; *pmf = 1; }
	else if (sha && mfpc && bip_ok) { *akm = AKM_PSK_SHA256; *pmf = 1; }
	else if (psk && (!mfpr || bip_ok)) { *akm = AKM_PSK; *pmf = mfpc && bip_ok; }
	return kind;
}

/* ---- connecting ------------------------------------------------------- */

static int avoided(const uint8_t *bssid)
{
	long long t = now_ms();
	for (int i = 0; i < 16; i++)
		if (avoid[i].until > t && !memcmp(avoid[i].bssid, bssid, 6)) return 1;
	return 0;
}

static void avoid_for(const uint8_t *bssid, int ms)
{
	int slot = 0;
	for (int i = 1; i < 16; i++) if (avoid[i].until < avoid[slot].until) slot = i;
	memcpy(avoid[slot].bssid, bssid, 6);
	avoid[slot].until = now_ms() + ms;
}

static int usable_networks(void)
{
	int n = 0;
	for (int i = 0; i < nnets; i++) n += !nets[i].bad_password;
	return n;
}

static int ipv6_off(int off)
{
	char p[96];
	snprintf(p, sizeof p, "net/ipv6/conf/%s/disable_ipv6", wl.ifname);
	return sysctl_write(p, off ? "1" : "0");
}

/* The new address while the card runs. Switching the card off and on for it restarts the card's firmware, most of a second.
   What the restart also did, dropping every IPv6 address of the connection before, is done by switching IPv6 off here and on
   again when the new secret is in. */
static int live_mac(const uint8_t mac[6])
{
	uint8_t now[6] = { 0 };
	if (!card_on || !wl.live_mac || ipv6_off(1)) return 0;
	return !rtnl_set_mac(&rt, wl.ifindex, mac) && !rtnl_get_mac(&rt, wl.ifindex, now) && !memcmp(now, mac, 6);
}

/* quickly: at the first try; when that did not work, the card is restarted. */
static void new_mac(int quickly)
{
	uint8_t mac[6];
	wc_random(mac, 6);
	mac[0] = (mac[0] & 0xfc) | 0x02;        /* unicast, locally administered */
	int r = 0;
	if (!quickly || !live_mac(mac)) {
		rtnl_link_up(&rt, wl.ifindex, 0);
		r = rtnl_set_mac(&rt, wl.ifindex, mac);
	}
	if (r) say("cannot set a random address: %s", strerror(-r));
	char p[96], v[48];
	/* IPv6: nothing from the hardware, and nothing that outlives this connection. The kernel makes the link-local address
	   and the fixed address of a network from a secret (mixed with the card's real hardware address, which never
	   changes). With one secret per start-up, as before, a router saw the same IPv6 addresses again after every reconnect
	   and could tell that the "new" device (new random MAC) was the old one. A new secret for every connection gives new
	   addresses every time. Outgoing connections use temporary addresses on top. */
	uint8_t sec[16];
	wc_random(sec, sizeof sec);
	snprintf(v, sizeof v, "%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x", sec[0], sec[1], sec[2],
		 sec[3], sec[4], sec[5], sec[6], sec[7], sec[8], sec[9], sec[10], sec[11], sec[12], sec[13], sec[14], sec[15]);
	snprintf(p, sizeof p, "net/ipv6/conf/%s/stable_secret", wl.ifname);
	if (sysctl_write(p, v)) {                   /* (writing it also selects the address mode that uses it) */
		static int said;
		if (!said++) say("cannot give IPv6 a new secret for this connection; using one per start-up");
		snprintf(p, sizeof p, "net/ipv6/conf/%s/addr_gen_mode", wl.ifname);
		sysctl_write(p, "3");
	}
	wc_wipe(sec, sizeof sec);
	wc_wipe(v, sizeof v);
	snprintf(p, sizeof p, "net/ipv6/conf/%s/use_tempaddr", wl.ifname);
	sysctl_write(p, "2");
	ipv6_off(0);
	r = rtnl_link_up(&rt, wl.ifindex, 1);   /* (nothing to do for a card that kept running) */
	if (r) say("cannot switch Wi-Fi on: %s", r == -ERFKILL ? "switched off (rfkill)" : strerror(-r));
	card_on = !r;
	rtnl_get_mac(&rt, wl.ifindex, own_mac);
}

static void wait_retry(void)
{
	/* Fewer searches when nothing saved is near: from 1 s up to every 5 minutes. A switch of the Wi-Fi,
	   waking up or a new saved network starts again from the beginning. */
	static const int delay[] = { 1000, 2000, 5000, 10000, 30000, 60000, 120000, 300000 };
	int i = attempts < 8 ? attempts : 7;
	state = ST_WAIT;
	deadline = now_ms() + delay[i];
}

/* Look for saved networks: only on the channels where they were last heard (quick), or on all. */
static void search(int quickly)
{
	uint32_t f[CHANS_QUICK];
	int n = 0, r = -1;
	quick = 0;
	if (quickly) {
		const struct chans *c[MAX_NETS];
		int k = 0;
		for (int i = 0; i < nnets; i++) if (!nets[i].bad_password) c[k++] = &nets[i].ch;
		n = chans_quick(c, k, f, CHANS_QUICK);
	}
	scan_at = now_ms();
	if (n && !(r = wl_scan(&wl, 1, f, n))) quick = 1;
	if (r) r = wl_scan(&wl, 1, NULL, 0);
	if (r) {
		if (r != -EBUSY) { say("scan failed: %s", strerror(-r)); card_on = 0; }
		state = ST_WAIT;
		deadline = now_ms() + 1000;
		return;
	}
	state = ST_SCAN;
	deadline = scan_at + (quick ? 4000 : 15000);
}

static void start_attempt(void)
{
	note[0] = 0;
	if (!usable_networks()) {
		state = ST_IDLE;
		deadline = 0;
		return;
	}
	new_mac(attempts == 0);
	search(attempts == 0);
}

static void fail(const char *why)
{
	if (state >= ST_AUTH && state <= ST_UP) wl_deauthenticate(&wl, cur.bssid, 3 /* leaving */);
	if (curnet >= 0) say("network %d: %s", curnet + 1, why);
	else say("%s", why);
	snprintf(note, sizeof note, "%s", why);
	supp_clear(&supp);
	sae_free(sae);
	sae = NULL;
	rtnl_set_operstate(&rt, wl.ifindex, IF_OPER_DORMANT);
	avoid_for(cur.bssid, 30000);
	attempts++;
	curnet = -1;
	wait_retry();
}

/* A handshake that died after we sent message 2 and never saw a valid
   message 3 usually means the password is wrong. */
static void handshake_died(void)
{
	if (curnet < 0 || !sent_m2 || supp.completed) return;
	struct net *n = &nets[curnet];
	if (++n->suspect >= 2) {
		n->bad_password = 1;
		say("network %d: the password seems to be wrong; not trying it again until it is re-added", curnet + 1);
	}
}

/* SAE frames: transaction number and status, then the body. */
static void sae_send(int trans, int status, const uint8_t *body, size_t len)
{
	uint8_t d[600];
	d[0] = trans; d[1] = 0;
	d[2] = status & 0xff; d[3] = status >> 8;
	memcpy(d + 4, body, len);
	int r = wl_authenticate(&wl, &cur, NL80211_AUTHTYPE_SAE, d, len + 4);
	wc_wipe(d, sizeof d);
	if (r) fail("authentication request failed");
}

static void sae_send_commit(void)
{
	uint8_t c[512];
	size_t n = sae_write_commit(sae, c, sizeof c);
	if (!n) { fail("WPA3 commit failed"); return; }
	sae_stage = 1;
	sae_send(1, sae_h2e ? SAE_STATUS_H2E : SAE_STATUS_OK, c, n);
}

static void start_assoc(void);

/* The access point's confirm: proves it knows the password (and that we do). */
static void sae_peer_confirm(const uint8_t *body, size_t len)
{
	if (sae_check_confirm(sae, body, len)) {
		handshake_died();
		fail("WPA3 password exchange failed (wrong password?)");
		return;
	}
	memcpy(supp.pmk, sae_pmk(sae), 32);
	sae_free(sae);
	sae = NULL;
	start_assoc();
}

static void sae_frame(const uint8_t *f, size_t len)
{
	if (len < 30) return;
	unsigned trans = f[26] | f[27] << 8, status = f[28] | f[29] << 8;
	const uint8_t *body = f + 30;
	size_t blen = len - 30;
	if (trans == 1) {
		if (status == SAE_STATUS_TOKEN) {
			if (++sae_tokens > 3 || sae_set_token(sae, body, blen)) { fail("router keeps asking for a token"); return; }
			sae_send_commit();
			return;
		}
		if (status == SAE_STATUS_GROUP) { fail("router doesn't support our WPA3 group (P-256)"); return; }
		if (status != (sae_h2e ? SAE_STATUS_H2E : SAE_STATUS_OK)) {
			char m[64];
			snprintf(m, sizeof m, "router refused us (status %u)", status);
			fail(m);
			return;
		}
		if (sae_stage != 1) return;                   /* a repeat of its commit */
		if (sae_process_commit(sae, body, blen)) { fail("invalid WPA3 commit from the router"); return; }
		uint8_t c[64];
		size_t n = sae_write_confirm(sae, c, sizeof c);
		sae_stage = 2;
		sent_m2 = 1;                                  /* a silent router from here suggests a wrong password */
		sae_send(2, 0, c, n);
		if (state == ST_AUTH && sae_early_len) sae_peer_confirm(sae_early_confirm, sae_early_len);
	} else if (trans == 2) {
		if (status) {
			char m[64];
			snprintf(m, sizeof m, "router refused our WPA3 confirm (status %u)", status);
			if (sae_stage == 2) handshake_died();     /* what a wrong password looks like */
			fail(m);
			return;
		}
		if (sae_stage < 2) {                          /* came before we answered its commit */
			if (blen <= sizeof sae_early_confirm) { memcpy(sae_early_confirm, body, blen); sae_early_len = blen; }
			return;
		}
		sae_peer_confirm(body, blen);
	}
}

static void join(struct bss *b, int net, int akm, int pmf)
{
	cur = *b;
	curnet = net;
	cur_akm = akm;
	cur_pmf = pmf;
	supp_clear(&supp);
	supp.akm = akm;
	supp.pmf = pmf;
	memcpy(supp.pmk, nets[net].pmk, 32);
	memcpy(supp.aa, b->bssid, 6);
	memcpy(supp.spa, own_mac, 6);
	const uint8_t *x = bss_ie(b, IE_RSNXE);
	sae_h2e = akm == AKM_SAE && x && x[1] >= 1 && (x[2] & RSNX_SAE_H2E);
	supp.own_ie_len = rsn_build(supp.own_ie, akm, wl.have_bip, akm == AKM_SAE);
	supp.own_ie_len += rsnxe_build(supp.own_ie + supp.own_ie_len, sae_h2e);
	const uint8_t *ies[2] = { b->bies, b->ies };
	size_t lens[2] = { b->bies_len, b->ies_len };
	for (int i = 0; i < 2; i++) {
		const uint8_t *e = ie_find(ies[i], lens[i], IE_RSN);
		if (e && e[1] + 2u <= sizeof supp.ap_rsn[0]) { memcpy(supp.ap_rsn[i], e, e[1] + 2); supp.ap_rsn_len[i] = e[1] + 2; }
		e = ie_find(ies[i], lens[i], IE_RSNXE);
		if (e && e[1] + 2u <= sizeof supp.ap_rsnxe[0]) { memcpy(supp.ap_rsnxe[i], e, e[1] + 2); supp.ap_rsnxe_len[i] = e[1] + 2; }
	}
	sent_m2 = 0;
	say("network %d: joining on %s (%u MHz, %d dBm, %s%s)", net + 1, band(b->freq), b->freq, b->signal,
	    akm == AKM_PSK ? "WPA2" : akm == AKM_PSK_SHA256 ? "WPA2-SHA256" : sae_h2e ? "WPA3, hash-to-element" : "WPA3",
	    pmf ? ", protected management frames" : "");
	state = ST_AUTH;
	deadline = now_ms() + 5000;
	if (akm == AKM_SAE) {
		sae_free(sae);
		sae = sae_new();
		sae_stage = sae_tokens = 0;
		sae_early_len = 0;
		if (!sae || sae_prepare(sae, own_mac, b->bssid, nets[net].pass, b->ssid, b->ssid_len, sae_h2e)) {
			fail("WPA3 password exchange could not start");
			return;
		}
		sae_send_commit();
		return;
	}
	int r = wl_authenticate(&wl, b, NL80211_AUTHTYPE_OPEN_SYSTEM, NULL, 0);
	if (r) fail("authentication request failed");
}

static void start_assoc(void)
{
	state = ST_ASSOC;
	deadline = now_ms() + 5000;
	if (wl_associate(&wl, &cur, supp.own_ie, supp.own_ie_len, cur_akm, cur_pmf)) fail("association request failed");
}

/* Join the best saved network heard. After a quick look only one that was heard just now and is good enough: 0 = none, all
   channels have to be searched. */
static int pick_and_join(int quickly)
{
	int best = -1, best_net = -1, best_akm = 0, best_pmf = 0, best_score = -1000;
	long long age = now_ms() - scan_at + 100;
	for (int i = 0; i < nbss; i++) {
		struct bss *b = &bsses[i];
		int n = b->ssid_len ? find_net(b->ssid, b->ssid_len) : -1;
		if (n < 0 || nets[n].bad_password || avoided(b->bssid)) continue;
		if (quickly && (b->seen_ms_ago > age || !chans_good(&nets[n].ch, b->freq, b->signal))) continue;
		int akm, pmf;
		security(b, strlen(nets[n].pass) < 64, &akm, &pmf);
		if (!akm) continue;
		if (score(b) > best_score) { best = i; best_net = n; best_akm = akm; best_pmf = pmf; best_score = score(b); }
	}
	if (best < 0) {
		if (quickly) return 0;
		snprintf(note, sizeof note, "no saved network in range");
		attempts++;
		wait_retry();
		return 1;
	}
	join(&bsses[best], best_net, best_akm, best_pmf);
	return 1;
}

/* A saved network was heard on 2.4 GHz only, although it has a faster band too. On most 5 GHz channels a router may only be
   listened for (radar), and one announcement is easily missed. */
static int missed_fast(void)
{
	long long age = now_ms() - scan_at + 100;
	int missed = 0;
	for (int i = 0; i < nbss; i++) {
		int n = bsses[i].ssid_len && bsses[i].seen_ms_ago <= age ? find_net(bsses[i].ssid, bsses[i].ssid_len) : -1;
		if (n < 0) continue;
		if (bsses[i].freq >= 4900) return 0;
		missed |= bsses[i].signal >= CHANS_STRONG && !chans_good(&nets[n].ch, bsses[i].freq, bsses[i].signal);
	}
	return missed;
}

/* ---- control clients ---------------------------------------------------- */

static void reply(struct client *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void reply(struct client *c, const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	if (n > 0 && c->fd >= 0) send(c->fd, buf, n < (int)sizeof buf ? n : (int)sizeof buf - 1, MSG_NOSIGNAL);
}

static void send_scan(struct client *c)
{
	int order[MAX_BSS];
	for (int i = 0; i < nbss; i++) order[i] = i;
	for (int i = 1; i < nbss; i++)
		for (int j = i; j > 0 && bsses[order[j]].signal > bsses[order[j - 1]].signal; j--) {
			int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t;
		}
	for (int k = 0; k < nbss; k++) {
		struct bss *b = &bsses[order[k]];
		int akm, pmf, sec = security(b, 1, &akm, &pmf);
		char ssid[65];
		hexstr(ssid, b->ssid, b->ssid_len);
		reply(c, "bss %02x:%02x:%02x:%02x:%02x:%02x %u %d %s %d %d %s\n", b->bssid[0], b->bssid[1], b->bssid[2],
		      b->bssid[3], b->bssid[4], b->bssid[5], b->freq, b->signal, sec_names[sec], akm != 0,
		      b->ssid_len ? find_net(b->ssid, b->ssid_len) >= 0 : 0, b->ssid_len ? ssid : "-");
	}
	reply(c, "end\n");
}

/* Why the Wi-Fi is paused, as a phrase (sentence = 1, for a note or an error) or for the log (0). */
static const char *pause_why(int sentence)
{
	if (pause_mask & PAUSE_AIRPLANE) return "airplane mode";
	if (pause_mask & PAUSE_USER) return "turned off";
	return sentence ? "the laptop is locked or asleep" : "locked or asleep";
}

/* Make the state match pause_mask: disconnect and hold, or start again. */
static void apply_pause(void)
{
	if (!have_wl) return;
	if (pause_mask && state != ST_PAUSED) {
		if (state >= ST_AUTH && state <= ST_UP) {
			wl_deauthenticate(&wl, cur.bssid, 3);
			supp_clear(&supp);
		}
		rtnl_set_operstate(&rt, wl.ifindex, IF_OPER_DORMANT);
		/* Airplane mode and the Wi-Fi switch: the radio itself goes off (the interface down: the driver stops the card's
		   firmware and the card can sleep). Before 2026-11-22 only the programs were stopped and the card stayed on.
		   While locked or asleep it stays up: waking reconnects at once. */
		if (pause_mask & (PAUSE_AIRPLANE | PAUSE_USER)) {
			int r = rtnl_link_up(&rt, wl.ifindex, 0);
			card_on = 0;
			if (r) say("cannot switch the Wi-Fi radio off: %s", strerror(-r));
		}
		curnet = -1;
		attempts = 0;
		state = ST_PAUSED;
		deadline = 0;
		snprintf(note, sizeof note, "paused: %s", pause_why(1));
		say("Wi-Fi paused (%s)", pause_why(0));
	} else if (pause_mask && state == ST_PAUSED && (pause_mask & (PAUSE_AIRPLANE | PAUSE_USER))) {
		rtnl_link_up(&rt, wl.ifindex, 0);           /* paused for sleep first, then airplane mode or the switch: radio off now */
		card_on = 0;
	} else if (!pause_mask && state == ST_PAUSED) {
		say("Wi-Fi resumed");
		state = ST_IDLE;
		attempts = 0;
		if (!usable_networks()) new_mac(1);         /* the radio back on (for `wifi scan`) even with nothing to join */
		start_attempt();
	}
}

static void command(struct client *c, char *line)
{
	char *argv[4] = { 0 };
	int argc = 0;
	for (char *t = strtok(line, " \r\n"); t && argc < 4; t = strtok(NULL, " \r\n")) argv[argc++] = t;
	if (!argc) return;
	if (!strcmp(argv[0], "status")) {
		reply(c, "state %s\n", state_names[state]);
		if (have_wl) reply(c, "interface %s\n", wl.ifname);
		if (state >= ST_AUTH && state <= ST_UP && curnet >= 0) {
			char ssid[65];
			hexstr(ssid, nets[curnet].ssid, nets[curnet].ssid_len);
			reply(c, "network %s\n", ssid);
			reply(c, "bssid %02x:%02x:%02x:%02x:%02x:%02x\n", cur.bssid[0], cur.bssid[1], cur.bssid[2],
			      cur.bssid[3], cur.bssid[4], cur.bssid[5]);
			reply(c, "freq %u\nsignal %d\nsecurity %s%s\n", cur.freq, cur.signal,
			      cur_akm == AKM_PSK ? "wpa2" : cur_akm == AKM_PSK_SHA256 ? "wpa2-sha256" : sae_h2e ? "wpa3-h2e" : "wpa3",
			      cur_pmf ? "+pmf" : "");
		}
		if (have_wl) reply(c, "mac %02x:%02x:%02x:%02x:%02x:%02x\n", own_mac[0], own_mac[1], own_mac[2],
				   own_mac[3], own_mac[4], own_mac[5]);
		if (note[0] && state != ST_UP) reply(c, "note %s\n", note);
		for (int i = 0; i < nnets; i++)
			if (nets[i].bad_password) {
				char ssid[65];
				hexstr(ssid, nets[i].ssid, nets[i].ssid_len);
				reply(c, "wrong-password %s\n", ssid);
			}
		reply(c, "end\n");
	} else if (!strcmp(argv[0], "watch")) {             /* stay connected and hear "changed" when the state changes (vpower) */
		c->watch = 1;
		reply(c, "ok\nend\n");
	} else if (!strcmp(argv[0], "list")) {
		for (int i = 0; i < nnets; i++) {
			char ssid[65];
			hexstr(ssid, nets[i].ssid, nets[i].ssid_len);
			reply(c, "net %s %s\n", ssid, nets[i].bad_password ? "wrong-password" : "ok");
		}
		reply(c, "end\n");
	} else if (!strcmp(argv[0], "scan")) {
		if (!have_wl) { reply(c, "error no Wi-Fi device\nend\n"); return; }
		if (state == ST_PAUSED) { reply(c, "error Wi-Fi is paused (%s)\nend\n", pause_why(1)); return; }
		if (state >= ST_AUTH && state <= ST_4WAY) { reply(c, "error busy joining a network; try again in a moment\nend\n"); return; }
		c->want_scan = 1;
		if (state == ST_SCAN || user_scan) return;          /* results come with the running scan */
		int r = wl_scan(&wl, state != ST_UP, NULL, 0);
		if (r) { c->want_scan = 0; reply(c, "error scan failed: %s\nend\n", strerror(-r)); return; }
		user_scan = 1;
	} else if ((!strcmp(argv[0], "pause") || !strcmp(argv[0], "resume")) && argc == 2) {
		int bit = !strcmp(argv[1], "sleep") ? PAUSE_SLEEP : !strcmp(argv[1], "airplane") ? PAUSE_AIRPLANE : !strcmp(argv[1], "user") ? PAUSE_USER : 0;
		if (!bit) { reply(c, "error pause/resume what? (sleep, airplane or user)\nend\n"); return; }
		if (argv[0][0] == 'p') pause_mask |= bit;
		else pause_mask &= ~bit;
		apply_pause();
		reply(c, "ok\nend\n");
	} else if (!strcmp(argv[0], "add") && argc == 3) {
		uint8_t ssid[32];
		char pass[65];
		int sl = unhex(argv[1], ssid, 32), pl = unhex(argv[2], (uint8_t *)pass, 64);
		if (sl < 1) { reply(c, "error the name must be 1 to 32 bytes\nend\n"); return; }
		if (pl < 0) pl = 0;
		pass[pl] = 0;
		uint8_t pmk[32];
		if (wpa_psk(pass, ssid, sl, pmk)) {
			wc_wipe(pass, sizeof pass);
			reply(c, "error the password must be 8 to 63 characters (or 64 hex digits)\nend\n");
			return;
		}
		int i = find_net(ssid, sl);
		if (i < 0) {
			if (nnets == MAX_NETS) { reply(c, "error too many saved networks\nend\n"); return; }
			i = nnets++;
		}
		struct net *n = &nets[i];
		struct chans ch = n->ch;
		memset(n, 0, sizeof *n);
		n->ch = ch;
		memcpy(n->ssid, ssid, sl);
		n->ssid_len = sl;
		memcpy(n->pass, pass, pl + 1);
		memcpy(n->pmk, pmk, 32);
		wc_wipe(pass, sizeof pass);
		wc_wipe(pmk, sizeof pmk);
		learn(n);                                       /* (it was in the list the user picked it from) */
		save_networks();
		say("network %d saved", i + 1);
		reply(c, "ok\nend\n");
		if (have_wl && !pause_mask && (state == ST_IDLE || state == ST_WAIT)) { attempts = 0; start_attempt(); }
	} else if (!strcmp(argv[0], "forget") && argc == 2) {
		uint8_t ssid[32];
		int sl = unhex(argv[1], ssid, 32), i = sl > 0 ? find_net(ssid, sl) : -1;
		if (i < 0) { reply(c, "error that network is not saved\nend\n"); return; }
		if (curnet == i && state >= ST_AUTH && state <= ST_UP) {
			wl_deauthenticate(&wl, cur.bssid, 3);
			supp_clear(&supp);
			rtnl_set_operstate(&rt, wl.ifindex, IF_OPER_DORMANT);
			curnet = -1;
			state = ST_WAIT;
			deadline = now_ms() + 1000;
		}
		wc_wipe(&nets[i], sizeof nets[i]);
		memmove(&nets[i], &nets[i + 1], (nnets - i - 1) * sizeof nets[0]);
		nnets--;
		wc_wipe(&nets[nnets], sizeof nets[0]);
		if (curnet > i) curnet--;
		save_networks();
		save_channels();
		say("saved network %d forgotten", i + 1);
		reply(c, "ok\nend\n");
	} else {
		reply(c, "error unknown command\nend\n");
	}
}

static void client_close(struct client *c)
{
	wc_wipe(c->in, sizeof c->in);
	close(c->fd);
	c->fd = -1;
	c->inlen = 0;
	c->want_scan = 0;
	c->watch = 0;
}

static void client_read(struct client *c)
{
	ssize_t n = recv(c->fd, c->in + c->inlen, sizeof c->in - 1 - c->inlen, MSG_DONTWAIT);
	if (n <= 0) { if (n == 0 || (errno != EAGAIN && errno != EINTR)) client_close(c); return; }
	c->inlen += n;
	char *nl;
	while (c->fd >= 0 && (nl = memchr(c->in, '\n', c->inlen))) {
		*nl = 0;
		size_t used = nl - c->in + 1;
		command(c, c->in);
		wc_wipe(c->in, used);
		memmove(c->in, c->in + used, c->inlen - used);
		c->inlen -= used;
	}
	if (c->fd >= 0 && c->inlen == sizeof c->in - 1) client_close(c);
}

static void client_accept(void)
{
	int fd = accept4(ctl_fd, NULL, NULL, SOCK_CLOEXEC);
	if (fd < 0) return;
	struct ucred cr;
	socklen_t l = sizeof cr;
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) || (cr.uid != 0 && cr.uid != getuid())) { close(fd); return; }
	struct timeval tv = { 1, 0 };
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (clients[i].fd < 0) { clients[i].fd = fd; clients[i].inlen = 0; clients[i].want_scan = 0; return; }
	close(fd);
}

static void read_results(void)
{
	int n = wl_scan_results(&wl, bsses, MAX_BSS);
	nbss = n > 0 ? n : 0;
	for (int i = 0; i < nnets; i++) learn(&nets[i]);
}

static void scan_finished(int ok)
{
	if (ok) read_results();
	user_scan = 0;
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (clients[i].fd >= 0 && clients[i].want_scan) {
			clients[i].want_scan = 0;
			if (ok) send_scan(&clients[i]);
			else reply(&clients[i], "error the scan was stopped\nend\n");
		}
}

/* Tell the watchers (vpower, for the shell) when the state or the network changed: instead of being asked every 2 s. */
static void notify_watchers(void)
{
	static int last_state = -1, last_net = -2, last_bad = -1;
	int bad = 0;
	for (int i = 0; i < nnets; i++) bad += nets[i].bad_password;
	if (state == last_state && curnet == last_net && bad == last_bad) return;
	last_state = state; last_net = curnet; last_bad = bad;
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (clients[i].fd >= 0 && clients[i].watch) send(clients[i].fd, "changed\n", 8, MSG_NOSIGNAL | MSG_DONTWAIT);
}

/* ---- events ----------------------------------------------------------- */

static void install_keys(const struct supp_out *o)
{
	int r = 0;
	if (o->install_ptk) r |= wl_new_key(&wl, cur.bssid, 0, SUITE(CIPHER_CCMP), supp.ptk.tk, 16, NULL, 0);
	if (o->install_gtk) r |= wl_new_key(&wl, NULL, o->gtk_idx, SUITE(CIPHER_CCMP), o->gtk, o->gtk_len, o->gtk_rsc, 6);
	if (o->install_igtk) r |= wl_new_key(&wl, NULL, o->igtk_idx, SUITE(CIPHER_BIP_CMAC), o->igtk, 16, o->ipn, 6);
	if (r) say("installing keys failed");
}

static void eapol(const struct wl_ev *ev)
{
	if (memcmp(ev->mac, cur.bssid, 6)) return;
	struct supp_out o;
	int act = supp_rx(&supp, ev->frame, ev->frame_len, !ev->unencrypted, &o);
	if (!act) {
		say("network %d: frame ignored: %s", curnet + 1, o.msg);
		wc_wipe(&o, sizeof o);
		return;
	}
	if (o.deauth) {
		fail(o.msg);
		wc_wipe(&o, sizeof o);
		return;
	}
	if (o.txlen && wl_tx_eapol(&wl, cur.bssid, o.tx, o.txlen)) say("sending a handshake frame failed");
	if (!supp.completed) sent_m2 = 1;
	install_keys(&o);
	if (o.authorize && state != ST_UP) {
		int r = wl_authorize(&wl, cur.bssid);
		if (r) { say("opening the connection failed: %s", strerror(-r)); wc_wipe(&o, sizeof o); fail("could not open the connection"); return; }
		rtnl_set_operstate(&rt, wl.ifindex, IF_OPER_UP);
		state = ST_UP;
		deadline = 0;
		attempts = 0;
		nets[curnet].suspect = 0;
		note[0] = 0;
		say("network %d: connected", curnet + 1);
		nets[curnet].ch.used = ++used_seq;
		save_channels();
	} else if (state == ST_UP) {
		say("network %d: %s", curnet + 1, o.msg);
	}
	wc_wipe(&o, sizeof o);
}

static void event(const struct wl_ev *ev)
{
	switch (ev->type) {
	case WL_EV_SCAN_DONE:
	case WL_EV_SCAN_ABORTED: {
		int ok = ev->type == WL_EV_SCAN_DONE;
		if (state == ST_SCAN && quick) {
			int asked = 0;                  /* someone wants the list of networks: that needs all channels */
			for (int i = 0; i < MAX_CLIENTS; i++) asked |= clients[i].fd >= 0 && clients[i].want_scan;
			if (ok) read_results();
			if (!ok || asked || !pick_and_join(1)) {
				int again = ok && !asked && quick == 1 && missed_fast();
				search(again);          /* once more takes 0.2 s, all channels 4 s */
				if (again && quick) quick = 2;
			}
			break;
		}
		scan_finished(ok);
		if (state == ST_SCAN) {
			if (ok) pick_and_join(0);
			else { state = ST_WAIT; deadline = now_ms() + 1000; }
		}
		break;
	}
	case WL_EV_AUTH:
		if (state != ST_AUTH || memcmp(ev->mac, cur.bssid, 6)) break;
		if (ev->timed_out || ev->frame_len < 30) {
			if (cur_akm == AKM_SAE && sae_stage == 2) handshake_died();
			fail("no answer from the router");
			break;
		}
		if (cur_akm == AKM_SAE) { sae_frame(ev->frame, ev->frame_len); break; }
		{
			unsigned status = ev->frame[28] | ev->frame[29] << 8;
			if (status) { char m[64]; snprintf(m, sizeof m, "router refused us (status %u)", status); fail(m); break; }
		}
		start_assoc();
		break;
	case WL_EV_ASSOC:
		if (state != ST_ASSOC || memcmp(ev->mac, cur.bssid, 6)) break;
		if (ev->timed_out || ev->frame_len < 28) { fail("no answer from the router"); break; }
		{
			unsigned status = ev->frame[26] | ev->frame[27] << 8;
			if (status) { char m[64]; snprintf(m, sizeof m, "router refused to associate (status %u)", status); fail(m); break; }
		}
		state = ST_4WAY;
		deadline = now_ms() + 8000;
		break;
	case WL_EV_EAPOL:
		if (state == ST_ASSOC) state = ST_4WAY;
		if (state == ST_4WAY || state == ST_UP) eapol(ev);
		break;
	case WL_EV_DISCONNECT:
		if (state < ST_AUTH || state > ST_UP) break;
		if (state == ST_UP) {
			say("network %d: disconnected (reason %u)", curnet + 1, ev->reason);
			supp_clear(&supp);
			rtnl_set_operstate(&rt, wl.ifindex, IF_OPER_DORMANT);
			curnet = -1;
			attempts = 0;
			state = ST_WAIT;
			deadline = now_ms() + 500;
		} else {
			if (state == ST_4WAY) handshake_died();
			char m[64];
			snprintf(m, sizeof m, "router dropped us during %s (reason %u)",
				 state == ST_4WAY ? "the key handshake" : "joining", ev->reason);
			state = ST_WAIT;        /* already disconnected: no deauth */
			fail(m);
		}
		break;
	default:
		break;
	}
}

static void timeout(void)
{
	deadline = 0;
	switch (state) {
	case ST_OFF: {
		static int last_err;
		int r = wl_open(&wl, NULL);
		if (!r) {
			have_wl = 1;
			say("Wi-Fi device %s (random scan address: %s, protected management frames: %s)", wl.ifname,
			    wl.random_scan ? "yes" : "no", wl.have_bip ? "yes" : "no");
			if (!wl.control_port_nl) { say("the driver can't pass handshake frames over netlink; Wi-Fi off"); have_wl = 0; return; }
			rtnl_set_dormant_mode(&rt, wl.ifindex);
			int r = wl_set_regdom(&wl, "GB");
			if (r) say("setting the country (GB) failed: %s", strerror(-r));
			state = ST_IDLE;
			if (pause_mask) { apply_pause(); break; }
			if (!usable_networks()) new_mac(0);     /* link up for `wifi scan` even with nothing to join */
			start_attempt();
		} else {
			static int looks;
			if (r != last_err) say("no Wi-Fi device yet (%s)", strerror(-r));
			last_err = r;
			nl_close(&wl.nl);
			/* the card appears within seconds of start-up; if it has not after half a minute, look only now and then */
			deadline = now_ms() + (++looks <= 15 ? 2000 : 30000);
		}
		break;
	}
	case ST_SCAN:
		say("the scan took too long");
		attempts++;
		wait_retry();
		break;
	case ST_AUTH: case ST_ASSOC: case ST_4WAY:
		if (state == ST_4WAY || (state == ST_AUTH && cur_akm == AKM_SAE && sae_stage == 2)) handshake_died();
		fail(state == ST_4WAY ? "key handshake timed out" : "joining timed out");
		break;
	case ST_WAIT:
		if (user_scan) { deadline = now_ms() + 1000; break; }   /* let `wifi scan` finish first */
		start_attempt();
		break;
	}
}

int main(int argc, char **argv)
{
	if (argc != 1) { fprintf(stderr, "%s is the Wi-Fi service and takes no options; the terminal command is wifi\n", argv[0]); return 2; }
	signal(SIGPIPE, SIG_IGN);
	setvbuf(stderr, NULL, _IOLBF, 0);
	/* Never two of them: they would take the card from each other until the connection is lost. */
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = CTL_PATH };
	ctl_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (ctl_fd >= 0 && !connect(ctl_fd, (struct sockaddr *)&a, sizeof a)) { say("runs already"); return 1; }
	close(ctl_fd);
	umask(077);
	if (wc_init()) { say("crypto init failed"); return 1; }
	for (int i = 0; i < MAX_CLIENTS; i++) clients[i].fd = -1;
	chmod(NET_DIR, 0700);
	load_networks();
	load_channels();
	if (nl_open(&rt, NETLINK_ROUTE)) { say("route netlink: %s", strerror(errno)); return 1; }
	ctl_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	unlink(CTL_PATH);
	if (ctl_fd < 0 || bind(ctl_fd, (struct sockaddr *)&a, sizeof a) || listen(ctl_fd, 4)) {
		say("control socket: %s", strerror(errno));
		return 1;
	}
	/* Anyone may open the socket, but accept() only keeps root and ourselves
	   (SO_PEERCRED). This lets vpower, which has no capabilities left,
	   reach it. The folder can be passed through but not listed. */
	chmod(CTL_PATH, 0666);
	chmod("/run/vwifi", 0711);
	deadline = now_ms();                    /* find the device now */
	for (;;) {
		struct pollfd p[2 + MAX_CLIENTS];
		int n = 0;
		p[n++] = (struct pollfd){ .fd = ctl_fd, .events = POLLIN };
		p[n++] = (struct pollfd){ .fd = have_wl ? wl.nl.fd : -1, .events = POLLIN };
		for (int i = 0; i < MAX_CLIENTS; i++) p[n++] = (struct pollfd){ .fd = clients[i].fd, .events = POLLIN };
		int wait = -1;
		if (deadline) { long long d = deadline - now_ms(); wait = d < 0 ? 0 : d > 3600000 ? 3600000 : (int)d; }   /* (no wake-up before it is due) */
		if (have_wl && wl.nl.qlen) wait = 0;    /* events queued during a request */
		if (poll(p, n, wait) < 0 && errno != EINTR) { say("poll: %s", strerror(errno)); return 1; }
		if (p[0].revents & POLLIN) client_accept();
		for (int i = 0; i < MAX_CLIENTS; i++)
			if (clients[i].fd >= 0 && (p[2 + i].revents & (POLLIN | POLLHUP | POLLERR))) client_read(&clients[i]);
		if (have_wl) {
			struct wl_ev ev;
			while (wl_next_event(&wl, &ev) != WL_EV_NONE) event(&ev);
		}
		if (deadline && now_ms() >= deadline) timeout();
		notify_watchers();
	}
}
