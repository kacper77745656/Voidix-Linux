/* AES-SIV-CMAC-256 (RFC 5297) with one associated-data string and a nonce,
   as NTS uses it. key: 32 bytes (CMAC half, then CTR half). */
#ifndef VOIDIX_AES_SIV_H
#define VOIDIX_AES_SIV_H
#include <stdint.h>
#include <stddef.h>

/* out gets 16 + plen bytes (tag, then ciphertext). */
int aes_siv_seal(const uint8_t key[32], const uint8_t *ad, size_t adlen, const uint8_t *nonce, size_t nlen,
		 const uint8_t *p, size_t plen, uint8_t *out);
/* c is tag + ciphertext; out gets clen - 16 bytes. -1 if not authentic. */
int aes_siv_open(const uint8_t key[32], const uint8_t *ad, size_t adlen, const uint8_t *nonce, size_t nlen,
		 const uint8_t *c, size_t clen, uint8_t *out);

#endif
