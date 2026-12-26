/* The parts of nl80211 (the kernel's Wi-Fi control interface) that vwifi
   uses, with the station-side MLME in user space: we authenticate and
   associate ourselves, and EAPOL frames come to us over netlink
   (CONTROL_PORT_OVER_NL80211), tied to our socket (SOCKET_OWNER: if
   vwifi dies, the kernel drops the connection). */
#ifndef VOIDIX_NL80211_H
#define VOIDIX_NL80211_H
#include "../net/netlink.h"
#include <stdint.h>
#include <stddef.h>

struct wl {
	struct nlsock nl;               /* commands and all events */
	uint16_t fam;
	int ifindex;
	char ifname[16];
	uint32_t wiphy;
	int random_scan;                /* driver can scan with a random address */
	int control_port_nl;            /* EAPOL over netlink supported */
	int have_bip;                   /* BIP-CMAC-128 cipher supported (PMF) */
	int live_mac;                   /* the address can change while the card runs */
};

struct bss {
	uint8_t bssid[6];
	uint32_t freq;                  /* MHz */
	int signal;                     /* dBm */
	uint16_t capability;
	int associated;
	uint32_t seen_ms_ago;
	uint8_t ssid[32]; size_t ssid_len;
	uint8_t ies[1500]; size_t ies_len;              /* newest (probe response or beacon) */
	uint8_t bies[1500]; size_t bies_len;            /* from the beacon */
};

/* Open nl80211 and pick the first station interface (or ifname if given). */
int wl_open(struct wl *w, const char *ifname);
int wl_set_regdom(struct wl *w, const char *alpha2);
/* Look for networks. All channels, asking who is there (never by name); with a list of channels (MHz): only those, and
   only by listening, so nothing is sent. */
int wl_scan(struct wl *w, int random_addr, const uint32_t *freqs, int nfreqs);
/* Fetch scan results (up to max). Returns the count or -errno. */
int wl_scan_results(struct wl *w, struct bss *out, int max);
/* Authentication frame body for SAE: transaction + status + data. */
int wl_authenticate(struct wl *w, const struct bss *b, int auth_type, const uint8_t *sae, size_t sae_len);
int wl_associate(struct wl *w, const struct bss *b, const uint8_t *ies, size_t ies_len,
		 int akm, int pmf);
int wl_deauthenticate(struct wl *w, const uint8_t bssid[6], uint16_t reason);
int wl_tx_eapol(struct wl *w, const uint8_t dst[6], const uint8_t *frame, size_t len);
/* Install a key: pairwise when mac is given. cipher is a full suite
   selector (0x000FAC04 CCMP, 0x000FAC06 BIP-CMAC-128). */
int wl_new_key(struct wl *w, const uint8_t *mac, int idx, uint32_t cipher,
	       const uint8_t *key, size_t keylen, const uint8_t *seq, size_t seqlen);
int wl_authorize(struct wl *w, const uint8_t bssid[6]);

/* Events, decoded. */
enum wl_ev_type {
	WL_EV_NONE, WL_EV_SCAN_DONE, WL_EV_SCAN_ABORTED, WL_EV_AUTH, WL_EV_ASSOC,
	WL_EV_EAPOL, WL_EV_DISCONNECT, WL_EV_OTHER
};
struct wl_ev {
	enum wl_ev_type type;
	int timed_out;
	uint8_t mac[6];
	const uint8_t *frame; size_t frame_len;  /* management frame or EAPOL payload */
	int unencrypted;
	uint16_t reason;
	int by_ap;
};
/* Next event for our interface, or WL_EV_NONE when there is none waiting.
   The frame pointer stays valid until the next call. */
int wl_next_event(struct wl *w, struct wl_ev *ev);

#endif
