/* Crypto pieces for LUKS2, built on Mbed TLS (PSA API) and the upstream
   Argon2 reference code. Ours: AES-XTS on top of AES blocks, PBKDF2 glue,
   the LUKS anti-forensic merge. */
#ifndef VOIDIX_CRYPTO_H
#define VOIDIX_CRYPTO_H
#include <stdint.h>
#include <stddef.h>
#include <psa/crypto.h>

int crypto_init(void);
int sha256(const void *a, size_t alen, const void *b, size_t blen, uint8_t out[32]);
int pbkdf2_sha256(const uint8_t *pw, size_t pwlen, const uint8_t *salt, size_t saltlen,
		  unsigned iterations, uint8_t *out, size_t outlen);
/* Argon2 type: 1 = argon2i, 2 = argon2id. memory in KiB. The key is there before that memory is wiped and given back: threads do that
   while the caller goes on. argon2_wait waits for them: before execve or _exit (a normal exit does it by itself). For one thread. */
int argon2_derive(int type, const uint8_t *pw, size_t pwlen, const uint8_t *salt, size_t saltlen,
		  unsigned t, unsigned m, unsigned p, uint8_t *out, size_t outlen);
void argon2_wait(void);
/* The memory for the next argon2_derive (KiB), fetched beforehand while the person is still typing: a gibibyte takes the kernel a tenth
   of a second. Does nothing when half of the free memory would not do. argon2_forget: it is not needed after all. */
void argon2_prepare(unsigned m);
void argon2_forget(void);

/* AES-XTS ("aes-xts-plain64"): key is two AES keys (32 or 64 bytes in total). */
struct xts { psa_key_id_t k1, k2; uint8_t *tmp; size_t tmpsize; };
int xts_init(struct xts *x, const uint8_t *key, size_t keylen);
void xts_free(struct xts *x);
/* En/decrypt len bytes (a multiple of sector) in place. Sector i uses
   IV number first_iv + i * iv_step (plain64: little-endian 64-bit). */
int xts_crypt(struct xts *x, int encrypt, uint8_t *buf, size_t len, unsigned sector,
	      uint64_t first_iv, uint64_t iv_step);

/* LUKS anti-forensic merge (AF_merge, hash sha256). */
int af_merge_sha256(const uint8_t *src, uint8_t *dst, size_t blocksize, unsigned stripes);

/* The reverse: split key (blocksize bytes) into stripes blocks that merge back to it
   (random from getrandom). dst is blocksize*stripes bytes. */
int af_split_sha256(const uint8_t *src, uint8_t *dst, size_t blocksize, unsigned stripes);
/* Random bytes from the kernel. */
int random_bytes(void *p, size_t n);

void wipe(void *p, size_t n);

#endif
