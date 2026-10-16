/* AES-SIV-CMAC-256 (RFC 5297), the AEAD that NTS uses (RFC 8915,
   AEAD_AES_SIV_CMAC_256): S2V with AES-CMAC over the associated data, the
   nonce and the plaintext, then AES-CTR keyed with the second half of the
   key. Built on Mbed TLS's PSA CMAC and CTR. */
#include "aes_siv.h"
#include <psa/crypto.h>
#include <stdlib.h>
#include <string.h>

static void wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;
	while (n--) *v++ = 0;
}

static int cmac(const uint8_t k[16], const uint8_t *d, size_t len, uint8_t out[16])
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&a, 128);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
	psa_set_key_algorithm(&a, PSA_ALG_CMAC);
	psa_key_id_t id;
	if (psa_import_key(&a, k, 16, &id) != PSA_SUCCESS) return -1;
	size_t n;
	psa_status_t s = psa_mac_compute(id, PSA_ALG_CMAC, d, len, out, 16, &n);
	psa_destroy_key(id);
	return s == PSA_SUCCESS && n == 16 ? 0 : -1;
}

static void dbl(uint8_t d[16])
{
	uint8_t carry = d[0] >> 7;
	for (int i = 0; i < 15; i++) d[i] = (uint8_t)(d[i] << 1 | d[i + 1] >> 7);
	d[15] = (uint8_t)(d[15] << 1) ^ (carry ? 0x87 : 0);
}

/* S2V(K1, ad[0..n-1], p) where the last component is the plaintext. */
static int s2v(const uint8_t k1[16], int n, const uint8_t *const ad[], const size_t adlen[],
	       const uint8_t *p, size_t plen, uint8_t v[16])
{
	uint8_t d[16], t[16];
	static const uint8_t zero[16];
	if (cmac(k1, zero, 16, d)) return -1;
	for (int i = 0; i < n; i++) {
		dbl(d);
		if (cmac(k1, ad[i], adlen[i], t)) return -1;
		for (int j = 0; j < 16; j++) d[j] ^= t[j];
	}
	int r;
	if (plen >= 16) {
		uint8_t *buf = malloc(plen);
		if (!buf) return -1;
		memcpy(buf, p, plen);
		for (int j = 0; j < 16; j++) buf[plen - 16 + j] ^= d[j];          /* xorend */
		r = cmac(k1, buf, plen, v);
		wipe(buf, plen);
		free(buf);
	} else {
		dbl(d);
		uint8_t pad[16] = { 0 };
		memcpy(pad, p, plen);
		pad[plen] = 0x80;
		for (int j = 0; j < 16; j++) pad[j] ^= d[j];
		r = cmac(k1, pad, 16, v);
	}
	wipe(d, sizeof d);
	return r;
}

static int ctr(const uint8_t k2[16], const uint8_t v[16], const uint8_t *in, size_t len, uint8_t *out)
{
	if (!len) return 0;
	uint8_t q[16];
	memcpy(q, v, 16);
	q[8] &= 0x7f;                           /* clear bits 63 and 31 */
	q[12] &= 0x7f;
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&a, 128);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT);
	psa_set_key_algorithm(&a, PSA_ALG_CTR);
	psa_key_id_t id;
	if (psa_import_key(&a, k2, 16, &id) != PSA_SUCCESS) return -1;
	psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
	size_t n1 = 0, n2 = 0;
	int ok = psa_cipher_encrypt_setup(&op, id, PSA_ALG_CTR) == PSA_SUCCESS &&
		 psa_cipher_set_iv(&op, q, 16) == PSA_SUCCESS &&
		 psa_cipher_update(&op, in, len, out, len, &n1) == PSA_SUCCESS &&
		 psa_cipher_finish(&op, out + n1, len - n1, &n2) == PSA_SUCCESS && n1 + n2 == len;
	if (!ok) psa_cipher_abort(&op);
	psa_destroy_key(id);
	return ok ? 0 : -1;
}

int aes_siv_seal(const uint8_t key[32], const uint8_t *ad, size_t adlen, const uint8_t *nonce, size_t nlen,
		 const uint8_t *p, size_t plen, uint8_t *out)
{
	const uint8_t *comp[2] = { ad, nonce };
	const size_t clen[2] = { adlen, nlen };
	uint8_t v[16];
	if (s2v(key, nlen ? 2 : 1, comp, clen, p, plen, v)) return -1;
	if (ctr(key + 16, v, p, plen, out + 16)) return -1;
	memcpy(out, v, 16);
	return 0;
}

int aes_siv_open(const uint8_t key[32], const uint8_t *ad, size_t adlen, const uint8_t *nonce, size_t nlen,
		 const uint8_t *c, size_t clen, uint8_t *out)
{
	if (clen < 16) return -1;
	size_t plen = clen - 16;
	if (ctr(key + 16, c, c + 16, plen, out)) return -1;
	const uint8_t *comp[2] = { ad, nonce };
	const size_t cl[2] = { adlen, nlen };
	uint8_t v[16];
	if (s2v(key, nlen ? 2 : 1, comp, cl, out, plen, v)) { wipe(out, plen); return -1; }
	uint8_t diff = 0;
	for (int i = 0; i < 16; i++) diff |= v[i] ^ c[i];
	if (diff) { wipe(out, plen); return -1; }
	return 0;
}
