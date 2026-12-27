/* How vwifi looks for saved networks: the real vwifi.c with the card and the routers simulated (no radio, no root).
   cd core && make DEPS=/usr wifi/vwifi && cc -O1 -g -I. -DNET_DIR='"/tmp/vwifi-search-test"' ../tests/wifi/search-tests.c \
      wifi/wpa_crypto.o wifi/ie.o wifi/eapol.o wifi/sae.o wifi/chans.o net/netlink.o -ltfpsacrypto -o /tmp/st && /tmp/st */
#define main vwifi_main
#include "../../core/wifi/vwifi.c"
#undef main

struct ap { const char *ssid; uint32_t freq; int signal, on; uint8_t id; };
static struct ap aps[8];
static int naps, scans, last_n, busy, ups, downs, macs, mac_fails, joined, v6[2], secrets, stale_ms, scan_fails;
static uint32_t last_f[16], joined_freq;
static uint8_t card_mac[6];

int wl_open(struct wl *w, const char *n) { (void)n; memset(w, 0, sizeof *w); w->random_scan = w->control_port_nl = w->have_bip = w->live_mac = 1; w->ifindex = 3; strcpy(w->ifname, "wlan0"); return 0; }
int wl_set_regdom(struct wl *w, const char *a) { (void)w; (void)a; return 0; }
int wl_scan(struct wl *w, int rnd, const uint32_t *f, int n)
{
	(void)w; (void)rnd;
	if (busy) return -EBUSY;
	if (scan_fails) { scan_fails--; return -EINVAL; }
	scans++; last_n = n;
	for (int i = 0; i < n; i++) last_f[i] = f[i];
	return 0;
}
int wl_scan_results(struct wl *w, struct bss *out, int max)
{
	(void)w; (void)max;
	int n = 0;
	for (int i = 0; i < naps; i++) {
		int on_list = !last_n;
		for (int j = 0; j < last_n; j++) on_list |= last_f[j] == aps[i].freq;
		if (!stale_ms && (!aps[i].on || !on_list)) continue;
		struct bss *b = &out[n++];
		static const uint8_t rsn[] = { 0x30, 0x14, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 4, 1, 0, 0, 0x0f, 0xac, 2, 0, 0 };
		memset(b, 0, sizeof *b);
		memset(b->bssid, 0x10 + aps[i].id, 6);
		b->freq = aps[i].freq; b->signal = aps[i].signal; b->seen_ms_ago = stale_ms;
		b->ssid_len = strlen(aps[i].ssid); memcpy(b->ssid, aps[i].ssid, b->ssid_len);
		memcpy(b->ies, rsn, sizeof rsn); b->ies_len = sizeof rsn; b->capability = 0x11;
	}
	return n;
}
int wl_authenticate(struct wl *w, const struct bss *b, int t, const uint8_t *s, size_t l) { (void)w; (void)t; (void)s; (void)l; joined++; joined_freq = b->freq; return 0; }
int wl_associate(struct wl *w, const struct bss *b, const uint8_t *i, size_t l, int a, int p) { (void)w; (void)b; (void)i; (void)l; (void)a; (void)p; return 0; }
int wl_deauthenticate(struct wl *w, const uint8_t b[6], uint16_t r) { (void)w; (void)b; (void)r; return 0; }
int wl_tx_eapol(struct wl *w, const uint8_t d[6], const uint8_t *f, size_t l) { (void)w; (void)d; (void)f; (void)l; return 0; }
int wl_new_key(struct wl *w, const uint8_t *m, int i, uint32_t c, const uint8_t *k, size_t kl, const uint8_t *s, size_t sl) { (void)w; (void)m; (void)i; (void)c; (void)k; (void)kl; (void)s; (void)sl; return 0; }
int wl_authorize(struct wl *w, const uint8_t b[6]) { (void)w; (void)b; return 0; }
int wl_next_event(struct wl *w, struct wl_ev *e) { (void)w; e->type = WL_EV_NONE; return WL_EV_NONE; }
int rtnl_link_up(struct nlsock *s, int i, int up) { (void)s; (void)i; if (up) ups++; else downs++; return 0; }
int rtnl_set_mac(struct nlsock *s, int i, const uint8_t m[6]) { (void)s; (void)i; macs++; if (mac_fails) { mac_fails--; return -EBUSY; } memcpy(card_mac, m, 6); return 0; }
int rtnl_get_mac(struct nlsock *s, int i, uint8_t m[6]) { (void)s; (void)i; memcpy(m, card_mac, 6); return 0; }
int rtnl_set_operstate(struct nlsock *s, int i, uint8_t o) { (void)s; (void)i; (void)o; return 0; }
int rtnl_set_dormant_mode(struct nlsock *s, int i) { (void)s; (void)i; return 0; }
int sysctl_write(const char *p, const char *v) { if (strstr(p, "disable_ipv6")) v6[*v == '1']++; if (strstr(p, "stable_secret")) secrets++; return 0; }

static int bad;
static void check(const char *what, int ok) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); bad |= !ok; }
static void zero(void) { scans = ups = downs = macs = joined = v6[0] = v6[1] = secrets = 0; joined_freq = 0; memset(avoid, 0, sizeof avoid); }
static void done(int type) { struct wl_ev e = { .type = type }; event(&e); }
static void save(const char *ssid) { char l[200], h[65]; hexstr(h, (const uint8_t *)ssid, strlen(ssid)); snprintf(l, sizeof l, "add %s 70617373776f7264", h); command(&clients[0], l); }
/* as if the handshake went through */
static void connected(void) { state = ST_UP; attempts = 0; nets[curnet].ch.used = ++used_seq; save_channels(); }
static void lost(void) { state = ST_WAIT; curnet = -1; attempts = 0; zero(); start_attempt(); }

int main(void)
{
	mkdir(NET_DIR, 0700); unlink(NET_FILE); unlink(CHAN_FILE);
	if (wc_init()) return 2;
	int sv[2]; socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, sv);
	for (int i = 0; i < MAX_CLIENTS; i++) clients[i].fd = -1;
	clients[0].fd = sv[0];
	freopen("/dev/null", "w", stderr);
	aps[0] = (struct ap){ "home", 5520, -59, 1, 1 }; aps[1] = (struct ap){ "home", 2417, -56, 1, 2 };
	aps[2] = (struct ap){ "cafe", 5180, -60, 0, 3 }; aps[3] = (struct ap){ "other", 2462, -40, 1, 4 };
	naps = 4;
	timeout();                                   /* finds the card; nothing saved */
	check("nothing saved: no search", state == ST_IDLE && !scans);
	zero(); save("home");
	check("a network never heard: all channels", state == ST_SCAN && !quick && scans == 1 && last_n == 0);
	check("the card was on: its address changed without a restart", downs == 0 && macs == 1 && v6[1] == 1 && v6[0] == 1 && secrets == 1);
	done(WL_EV_SCAN_DONE);
	check("joined on 5 GHz", state == ST_AUTH && joined_freq == 5520);
	connected(); lost();
	check("next time: only its channels, listening", quick && scans == 1 && last_n == 2 && last_f[0] == 5520 && last_f[1] == 2417);
	uint8_t m1[6]; memcpy(m1, card_mac, 6);
	done(WL_EV_SCAN_DONE);
	check("joined after the quick look", state == ST_AUTH && joined_freq == 5520 && scans == 1);
	connected(); lost();
	check("a new address every time", memcmp(m1, card_mac, 6) && own_mac[0] == card_mac[0] && !memcmp(own_mac, card_mac, 6));
	aps[0].on = 0; done(WL_EV_SCAN_DONE);
	check("only 2.4 GHz heard: a second quick look", quick == 2 && state == ST_SCAN && scans == 2 && last_n == 2 && !joined);
	aps[0].on = 1; done(WL_EV_SCAN_DONE);
	check("5 GHz was only missed: joined there", joined_freq == 5520 && scans == 2);
	connected(); lost(); aps[0].on = 0; done(WL_EV_SCAN_DONE); done(WL_EV_SCAN_DONE);
	check("missed twice: all channels are searched", !quick && state == ST_SCAN && scans == 3 && last_n == 0);
	done(WL_EV_SCAN_DONE);
	check("then 2.4 GHz will do", joined_freq == 2417);
	aps[0].on = 1; connected(); lost();
	check("the 5 GHz channel is not forgotten", quick && last_n == 2 && last_f[0] == 2417 && last_f[1] == 5520);
	done(WL_EV_SCAN_DONE); check("back on 5 GHz", joined_freq == 5520);
	connected(); aps[1].signal = -25; aps[0].signal = -72; attempts = 1; state = ST_WAIT; curnet = -1; zero(); start_attempt(); done(WL_EV_SCAN_DONE);
	check("5 GHz strong enough beats a very strong 2.4 GHz", joined_freq == 5520);
	connected(); aps[0].signal = -73; attempts = 1; state = ST_WAIT; curnet = -1; zero(); start_attempt(); done(WL_EV_SCAN_DONE);
	check("5 GHz too weak: 2.4 GHz", joined_freq == 2417);
	aps[1].signal = -56; aps[0].signal = -59; connected(); lost(); done(WL_EV_SCAN_DONE);
	connected(); aps[0].signal = -80; lost(); done(WL_EV_SCAN_DONE);
	check("weak: all channels are searched", !quick && scans == 2); aps[0].signal = -59; done(WL_EV_SCAN_DONE);
	connected(); lost(); stale_ms = 20000; done(WL_EV_SCAN_DONE);
	check("heard 20 s ago does not count", !quick && scans == 2 && state == ST_SCAN); stale_ms = 0; done(WL_EV_SCAN_DONE);
	connected(); lost(); done(WL_EV_SCAN_ABORTED);
	check("the quick look was stopped: all channels", !quick && scans == 2 && state == ST_SCAN); done(WL_EV_SCAN_DONE);
	connected(); zero(); scan_fails = 1; state = ST_WAIT; curnet = -1; start_attempt();
	check("the card refuses the quick look: all channels at once", !quick && scans == 1 && last_n == 0 && state == ST_SCAN); done(WL_EV_SCAN_DONE);
	connected(); lost(); { char l[] = "scan"; command(&clients[0], l); } done(WL_EV_SCAN_DONE);
	check("someone asks for the list meanwhile: all channels", !quick && scans == 2 && clients[0].want_scan);
	done(WL_EV_SCAN_DONE); check("the list is sent, then joined", !clients[0].want_scan && joined_freq == 5520);
	connected(); zero(); mac_fails = 1; state = ST_WAIT; curnet = -1; start_attempt();
	check("the card will not change it while running: restarted", downs == 1 && ups == 1 && macs == 2 && v6[0] == 1); done(WL_EV_SCAN_DONE);
	connected(); zero(); state = ST_AUTH; curnet = 0; fail("test"); start_attempt();
	check("after a failed try: a full restart and all channels", downs == 1 && !quick && last_n == 0); done(WL_EV_SCAN_DONE);
	/* a second network, somewhere else */
	attempts = 0; state = ST_WAIT; memset(avoid, 0, sizeof avoid); aps[0].on = aps[1].on = 0; aps[2].on = 1; zero(); save("cafe"); done(WL_EV_SCAN_DONE); if (!quick) done(WL_EV_SCAN_DONE);
	check("the other place", joined_freq == 5180); connected(); lost();
	check("the network used last is first", quick && last_n == 3 && last_f[0] == 5180); done(WL_EV_SCAN_DONE); connected();
	struct chans home = nets[0].ch, cafe = nets[1].ch;
	memset(nets, 0, sizeof nets); nnets = 0; used_seq = 0; load_networks(); load_channels();
	check("kept over a restart", nnets == 2 && !memcmp(nets[0].ch.f, home.f, home.n * 4) && !memcmp(nets[1].ch.f, cafe.f, cafe.n * 4) && nets[1].ch.used > nets[0].ch.used);
	struct stat a, b; stat(CHAN_FILE, &a); save_channels(); stat(CHAN_FILE, &b);
	check("not written again when nothing changed", a.st_ino == b.st_ino && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec);
	check("readable for its owner only", (a.st_mode & 0777) == 0600);
	{ char l[] = "forget 686f6d65"; command(&clients[0], l); }
	{ FILE *f = fopen(CHAN_FILE, "r"); char t[400] = ""; size_t n = f ? fread(t, 1, sizeof t - 1, f) : 0; t[n] = 0; if (f) fclose(f); check("a forgotten network leaves the file", n > 0 && !strstr(t, "686f6d65") && strstr(t, "63616665")); }
	{ FILE *f = fopen(CHAN_FILE, "w"); fputs("zz 1\n63616665 99999 5180 x 2412 2417 2422 2427 2432\n\n# x\n63616665 2462\n", f); fclose(f); }
	memset(nets, 0, sizeof nets); nnets = 0; used_seq = 0; load_networks(); load_channels();
	check("a damaged file does no harm", nnets == 1 && nets[0].ch.n == 4 && nets[0].ch.f[0] == 5180);
	pause_mask = PAUSE_AIRPLANE; state = ST_UP; curnet = 0; zero(); apply_pause(); pause_mask = 0; apply_pause();
	check("after airplane mode: switched on the full way", downs == 2 && ups == 1);
	unlink(NET_FILE); unlink(CHAN_FILE); rmdir(NET_DIR);
	return bad;
}
