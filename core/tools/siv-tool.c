/* Workspace helper for tests/net: AES-SIV on hex inputs.
     siv-tool seal KEY AD NONCE PLAIN | open KEY AD NONCE CIPHER   ("-" = empty) */
#include "../net/aes_siv.h"
#include <psa/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t unhex(const char *s, uint8_t *out, size_t max)
{
	if (!strcmp(s, "-")) return 0;
	size_t n = strlen(s) / 2;
	if (n > max) exit(2);
	for (size_t i = 0; i < n; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) exit(2);
		out[i] = v;
	}
	return n;
}

int main(int argc, char **argv)
{
	static uint8_t k[32], ad[4096], n[256], in[4096], out[4096 + 16];
	if (argc != 6 || psa_crypto_init() != PSA_SUCCESS) return 2;
	if (unhex(argv[2], k, 32) != 32) return 2;
	size_t al = unhex(argv[3], ad, sizeof ad), nl = unhex(argv[4], n, sizeof n), il = unhex(argv[5], in, sizeof in);
	int r;
	size_t ol;
	if (!strcmp(argv[1], "seal")) { r = aes_siv_seal(k, ad, al, n, nl, in, il, out); ol = il + 16; }
	else { r = aes_siv_open(k, ad, al, n, nl, in, il, out); ol = il >= 16 ? il - 16 : 0; }
	if (r) { printf("ERROR\n"); return 1; }
	for (size_t i = 0; i < ol; i++) printf("%02x", out[i]);
	printf(ol ? "\n" : "-\n");
	return 0;
}
