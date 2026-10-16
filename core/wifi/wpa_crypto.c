/* See wpa_crypto.h. Primitives (SHA-1/256, HMAC, AES, CMAC, PBKDF2,
   randomness) come from Mbed TLS's PSA API; the 802.11 constructions on
   top of them are ours. */
#define _GNU_SOURCE
#include "wpa_crypto.h"
#include <psa/crypto.h>
#include <string.h>
#include <sys/random.h>

int wc_init(void)
{
	return psa_crypto_init() == PSA_SUCCESS ? 0 : -1;
}

int wc_random(void *buf, size_t n)
{
	return psa_generate_random(buf, n) == PSA_SUCCESS ? 0 : -1;
}

void wc_wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;
	while (n--) *v++ = 0;
}

int wc_memcmp(const void *a, const void *b, size_t n)
{
	const uint8_t *x = a, *y = b;
	uint8_t d = 0;
	for (size_t i = 0; i < n; i++) d |= x[i] ^ y[i];
	return d;
}

static int mac_v(psa_key_type_t type, psa_algorithm_t alg, const uint8_t *key, size_t klen,
		 int n, const uint8_t *const p[], const size_t l[], uint8_t *out, size_t outlen)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, type);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE);
	psa_set_key_algorithm(&a, alg);
	psa_key_id_t id;
	if (psa_import_key(&a, key, klen, &id) != PSA_SUCCESS) return -1;
	psa_mac_operation_t op = PSA_MAC_OPERATION_INIT;
	size_t got = 0;
	int ok = psa_mac_sign_setup(&op, id, alg) == PSA_SUCCESS;
	for (int i = 0; ok && i < n; i++)
		if (l[i]) ok = psa_mac_update(&op, p[i], l[i]) == PSA_SUCCESS;
	if (ok) ok = psa_mac_sign_finish(&op, out, outlen, &got) == PSA_SUCCESS && got == outlen;
	if (!ok) psa_mac_abort(&op);
	psa_destroy_key(id);
	return ok ? 0 : -1;
}

int hmac_sha1_v(const uint8_t *key, size_t klen, int n, const uint8_t *const p[], const size_t l[], uint8_t out[20])
{
	return mac_v(PSA_KEY_TYPE_HMAC, PSA_ALG_HMAC(PSA_ALG_SHA_1), key, klen, n, p, l, out, 20);
}

int hmac_sha256_v(const uint8_t *key, size_t klen, int n, const uint8_t *const p[], const size_t l[], uint8_t out[32])
{
	return mac_v(PSA_KEY_TYPE_HMAC, PSA_ALG_HMAC(PSA_ALG_SHA_256), key, klen, n, p, l, out, 32);
}

int hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *d, size_t len, uint8_t out[32])
{
	const uint8_t *p[1] = { d };
	size_t l[1] = { len };
	return hmac_sha256_v(key, klen, 1, p, l, out);
}

int aes_cmac(const uint8_t key[16], const uint8_t *d, size_t len, uint8_t out[16])
{
	const uint8_t *p[1] = { d };
	size_t l[1] = { len };
	return mac_v(PSA_KEY_TYPE_AES, PSA_ALG_CMAC, key, 16, 1, p, l, out, 16);
}

int sha256_v(int n, const uint8_t *const p[], const size_t l[], uint8_t out[32])
{
	psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
	size_t got;
	int ok = psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS;
	for (int i = 0; ok && i < n; i++)
		if (l[i]) ok = psa_hash_update(&op, p[i], l[i]) == PSA_SUCCESS;
	if (ok) ok = psa_hash_finish(&op, out, 32, &got) == PSA_SUCCESS;
	if (!ok) psa_hash_abort(&op);
	return ok ? 0 : -1;
}

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

int wpa_psk(const char *pass, const uint8_t *ssid, size_t ssidlen, uint8_t pmk[32])
{
	size_t n = strlen(pass);
	if (n == 64) {                         /* a raw 256-bit PSK in hex */
		for (int i = 0; i < 32; i++) {
			int h = hexval(pass[2 * i]), l = hexval(pass[2 * i + 1]);
			if (h < 0 || l < 0) return -1;
			pmk[i] = h << 4 | l;
		}
		return 0;
	}
	if (n < 8 || n > 63) return -1;
	for (size_t i = 0; i < n; i++)
		if (pass[i] < 32 || pass[i] > 126) return -1;   /* 802.11: ASCII 32..126 */
	psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
	int ok = psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_1)) == PSA_SUCCESS
		&& psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, 4096) == PSA_SUCCESS
		&& psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, ssid, ssidlen) == PSA_SUCCESS
		&& psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD, (const uint8_t *)pass, n) == PSA_SUCCESS
		&& psa_key_derivation_output_bytes(&op, pmk, 32) == PSA_SUCCESS;
	psa_key_derivation_abort(&op);
	return ok ? 0 : -1;
}

/* 12.7.1.2: PRF-n(K, A, B) = L(HMAC-SHA1(K, A || 0 || B || i), ...), i = 0, 1, ... */
int prf_sha1(const uint8_t *key, size_t klen, const char *label, const uint8_t *data, size_t dlen,
	     uint8_t *out, size_t outlen)
{
	uint8_t zero = 0, i = 0, h[20];
	for (size_t pos = 0; pos < outlen; pos += 20, i++) {
		const uint8_t *p[4] = { (const uint8_t *)label, &zero, data, &i };
		const size_t l[4] = { strlen(label), 1, dlen, 1 };
		if (hmac_sha1_v(key, klen, 4, p, l, h)) return -1;
		memcpy(out + pos, h, outlen - pos < 20 ? outlen - pos : 20);
	}
	wc_wipe(h, sizeof h);
	return 0;
}

/* 12.7.1.7.2: KDF-Hash-Length(K, label, context) =
   L(HMAC-SHA256(K, i || label || context || Length), ...), i = 1, 2, ...;
   i and Length (in bits) are 16-bit little-endian. */
int kdf_sha256(const uint8_t *key, size_t klen, const char *label, const uint8_t *data, size_t dlen,
	       uint8_t *out, size_t outlen)
{
	uint8_t h[32], ctr[2], bits[2] = { (outlen * 8) & 0xff, (outlen * 8) >> 8 };
	uint16_t i = 1;
	for (size_t pos = 0; pos < outlen; pos += 32, i++) {
		ctr[0] = i & 0xff;
		ctr[1] = i >> 8;
		const uint8_t *p[4] = { ctr, (const uint8_t *)label, data, bits };
		const size_t l[4] = { 2, strlen(label), dlen, 2 };
		if (hmac_sha256_v(key, klen, 4, p, l, h)) return -1;
		memcpy(out + pos, h, outlen - pos < 32 ? outlen - pos : 32);
	}
	wc_wipe(h, sizeof h);
	return 0;
}

static const uint8_t *min6(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 6) < 0 ? a : b; }
static const uint8_t *max6(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 6) < 0 ? b : a; }
static const uint8_t *min32(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 32) < 0 ? a : b; }
static const uint8_t *max32(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 32) < 0 ? b : a; }

/* 12.7.1.3: PTK = PRF(PMK, "Pairwise key expansion", Min(AA,SPA) ||
   Max(AA,SPA) || Min(ANonce,SNonce) || Max(ANonce,SNonce)). */
int ptk_derive(int akm, const uint8_t *pmk, size_t pmklen, const uint8_t aa[6], const uint8_t spa[6],
	       const uint8_t anonce[32], const uint8_t snonce[32], struct ptk *ptk)
{
	uint8_t data[76], out[48];
	memcpy(data, min6(aa, spa), 6);
	memcpy(data + 6, max6(aa, spa), 6);
	memcpy(data + 12, min32(anonce, snonce), 32);
	memcpy(data + 44, max32(anonce, snonce), 32);
	int r;
	if (akm == AKM_PSK)
		r = prf_sha1(pmk, pmklen, "Pairwise key expansion", data, sizeof data, out, sizeof out);
	else if (akm == AKM_PSK_SHA256 || akm == AKM_SAE)
		r = kdf_sha256(pmk, pmklen, "Pairwise key expansion", data, sizeof data, out, sizeof out);
	else
		r = -1;
	if (!r) {
		memcpy(ptk->kck, out, 16);
		memcpy(ptk->kek, out + 16, 16);
		memcpy(ptk->tk, out + 32, 16);
	}
	wc_wipe(out, sizeof out);
	return r;
}

int pmkid_derive(int akm, const uint8_t *pmk, size_t pmklen, const uint8_t aa[6], const uint8_t spa[6],
		 uint8_t pmkid[16])
{
	const uint8_t *p[3] = { (const uint8_t *)"PMK Name", aa, spa };
	const size_t l[3] = { 8, 6, 6 };
	uint8_t h[32];
	int r = akm == AKM_PSK ? hmac_sha1_v(pmk, pmklen, 3, p, l, h) : hmac_sha256_v(pmk, pmklen, 3, p, l, h);
	memcpy(pmkid, h, 16);
	return r;
}

int eapol_mic(int ver, int akm, const uint8_t kck[16], const uint8_t *frame, size_t len, uint8_t mic[16])
{
	if (ver == 2 && akm == AKM_PSK) {
		uint8_t h[20];
		const uint8_t *p[1] = { frame };
		const size_t l[1] = { len };
		if (hmac_sha1_v(kck, 16, 1, p, l, h)) return -1;
		memcpy(mic, h, 16);
		return 0;
	}
	if ((ver == 3 && akm == AKM_PSK_SHA256) || (ver == 0 && akm == AKM_SAE))
		return aes_cmac(kck, frame, len, mic);
	return -1;          /* version 1 (RC4/HMAC-MD5, TKIP era) is refused */
}

static int kek_import(const uint8_t kek[16], psa_key_id_t *id)
{
	psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
	psa_set_key_type(&a, PSA_KEY_TYPE_AES);
	psa_set_key_bits(&a, 128);
	psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
	psa_set_key_algorithm(&a, PSA_ALG_ECB_NO_PADDING);
	return psa_import_key(&a, kek, 16, id) == PSA_SUCCESS ? 0 : -1;
}

static int aes_ecb(psa_key_id_t id, int enc, uint8_t blk[16])
{
	uint8_t o[16];
	size_t ol;
	psa_status_t s = enc ? psa_cipher_encrypt(id, PSA_ALG_ECB_NO_PADDING, blk, 16, o, 16, &ol)
			     : psa_cipher_decrypt(id, PSA_ALG_ECB_NO_PADDING, blk, 16, o, 16, &ol);
	if (s != PSA_SUCCESS) return -1;
	memcpy(blk, o, 16);
	wc_wipe(o, sizeof o);
	return 0;
}

static const uint8_t KW_IV[8] = { 0xa6, 0xa6, 0xa6, 0xa6, 0xa6, 0xa6, 0xa6, 0xa6 };

/* RFC 3394 section 2.2.1, index-based form. */
int aes_wrap(const uint8_t kek[16], const uint8_t *in, size_t inlen, uint8_t *out)
{
	if (inlen % 8 || inlen < 16) return -1;
	size_t n = inlen / 8;
	uint8_t a[8], b[16];
	psa_key_id_t id;
	if (kek_import(kek, &id)) return -1;
	memcpy(a, KW_IV, 8);
	memmove(out + 8, in, inlen);
	for (int j = 0; j <= 5; j++)
		for (size_t i = 1; i <= n; i++) {
			memcpy(b, a, 8);
			memcpy(b + 8, out + 8 * i, 8);
			if (aes_ecb(id, 1, b)) { psa_destroy_key(id); return -1; }
			uint64_t t = (uint64_t)n * j + i;
			memcpy(a, b, 8);
			for (int k = 0; k < 8; k++) a[7 - k] ^= (uint8_t)(t >> (8 * k));
			memcpy(out + 8 * i, b + 8, 8);
		}
	memcpy(out, a, 8);
	wc_wipe(b, sizeof b);
	psa_destroy_key(id);
	return 0;
}

/* RFC 3394 section 2.2.2 with the 2.2.3 integrity check. */
int aes_unwrap(const uint8_t kek[16], const uint8_t *in, size_t inlen, uint8_t *out)
{
	if (inlen % 8 || inlen < 24) return -1;
	size_t n = inlen / 8 - 1;
	uint8_t a[8], b[16];
	psa_key_id_t id;
	if (kek_import(kek, &id)) return -1;
	memcpy(a, in, 8);
	memmove(out, in + 8, inlen - 8);
	for (int j = 5; j >= 0; j--)
		for (size_t i = n; i >= 1; i--) {
			uint64_t t = (uint64_t)n * j + i;
			memcpy(b, a, 8);
			for (int k = 0; k < 8; k++) b[7 - k] ^= (uint8_t)(t >> (8 * k));
			memcpy(b + 8, out + 8 * (i - 1), 8);
			if (aes_ecb(id, 0, b)) { psa_destroy_key(id); wc_wipe(out, inlen - 8); return -1; }
			memcpy(a, b, 8);
			memcpy(out + 8 * (i - 1), b + 8, 8);
		}
	wc_wipe(b, sizeof b);
	psa_destroy_key(id);
	if (wc_memcmp(a, KW_IV, 8)) {
		wc_wipe(out, inlen - 8);
		return -1;
	}
	return 0;
}
