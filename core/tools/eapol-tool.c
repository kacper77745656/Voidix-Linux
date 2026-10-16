/* Workspace helper for tests/wifi: drives the supplicant handshake code
   (core/wifi/eapol.c) from a test authenticator, one line per command.
     init AKM PMF PMK AA SPA OWN_IE AP_RSN_BEACON AP_RSN_PROBE AP_RSNXE_BEACON AP_RSNXE_PROBE
     rx ENCRYPTED FRAME
   (hex arguments; "-" = empty). For each rx it prints one line:
     tx=HEX|- ptk=TK|- gtk=IDX:KEY:RSC|- igtk=IDX:KEY:IPN|- auth=0|1 deauth=N msg=TEXT */
#include "../wifi/eapol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t unhex(const char *s, uint8_t *out, size_t max)
{
	if (!strcmp(s, "-")) return 0;
	size_t n = strlen(s) / 2;
	if (n > max) n = max;
	for (size_t i = 0; i < n; i++) {
		unsigned v;
		if (sscanf(s + 2 * i, "%2x", &v) != 1) return 0;
		out[i] = v;
	}
	return n;
}

static void hex(const uint8_t *p, size_t n)
{
	if (!n) { printf("-"); return; }
	for (size_t i = 0; i < n; i++) printf("%02x", p[i]);
}

int main(void)
{
	static char line[16384];
	static uint8_t frame[4096];
	static struct supp s;
	if (wc_init()) return 2;
	setvbuf(stdout, NULL, _IOLBF, 0);
	while (fgets(line, sizeof line, stdin)) {
		char *argv[16];
		int argc = 0;
		for (char *t = strtok(line, " \n"); t && argc < 16; t = strtok(NULL, " \n")) argv[argc++] = t;
		if (argc == 11 && !strcmp(argv[0], "init")) {
			supp_clear(&s);
			s.akm = atoi(argv[1]);
			s.pmf = atoi(argv[2]);
			unhex(argv[3], s.pmk, 32);
			unhex(argv[4], s.aa, 6);
			unhex(argv[5], s.spa, 6);
			s.own_ie_len = unhex(argv[6], s.own_ie, sizeof s.own_ie);
			s.ap_rsn_len[0] = unhex(argv[7], s.ap_rsn[0], sizeof s.ap_rsn[0]);
			s.ap_rsn_len[1] = unhex(argv[8], s.ap_rsn[1], sizeof s.ap_rsn[1]);
			s.ap_rsnxe_len[0] = unhex(argv[9], s.ap_rsnxe[0], sizeof s.ap_rsnxe[0]);
			s.ap_rsnxe_len[1] = unhex(argv[10], s.ap_rsnxe[1], sizeof s.ap_rsnxe[1]);
			printf("ok\n");
		} else if (argc == 3 && !strcmp(argv[0], "rx")) {
			size_t n = unhex(argv[2], frame, sizeof frame);
			struct supp_out o;
			supp_rx(&s, frame, n, atoi(argv[1]), &o);
			printf("tx="); hex(o.tx, o.txlen);
			printf(" ptk="); if (o.install_ptk) hex(s.ptk.tk, 16); else printf("-");
			printf(" gtk=");
			if (o.install_gtk) { printf("%d:", o.gtk_idx); hex(o.gtk, o.gtk_len); printf(":"); hex(o.gtk_rsc, 6); }
			else printf("-");
			printf(" igtk=");
			if (o.install_igtk) { printf("%d:", o.igtk_idx); hex(o.igtk, 16); printf(":"); hex(o.ipn, 6); }
			else printf("-");
			printf(" auth=%d deauth=%d msg=%s\n", o.authorize, o.deauth, o.msg);
		} else {
			printf("bad command\n");
		}
	}
	supp_clear(&s);
	return 0;
}
