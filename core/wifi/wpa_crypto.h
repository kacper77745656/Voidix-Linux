/* Key derivation and frame protection for WPA2/WPA3-Personal (IEEE
   802.11-2020 clause 12.7), on top of Mbed TLS (PSA) primitives. */
#ifndef VOIDIX_WPA_CRYPTO_H
#define VOIDIX_WPA_CRYPTO_H
#include <stdint.h>
#include <stddef.h>

/* AKM suite selectors we speak (00-0F-AC:n). */
#define AKM_PSK         2
#define AKM_PSK_SHA256  6
#define AKM_SAE         8

int wc_init(void);
int wc_random(void *buf, size_t n);
void wc_wipe(void *p, size_t n);
/* Constant-time compare: 0 if equal. */
int wc_memcmp(const void *a, const void *b, size_t n);

/* Message authentication over several pieces (n of them). */
int hmac_sha1_v(const uint8_t *key, size_t klen, int n, const uint8_t *const p[], const size_t l[], uint8_t out[20]);
int hmac_sha256_v(const uint8_t *key, size_t klen, int n, const uint8_t *const p[], const size_t l[], uint8_t out[32]);
int hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *d, size_t len, uint8_t out[32]);
int aes_cmac(const uint8_t key[16], const uint8_t *d, size_t len, uint8_t out[16]);
int sha256_v(int n, const uint8_t *const p[], const size_t l[], uint8_t out[32]);

/* PSK from a passphrase (8..63 printable characters) or 64 hex digits. */
int wpa_psk(const char *pass, const uint8_t *ssid, size_t ssidlen, uint8_t pmk[32]);

/* 802.11 PRF-n (HMAC-SHA1) and KDF-SHA256-n; outlen in bytes. */
int prf_sha1(const uint8_t *key, size_t klen, const char *label, const uint8_t *data, size_t dlen,
	     uint8_t *out, size_t outlen);
int kdf_sha256(const uint8_t *key, size_t klen, const char *label, const uint8_t *data, size_t dlen,
	       uint8_t *out, size_t outlen);

/* Pairwise keys for CCMP-128: 16-byte KCK, KEK and TK. */
struct ptk { uint8_t kck[16], kek[16], tk[16]; };
int ptk_derive(int akm, const uint8_t *pmk, size_t pmklen, const uint8_t aa[6], const uint8_t spa[6],
	       const uint8_t anonce[32], const uint8_t snonce[32], struct ptk *ptk);
/* PMKID = Truncate-128(HMAC-SHA1/SHA256(PMK, "PMK Name" || AA || SPA)). */
int pmkid_derive(int akm, const uint8_t *pmk, size_t pmklen, const uint8_t aa[6], const uint8_t spa[6],
		 uint8_t pmkid[16]);

/* EAPOL-Key MIC (16 bytes) over the whole EAPOL frame with the MIC field
   zeroed. ver = key descriptor version (2 = HMAC-SHA1-128, 3 = AES-CMAC,
   0 = defined by the AKM, which for SAE is AES-CMAC). */
int eapol_mic(int ver, int akm, const uint8_t kck[16], const uint8_t *frame, size_t len, uint8_t mic[16]);

/* AES key wrap (RFC 3394) with a 128-bit KEK. Unwrap returns -1 when the
   integrity check fails. out is inlen - 8 / inlen + 8 bytes. */
int aes_unwrap(const uint8_t kek[16], const uint8_t *in, size_t inlen, uint8_t *out);
int aes_wrap(const uint8_t kek[16], const uint8_t *in, size_t inlen, uint8_t *out);

#endif
