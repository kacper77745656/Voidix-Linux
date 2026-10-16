/* The supplicant side of the 4-way handshake and the group key handshake
   (IEEE 802.11-2020 12.7.6, 12.7.7). Pure logic: frames in, frames and
   key-install actions out, so it can be tested without a radio. */
#ifndef VOIDIX_EAPOL_H
#define VOIDIX_EAPOL_H
#include "wpa_crypto.h"
#include <stdint.h>
#include <stddef.h>

struct supp {
	/* Set by the caller before association. */
	int akm;                        /* AKM_PSK, AKM_PSK_SHA256, AKM_SAE */
	int pmf;                        /* PMF negotiated: IGTK required */
	uint8_t pmk[32];
	uint8_t aa[6], spa[6];          /* access point, us */
	uint8_t own_ie[80]; size_t own_ie_len;          /* RSN (+RSNXE) we sent */
	uint8_t ap_rsn[2][80]; size_t ap_rsn_len[2];    /* from beacon / probe response */
	uint8_t ap_rsnxe[2][40]; size_t ap_rsnxe_len[2];

	/* Handshake state. */
	int have_snonce; uint8_t snonce[32];
	int have_tptk; uint8_t anonce[32]; struct ptk tptk;
	int have_ptk; struct ptk ptk;
	int ptk_installed; uint8_t installed_tk[16];
	int replay_set; uint8_t replay[8];
	int gtk_set, gtk_idx; uint8_t gtk[32]; size_t gtk_len;
	int igtk_set, igtk_idx; uint8_t igtk[16];
	int completed;                  /* 4-way done at least once */
};

struct supp_out {
	uint8_t tx[256]; size_t txlen;  /* EAPOL frame to send to aa (first) */
	int install_ptk;                /* then install supp.ptk.tk (pairwise, index 0) */
	int install_gtk, gtk_idx; uint8_t gtk[32]; size_t gtk_len; uint8_t gtk_rsc[6];
	int install_igtk, igtk_idx; uint8_t igtk[16]; uint8_t ipn[6];
	int authorize;                  /* then open the port */
	int deauth;                     /* nonzero: leave with this reason code */
	char msg[96];                   /* what happened, for the log */
};

void supp_init(struct supp *s);
void supp_clear(struct supp *s);    /* wipe keys */
/* Handle one received EAPOL frame (no Ethernet header). encrypted: the
   frame arrived protected. Returns 1 if *o has something to do, 0 if the
   frame was dropped (o->msg says why). */
int supp_rx(struct supp *s, const uint8_t *frame, size_t len, int encrypted, struct supp_out *o);

#endif
