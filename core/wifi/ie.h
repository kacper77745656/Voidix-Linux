/* 802.11 information elements: walking them, the RSN element (ours and
   the access point's), and what a network's security looks like. */
#ifndef VOIDIX_IE_H
#define VOIDIX_IE_H
#include <stdint.h>
#include <stddef.h>

#define IE_SSID   0
#define IE_RSN    48
#define IE_RSNXE  244
#define IE_VENDOR 221

/* Cipher suite selectors as nl80211 wants them (00-0F-AC:n as a number). */
#define SUITE(n)        (0x000FAC00u | (n))
#define CIPHER_TKIP     2
#define CIPHER_CCMP     4
#define CIPHER_BIP_CMAC 6

/* RSN capabilities bits. */
#define RSN_CAP_MFPR    0x0040
#define RSN_CAP_MFPC    0x0080

/* RSNXE (extended capabilities) bits, first octet. */
#define RSNX_SAE_H2E    0x20

/* Iterate over elements: returns the next element (pointer to its ID
   byte) or NULL; *it advances. Malformed tails are ignored. */
const uint8_t *ie_next(const uint8_t **it, const uint8_t *end);
/* First element with this ID (and, for vendor elements, this 4-byte OUI+type). */
const uint8_t *ie_find(const uint8_t *ies, size_t len, int id);

struct rsn_info {
	int valid;
	int group;              /* cipher number (00-0F-AC:n), -1 if other vendor */
	uint32_t pairwise;      /* bit n set = 00-0F-AC:n offered */
	uint32_t akms;          /* bit n set = 00-0F-AC:n offered */
	uint16_t caps;
	int group_mgmt;         /* 0 = absent (BIP-CMAC-128 by default) */
};
/* Parse an RSN element (starting at its ID byte). 0 on success. */
int rsn_parse(const uint8_t *ie, struct rsn_info *r);

/* Build our RSN element for an association: CCMP, one AKM, PMF capable
   (and required if pmf_required). Returns its length. */
size_t rsn_build(uint8_t *out, int akm, int pmf_capable, int pmf_required);
/* Our RSNXE (only for SAE hash-to-element). Returns its length. */
size_t rsnxe_build(uint8_t *out, int h2e);

#endif
