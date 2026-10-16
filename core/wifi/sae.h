/* SAE (Simultaneous Authentication of Equals): the WPA3-Personal password
   exchange, IEEE 802.11-2020 12.4, on elliptic curve group 19 (P-256),
   with both ways of turning the password into a curve point: hunting and
   pecking (12.4.4.2.2) and hash-to-element (12.4.4.2.3). Built on Mbed
   TLS's internal elliptic-curve and big-number code. */
#ifndef VOIDIX_SAE_H
#define VOIDIX_SAE_H
#include <stdint.h>
#include <stddef.h>

struct sae;                     /* opaque */

/* Status codes in SAE authentication frames. */
#define SAE_STATUS_OK          0
#define SAE_STATUS_TOKEN       76   /* anti-clogging token required */
#define SAE_STATUS_GROUP       77   /* group not supported */
#define SAE_STATUS_H2E         126  /* commit uses hash-to-element */

struct sae *sae_new(void);
void sae_free(struct sae *s);
/* Derive the password element and our commit values. own/peer: MAC
   addresses. h2e: use hash-to-element. Returns 0 or -1. */
int sae_prepare(struct sae *s, const uint8_t own[6], const uint8_t peer[6], const char *password,
		const uint8_t *ssid, size_t ssid_len, int h2e);
/* Remember an anti-clogging token from the access point (the body of its
   status-76 frame); the next commit carries it. */
int sae_set_token(struct sae *s, const uint8_t *body, size_t len);
/* Our commit (frame body after the 6-byte algorithm/transaction/status). */
size_t sae_write_commit(struct sae *s, uint8_t *out, size_t max);
/* The peer's commit. Returns 0, or -1 (bad or reflected values). */
int sae_process_commit(struct sae *s, const uint8_t *body, size_t len);
size_t sae_write_confirm(struct sae *s, uint8_t *out, size_t max);
/* The peer's confirm: 0 when it proves the peer knows the password. */
int sae_check_confirm(struct sae *s, const uint8_t *body, size_t len);
/* After a good confirm: the PMK for the 4-way handshake and its PMKID. */
const uint8_t *sae_pmk(const struct sae *s);
const uint8_t *sae_pmkid(const struct sae *s);

/* For tests: the password element (x||y, 64 bytes) and keys. */
int sae_debug_pwe(const struct sae *s, uint8_t out[64]);
const uint8_t *sae_debug_kck(const struct sae *s);
/* For tests: fix our random values instead of drawing them. */
int sae_debug_set_rand(struct sae *s, const uint8_t rand[32], const uint8_t mask[32]);

#endif
