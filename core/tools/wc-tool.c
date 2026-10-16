/* Workspace helper for tests/wifi: runs the Wi-Fi key derivation code on
   hex inputs so it can be compared with independent references.
     wc-tool psk PASSPHRASE SSIDHEX
     wc-tool prf KEYHEX LABEL DATAHEX OUTBYTES
     wc-tool kdf KEYHEX LABEL DATAHEX OUTBYTES
     wc-tool ptk AKM PMKHEX AA SPA ANONCE SNONCE     (prints KCK KEK TK)
     wc-tool pmkid AKM PMKHEX AA SPA
     wc-tool mic VER AKM KCKHEX FRAMEHEX
     wc-tool wrap KEKHEX DATAHEX | unwrap KEKHEX DATAHEX
     wc-tool cmac KEYHEX DATAHEX */
#include "../wifi/wpa_crypto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t unhex(const char *s, uint8_t *out, size_t max)
{
	size_t n = strlen(s) / 2;
	if (n > max) { fprintf(stderr, "input too long\n"); exit(2); }
	for (size_t i = 0; i < n; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) { fprintf(stderr, "bad hex\n"); exit(2); }
		out[i] = v;
	}
	return n;
}

static void hex(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) printf("%02x", p[i]);
}

int main(int argc, char **argv)
{
	static uint8_t a[4096], b[4096], c[4096], d[64], e[64], f[64];
	if (wc_init() || argc < 2) return 2;
	const char *cmd = argv[1];
	int r = -1;
	if (!strcmp(cmd, "psk") && argc == 4) {
		size_t sl = unhex(argv[3], a, 32);
		r = wpa_psk(argv[2], a, sl, b);
		if (!r) hex(b, 32);
	} else if ((!strcmp(cmd, "prf") || !strcmp(cmd, "kdf")) && argc == 6) {
		size_t kl = unhex(argv[2], a, sizeof a), dl = unhex(argv[4], b, sizeof b);
		size_t ol = atoi(argv[5]);
		r = cmd[0] == 'p' ? prf_sha1(a, kl, argv[3], b, dl, c, ol) : kdf_sha256(a, kl, argv[3], b, dl, c, ol);
		if (!r) hex(c, ol);
	} else if (!strcmp(cmd, "ptk") && argc == 8) {
		size_t pl = unhex(argv[3], a, 64);
		unhex(argv[4], d, 6); unhex(argv[5], e, 6);
		unhex(argv[6], b, 32); unhex(argv[7], c, 32);
		struct ptk p;
		r = ptk_derive(atoi(argv[2]), a, pl, d, e, b, c, &p);
		if (!r) { hex(p.kck, 16); printf(" "); hex(p.kek, 16); printf(" "); hex(p.tk, 16); }
	} else if (!strcmp(cmd, "pmkid") && argc == 6) {
		size_t pl = unhex(argv[3], a, 64);
		unhex(argv[4], d, 6); unhex(argv[5], e, 6);
		r = pmkid_derive(atoi(argv[2]), a, pl, d, e, f);
		if (!r) hex(f, 16);
	} else if (!strcmp(cmd, "mic") && argc == 6) {
		unhex(argv[4], d, 16);
		size_t fl = unhex(argv[5], a, sizeof a);
		r = eapol_mic(atoi(argv[2]), atoi(argv[3]), d, a, fl, e);
		if (!r) hex(e, 16);
	} else if ((!strcmp(cmd, "wrap") || !strcmp(cmd, "unwrap")) && argc == 4) {
		unhex(argv[2], d, 16);
		size_t dl = unhex(argv[3], a, sizeof a - 8);
		if (cmd[0] == 'w') { r = aes_wrap(d, a, dl, b); if (!r) hex(b, dl + 8); }
		else { r = aes_unwrap(d, a, dl, b); if (!r) hex(b, dl - 8); }
	} else if (!strcmp(cmd, "cmac") && argc == 4) {
		unhex(argv[2], d, 16);
		size_t dl = unhex(argv[3], a, sizeof a);
		r = aes_cmac(d, a, dl, e);
		if (!r) hex(e, 16);
	} else {
		fprintf(stderr, "usage: see the comment at the top of wc-tool.c\n");
		return 2;
	}
	if (r) { printf("ERROR\n"); return 1; }
	printf("\n");
	return 0;
}
