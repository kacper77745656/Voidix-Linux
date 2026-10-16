/* Workspace helper for tests/wifi: runs two SAE parties against each other
   (both directions of the exchange through our code), with random MAC
   addresses, passwords and SSIDs, and reports whether the PMKs, PMKIDs
   and confirms agree; a wrong password must make the confirms fail.
     sae-tool selftest ROUNDS
     sae-tool pwe H2E OWNMAC PEERMAC PASSWORD SSIDHEX     (prints x||y)  */
#include "../wifi/sae.h"
#include "../wifi/wpa_crypto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int unhex(const char *s, uint8_t *out, size_t max)
{
	size_t n = strlen(s) / 2;
	if (n > max) return -1;
	for (size_t i = 0; i < n; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) return -1;
		out[i] = v;
	}
	return n;
}

static int exchange(int h2e, const char *pw_a, const char *pw_b, int *agree)
{
	uint8_t ma[6], mb[6], ssid[32], ca[512], cb[512], fa[64], fb[64];
	wc_random(ma, 6);
	wc_random(mb, 6);
	wc_random(ssid, sizeof ssid);
	size_t ssid_len = 1 + ssid[0] % 32;
	struct sae *a = sae_new(), *b = sae_new();
	int ret = -1;
	if (!a || !b) goto out;
	if (sae_prepare(a, ma, mb, pw_a, ssid, ssid_len, h2e) || sae_prepare(b, mb, ma, pw_b, ssid, ssid_len, h2e)) goto out;
	uint8_t pa[64], pb[64];
	sae_debug_pwe(a, pa);
	sae_debug_pwe(b, pb);
	size_t la = sae_write_commit(a, ca, sizeof ca), lb = sae_write_commit(b, cb, sizeof cb);
	if (!la || !lb || sae_process_commit(a, cb, lb) || sae_process_commit(b, ca, la)) goto out;
	/* A reflected commit must be refused. */
	struct sae *r = sae_new();
	sae_prepare(r, ma, mb, pw_a, ssid, ssid_len, h2e);
	uint8_t cr[512];
	size_t lr = sae_write_commit(r, cr, sizeof cr);
	if (!sae_process_commit(r, cr, lr)) { printf("reflected commit accepted!\n"); sae_free(r); goto out; }
	sae_free(r);
	size_t ka = sae_write_confirm(a, fa, sizeof fa), kb = sae_write_confirm(b, fb, sizeof fb);
	if (!ka || !kb) goto out;
	int ok_a = !sae_check_confirm(a, fb, kb), ok_b = !sae_check_confirm(b, fa, ka);
	int same_pwe = !memcmp(pa, pb, 64);
	*agree = ok_a && ok_b && same_pwe && sae_pmk(a) && sae_pmk(b) && !memcmp(sae_pmk(a), sae_pmk(b), 32) &&
		 !memcmp(sae_pmkid(a), sae_pmkid(b), 16);
	ret = 0;
out:
	sae_free(a);
	sae_free(b);
	return ret;
}

int main(int argc, char **argv)
{
	if (wc_init()) return 2;
	if (argc == 3 && !strcmp(argv[1], "selftest")) {
		int rounds = atoi(argv[2]), bad = 0;
		for (int h2e = 0; h2e <= 1; h2e++) {
			int good = 0, wrong_ok = 0;
			struct timespec t0, t1;
			clock_gettime(CLOCK_MONOTONIC, &t0);
			for (int i = 0; i < rounds; i++) {
				char pw[64];
				uint8_t r[16];
				wc_random(r, sizeof r);
				snprintf(pw, sizeof pw, "pw-%02x%02x%02x%02x-%d", r[0], r[1], r[2], r[3], i);
				int agree = 0;
				if (exchange(h2e, pw, pw, &agree)) { printf("exchange failed\n"); bad++; continue; }
				good += agree;
				char other[72];
				snprintf(other, sizeof other, "%sx", pw);
				agree = 1;
				if (exchange(h2e, pw, other, &agree) == 0 && !agree) wrong_ok++;
			}
			clock_gettime(CLOCK_MONOTONIC, &t1);
			double ms = ((t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / (2.0 * rounds);
			printf("%s  %s: same password agrees %d/%d, different password fails %d/%d (%.1f ms per exchange)\n",
			       good == rounds && wrong_ok == rounds ? "PASS" : "FAIL", h2e ? "hash-to-element" : "hunting and pecking",
			       good, rounds, wrong_ok, rounds, ms);
			bad += good != rounds || wrong_ok != rounds;
		}
		return bad != 0;
	}
	if (argc == 7 && !strcmp(argv[1], "pwe")) {
		uint8_t own[6], peer[6], ssid[32], pwe[64];
		int sl = unhex(argv[6], ssid, 32);
		if (unhex(argv[3], own, 6) != 6 || unhex(argv[4], peer, 6) != 6 || sl < 0) return 2;
		struct sae *s = sae_new();
		if (!s || sae_prepare(s, own, peer, argv[5], ssid, sl, atoi(argv[2])) || sae_debug_pwe(s, pwe)) { printf("ERROR\n"); return 1; }
		for (int i = 0; i < 64; i++) printf("%02x", pwe[i]);
		printf("\n");
		sae_free(s);
		return 0;
	}
	fprintf(stderr, "usage: sae-tool selftest ROUNDS | pwe H2E OWN PEER PASSWORD SSIDHEX\n");
	return 2;
}
