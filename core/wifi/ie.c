/* See ie.h. Element formats: IEEE 802.11-2020 9.4.2.24 (RSN), 9.4.2.241
   (RSNXE). */
#include "ie.h"
#include <string.h>

const uint8_t *ie_next(const uint8_t **it, const uint8_t *end)
{
	const uint8_t *p = *it;
	if (end - p < 2 || end - p < 2 + p[1]) return NULL;
	*it = p + 2 + p[1];
	return p;
}

const uint8_t *ie_find(const uint8_t *ies, size_t len, int id)
{
	const uint8_t *it = ies, *end = ies + len, *e;
	while ((e = ie_next(&it, end)))
		if (e[0] == id) return e;
	return NULL;
}

static const uint8_t OUI_IEEE[3] = { 0x00, 0x0f, 0xac };

/* One suite selector: returns n for 00-0F-AC:n, -1 for other OUIs. */
static int suite(const uint8_t *p)
{
	return memcmp(p, OUI_IEEE, 3) ? -1 : p[3];
}

int rsn_parse(const uint8_t *ie, struct rsn_info *r)
{
	memset(r, 0, sizeof *r);
	const uint8_t *p = ie + 2, *end = ie + 2 + ie[1];
	if (ie[0] != IE_RSN || end - p < 2 || (p[0] | p[1] << 8) != 1) return -1;
	p += 2;
	/* Defaults when fields are cut short (9.4.2.24.1): CCMP, CCMP, PSK... */
	r->group = CIPHER_CCMP;
	r->pairwise = 1u << CIPHER_CCMP;
	r->akms = 1u << 1;            /* 802.1X by default: not something we do */
	if (end - p >= 4) { r->group = suite(p); p += 4; }
	else goto done;
	if (end - p >= 2) {
		unsigned n = p[0] | p[1] << 8;
		p += 2;
		if ((size_t)(end - p) < 4 * n || n == 0) return -1;
		r->pairwise = 0;
		for (unsigned i = 0; i < n; i++, p += 4) {
			int s = suite(p);
			if (s >= 0 && s < 32) r->pairwise |= 1u << s;
		}
	} else goto done;
	if (end - p >= 2) {
		unsigned n = p[0] | p[1] << 8;
		p += 2;
		if ((size_t)(end - p) < 4 * n || n == 0) return -1;
		r->akms = 0;
		for (unsigned i = 0; i < n; i++, p += 4) {
			int s = suite(p);
			if (s >= 0 && s < 32) r->akms |= 1u << s;
		}
	} else goto done;
	if (end - p >= 2) { r->caps = p[0] | p[1] << 8; p += 2; }
	else goto done;
	if (end - p >= 2) {                     /* PMKID list */
		unsigned n = p[0] | p[1] << 8;
		p += 2;
		if ((size_t)(end - p) < 16 * n) return -1;
		p += 16 * n;
	} else goto done;
	if (end - p >= 4) { r->group_mgmt = suite(p); p += 4; }
done:
	r->valid = 1;
	return 0;
}

static uint8_t *put_suite(uint8_t *p, int n)
{
	memcpy(p, OUI_IEEE, 3);
	p[3] = n;
	return p + 4;
}

size_t rsn_build(uint8_t *out, int akm, int pmf_capable, int pmf_required)
{
	uint8_t *p = out + 2;
	*p++ = 1; *p++ = 0;                     /* version 1 */
	p = put_suite(p, CIPHER_CCMP);          /* group */
	*p++ = 1; *p++ = 0;
	p = put_suite(p, CIPHER_CCMP);          /* pairwise */
	*p++ = 1; *p++ = 0;
	p = put_suite(p, akm);
	uint16_t caps = 0;
	if (pmf_capable) caps |= RSN_CAP_MFPC;
	if (pmf_required) caps |= RSN_CAP_MFPC | RSN_CAP_MFPR;
	*p++ = caps & 0xff; *p++ = caps >> 8;
	/* BIP-CMAC-128 is the default group management cipher, so (like
	   wpa_supplicant) the PMKID count and that field are left out. */
	out[0] = IE_RSN;
	out[1] = p - out - 2;
	return p - out;
}

size_t rsnxe_build(uint8_t *out, int h2e)
{
	if (!h2e) return 0;
	out[0] = IE_RSNXE;
	out[1] = 1;
	out[2] = RSNX_SAE_H2E;                  /* field length (0) in bits 0-3 */
	return 3;
}
