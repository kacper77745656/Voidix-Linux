/* See eapol.h. Frame layout: IEEE 802.11-2020 12.7.2 (EAPOL-Key frames),
   KDEs: 12.7.2 table 12-10. Protections, following what wpa_supplicant
   learned the hard way:
   - frames from the access point must carry a newer replay counter than
     the last one that passed a MIC check;
   - message 3 must repeat message 1's ANonce and carry exactly the RSN
     (and RSNX) element the access point advertised (downgrade check);
   - keys are never installed twice: a repeated message 3 or group
     message gets its answer, but the same key is not put back (KRACK). */
#include "eapol.h"
#include "ie.h"
#include <stdio.h>
#include <string.h>

#define EAPOL_KEY   3
#define DESC_RSN    2
#define KI_VER      0x0007
#define KI_PAIRWISE 0x0008
#define KI_INSTALL  0x0040
#define KI_ACK      0x0080
#define KI_MIC      0x0100
#define KI_SECURE   0x0200
#define KI_ERROR    0x0400
#define KI_REQUEST  0x0800
#define KI_ENCR     0x1000

/* Offsets inside an EAPOL-Key frame (EAPOL header included). */
enum { O_LEN = 2, O_DESC = 4, O_INFO = 5, O_KEYLEN = 7, O_REPLAY = 9, O_NONCE = 17,
       O_RSC = 65, O_MIC = 81, O_DLEN = 97, O_DATA = 99 };

/* Reason codes (9.4.1.7). */
#define REASON_UNSPECIFIED     1
#define REASON_IE_DIFFERENT    17
#define REASON_INVALID_GROUP   18

static unsigned be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void put_be16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }

static int key_ver(int akm)
{
	return akm == AKM_PSK ? 2 : akm == AKM_PSK_SHA256 ? 3 : 0;
}

void supp_clear(struct supp *s)
{
	wc_wipe(s, sizeof *s);
}

static int drop(struct supp_out *o, const char *why)
{
	snprintf(o->msg, sizeof o->msg, "%s", why);
	return 0;
}

static int fail(struct supp_out *o, int reason, const char *why)
{
	o->deauth = reason;
	snprintf(o->msg, sizeof o->msg, "%s", why);
	return 1;
}

static size_t build(const struct supp *s, uint8_t *out, unsigned info, const uint8_t *replay,
		    const uint8_t *nonce, const uint8_t *data, size_t dlen)
{
	memset(out, 0, O_DATA);
	out[0] = 1;                             /* EAPOL version, as wpa_supplicant */
	out[1] = EAPOL_KEY;
	put_be16(out + O_LEN, O_DATA - 4 + dlen);
	out[O_DESC] = DESC_RSN;
	put_be16(out + O_INFO, info | key_ver(s->akm));
	memcpy(out + O_REPLAY, replay, 8);
	if (nonce) memcpy(out + O_NONCE, nonce, 32);
	put_be16(out + O_DLEN, dlen);
	if (dlen) memcpy(out + O_DATA, data, dlen);
	return O_DATA + dlen;
}

static int sign(const struct supp *s, const uint8_t kck[16], uint8_t *f, size_t len)
{
	return eapol_mic(key_ver(s->akm), s->akm, kck, f, len, f + O_MIC);
}

static int mic_ok(const struct supp *s, const uint8_t kck[16], const uint8_t *f, size_t len)
{
	static uint8_t copy[2048];
	uint8_t mic[16];
	if (len > sizeof copy) return 0;
	memcpy(copy, f, len);
	memset(copy + O_MIC, 0, 16);
	int ok = !eapol_mic(key_ver(s->akm), s->akm, kck, copy, len, mic) && !wc_memcmp(mic, f + O_MIC, 16);
	wc_wipe(mic, sizeof mic);
	return ok;
}

struct kdes {
	const uint8_t *rsn; int nrsn;
	const uint8_t *rsnxe;
	const uint8_t *gtk; size_t gtk_len;
	const uint8_t *igtk; size_t igtk_len;
};

static int parse_kdes(const uint8_t *d, size_t len, struct kdes *k)
{
	memset(k, 0, sizeof *k);
	const uint8_t *p = d, *end = d + len;
	while (end - p >= 2) {
		unsigned id = p[0], l = p[1];
		if (id == IE_VENDOR && l == 0) break;           /* padding: 0xdd 0x00 ... */
		if ((size_t)(end - p) < 2 + l) return -1;
		if (id == IE_RSN) { if (!k->nrsn++) k->rsn = p; }
		else if (id == IE_RSNXE) k->rsnxe = p;
		else if (id == IE_VENDOR && l >= 4 && p[2] == 0x00 && p[3] == 0x0f && p[4] == 0xac) {
			if (p[5] == 1) { k->gtk = p + 6; k->gtk_len = l - 4; }
			else if (p[5] == 9) { k->igtk = p + 6; k->igtk_len = l - 4; }
		}
		p += 2 + l;
	}
	return 0;
}

static int same_ie(const uint8_t *ie, const uint8_t *ref, size_t reflen)
{
	return reflen && (size_t)ie[1] + 2 == reflen && !memcmp(ie, ref, reflen);
}

/* Group keys from a GTK KDE (and IGTK KDE when PMF is on): fills the
   install actions for keys that are new. Returns 0 or a reason code. */
static int group_keys(struct supp *s, const struct kdes *k, const uint8_t *rsc, struct supp_out *o)
{
	if (!k->gtk || k->gtk_len != 2 + 16) return REASON_INVALID_GROUP;     /* CCMP: 16-byte GTK */
	int idx = k->gtk[0] & 3;
	const uint8_t *gtk = k->gtk + 2;
	if (!s->gtk_set || s->gtk_idx != idx || wc_memcmp(s->gtk, gtk, 16)) {
		o->install_gtk = 1;
		o->gtk_idx = idx;
		memcpy(o->gtk, gtk, 16);
		o->gtk_len = 16;
		memcpy(o->gtk_rsc, rsc, 6);
		s->gtk_set = 1;
		s->gtk_idx = idx;
		memcpy(s->gtk, gtk, 16);
		s->gtk_len = 16;
	}
	if (s->pmf) {
		if (!k->igtk || k->igtk_len != 2 + 6 + 16) return REASON_INVALID_GROUP;
		int iidx = k->igtk[0] | k->igtk[1] << 8;
		if (iidx != 4 && iidx != 5) return REASON_INVALID_GROUP;
		const uint8_t *igtk = k->igtk + 8;
		if (!s->igtk_set || s->igtk_idx != iidx || wc_memcmp(s->igtk, igtk, 16)) {
			o->install_igtk = 1;
			o->igtk_idx = iidx;
			memcpy(o->igtk, igtk, 16);
			memcpy(o->ipn, k->igtk + 2, 6);
			s->igtk_set = 1;
			s->igtk_idx = iidx;
			memcpy(s->igtk, igtk, 16);
		}
	}
	return 0;
}

/* Decrypt the key data of a message 3 or group message 1 with the KEK. */
static int key_data(const uint8_t *f, const uint8_t kek[16], uint8_t *out, size_t *outlen)
{
	size_t dlen = be16(f + O_DLEN);
	if (dlen < 24 || dlen % 8 || dlen > 1024 + 8) return -1;
	if (aes_unwrap(kek, f + O_DATA, dlen, out)) return -1;
	*outlen = dlen - 8;
	return 0;
}

static int msg1(struct supp *s, const uint8_t *f, struct supp_out *o)
{
	if (!s->have_snonce) {
		if (wc_random(s->snonce, 32)) return drop(o, "no random numbers");
		s->have_snonce = 1;
	}
	memcpy(s->anonce, f + O_NONCE, 32);
	if (ptk_derive(s->akm, s->pmk, 32, s->aa, s->spa, s->anonce, s->snonce, &s->tptk))
		return drop(o, "key derivation failed");
	s->have_tptk = 1;
	o->txlen = build(s, o->tx, KI_PAIRWISE | KI_MIC, f + O_REPLAY, s->snonce, s->own_ie, s->own_ie_len);
	if (sign(s, s->tptk.kck, o->tx, o->txlen)) return drop(o, "MIC failed");
	snprintf(o->msg, sizeof o->msg, "4-way handshake: message 1 in, message 2 out");
	return 1;
}

static int msg3(struct supp *s, const uint8_t *f, size_t len, unsigned info, struct supp_out *o)
{
	if (!s->have_tptk) return drop(o, "message 3 without message 1");
	if (memcmp(f + O_NONCE, s->anonce, 32)) return drop(o, "message 3: ANonce differs from message 1");
	if (!mic_ok(s, s->tptk.kck, f, len)) return drop(o, "message 3: bad MIC (wrong password?)");
	memcpy(s->replay, f + O_REPLAY, 8);
	s->replay_set = 1;
	if (!(info & KI_ENCR)) return drop(o, "message 3: key data not encrypted");
	if (be16(f + O_KEYLEN) != 16) return fail(o, REASON_UNSPECIFIED, "message 3: pairwise key is not CCMP-128");

	static uint8_t plain[1024];
	size_t plen;
	struct kdes k;
	if (key_data(f, s->tptk.kek, plain, &plen) || parse_kdes(plain, plen, &k))
		return fail(o, REASON_UNSPECIFIED, "message 3: key data does not decrypt");
	if (!k.rsn || k.nrsn != 1 ||
	    !(same_ie(k.rsn, s->ap_rsn[0], s->ap_rsn_len[0]) || same_ie(k.rsn, s->ap_rsn[1], s->ap_rsn_len[1]))) {
		wc_wipe(plain, sizeof plain);
		return fail(o, REASON_IE_DIFFERENT, "message 3: RSN element differs from the beacon (downgrade?)");
	}
	int had_rsnxe = s->ap_rsnxe_len[0] || s->ap_rsnxe_len[1];
	if (had_rsnxe != !!k.rsnxe ||
	    (k.rsnxe && !same_ie(k.rsnxe, s->ap_rsnxe[0], s->ap_rsnxe_len[0]) &&
	     !same_ie(k.rsnxe, s->ap_rsnxe[1], s->ap_rsnxe_len[1]))) {
		wc_wipe(plain, sizeof plain);
		return fail(o, REASON_IE_DIFFERENT, "message 3: RSNX element differs from the beacon (downgrade?)");
	}
	int r = group_keys(s, &k, f + O_RSC, o);
	wc_wipe(plain, sizeof plain);
	if (r) {
		o->install_gtk = o->install_igtk = 0;
		return fail(o, r, "message 3: group keys missing or not CCMP/BIP-CMAC");
	}

	o->txlen = build(s, o->tx, KI_PAIRWISE | KI_MIC | KI_SECURE, f + O_REPLAY, NULL, NULL, 0);
	if (sign(s, s->tptk.kck, o->tx, o->txlen)) return drop(o, "MIC failed");
	s->ptk = s->tptk;
	s->have_ptk = 1;
	if (!s->ptk_installed || wc_memcmp(s->installed_tk, s->ptk.tk, 16)) {
		o->install_ptk = 1;
		s->ptk_installed = 1;
		memcpy(s->installed_tk, s->ptk.tk, 16);
	}
	o->authorize = 1;
	s->have_snonce = 0;                     /* a later rekey gets a fresh SNonce */
	s->completed = 1;
	snprintf(o->msg, sizeof o->msg, "4-way handshake: message 3 in, message 4 out%s",
		 o->install_ptk ? "" : " (repeat: keys already set)");
	return 1;
}

static int group1(struct supp *s, const uint8_t *f, size_t len, unsigned info, struct supp_out *o)
{
	if (!s->have_ptk) return drop(o, "group message before the 4-way handshake");
	if (!mic_ok(s, s->ptk.kck, f, len)) return drop(o, "group message: bad MIC");
	memcpy(s->replay, f + O_REPLAY, 8);
	s->replay_set = 1;
	if (!(info & KI_ENCR)) return drop(o, "group message: key data not encrypted");
	static uint8_t plain[1024];
	size_t plen;
	struct kdes k;
	if (key_data(f, s->ptk.kek, plain, &plen) || parse_kdes(plain, plen, &k))
		return fail(o, REASON_UNSPECIFIED, "group message: key data does not decrypt");
	int r = group_keys(s, &k, f + O_RSC, o);
	wc_wipe(plain, sizeof plain);
	if (r) {
		o->install_gtk = o->install_igtk = 0;
		return fail(o, r, "group message: keys missing or not CCMP/BIP-CMAC");
	}
	o->txlen = build(s, o->tx, KI_MIC | KI_SECURE, f + O_REPLAY, NULL, NULL, 0);
	if (sign(s, s->ptk.kck, o->tx, o->txlen)) return drop(o, "MIC failed");
	snprintf(o->msg, sizeof o->msg, "group key handshake: message 1 in, message 2 out%s",
		 o->install_gtk || o->install_igtk ? "" : " (repeat: keys already set)");
	return 1;
}

int supp_rx(struct supp *s, const uint8_t *f, size_t len, int encrypted, struct supp_out *o)
{
	(void)encrypted;        /* EAPOL-Key frames carry their own MIC; repeats of
				   message 3 legitimately arrive unprotected */
	memset(o, 0, sizeof *o);
	if (len < 4 || f[1] != EAPOL_KEY) return drop(o, "not an EAPOL-Key frame");
	size_t total = 4 + be16(f + O_LEN);
	if (total > len || total < O_DATA) return drop(o, "EAPOL-Key frame too short");
	len = total;
	if (f[O_DESC] != DESC_RSN) return drop(o, "not an RSN key frame (old WPA?)");
	unsigned info = be16(f + O_INFO);
	if ((int)(info & KI_VER) != key_ver(s->akm)) return drop(o, "wrong key descriptor version");
	if (!(info & KI_ACK) || (info & (KI_REQUEST | KI_ERROR))) return drop(o, "not a frame from the access point");
	if (O_DATA + be16(f + O_DLEN) > len) return drop(o, "key data longer than the frame");
	if (s->replay_set && memcmp(f + O_REPLAY, s->replay, 8) <= 0) return drop(o, "old replay counter (replayed frame)");
	if (info & KI_PAIRWISE) {
		if (!(info & KI_MIC)) return msg1(s, f, o);
		if (info & KI_INSTALL) return msg3(s, f, len, info, o);
		return drop(o, "unexpected pairwise key frame");
	}
	if ((info & KI_MIC) && (info & KI_SECURE)) return group1(s, f, len, info, o);
	return drop(o, "unexpected group key frame");
}
