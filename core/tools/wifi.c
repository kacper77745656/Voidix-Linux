/* wifi: the terminal front end for vwifi (until the desktop's settings app).
     wifi [status]        what Wi-Fi is doing, and this computer's addresses
     wifi scan            networks in range
     wifi add NAME        save a network (asks for its password) and join it
     wifi list            saved networks
     wifi forget NAME     remove a saved network
   Talks to vwifi over /run/vwifi/control. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <termios.h>
#include <unistd.h>

#define CTL_PATH "/run/vwifi/control"

static int conn(void)
{
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = CTL_PATH };
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a)) {
		fprintf(stderr, "wifi: can't reach the Wi-Fi service (vwifi): %s\n", strerror(errno));
		exit(1);
	}
	return fd;
}

/* Send one command; collect the reply lines (up to "end"). */
static char *ask(const char *cmd)
{
	int fd = conn();
	size_t len = strlen(cmd);
	if (write(fd, cmd, len) != (ssize_t)len) { perror("wifi"); exit(1); }
	size_t cap = 65536, n = 0;
	char *buf = malloc(cap);
	for (;;) {
		if (n + 4096 > cap) buf = realloc(buf, cap *= 2);
		ssize_t r = read(fd, buf + n, cap - n - 1);
		if (r <= 0) break;
		n += r;
		buf[n] = 0;
		if (n >= 4 && (!strcmp(buf + n - 4, "end\n") && (n == 4 || buf[n - 5] == '\n'))) break;
	}
	buf[n] = 0;
	close(fd);
	return buf;
}

static void tohex(char *out, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", (unsigned char)s[i]);
	out[2 * n] = 0;
}

/* A network name from hex, shown safely (control characters escaped). */
static void name_from_hex(char *out, size_t max, const char *hex)
{
	size_t o = 0;
	if (!strcmp(hex, "-")) { snprintf(out, max, "(hidden)"); return; }
	for (size_t i = 0; hex[2 * i] && hex[2 * i + 1] && o + 5 < max; i++) {
		unsigned v = '?';
		sscanf(hex + 2 * i, "%2x", &v);
		if (v < 32 || v == 127) o += snprintf(out + o, max - o, "\\x%02x", v);
		else out[o++] = v;
	}
	out[o] = 0;
}

static int has_error(const char *r)
{
	if (strncmp(r, "error ", 6)) return 0;
	const char *e = strchr(r, '\n');
	fprintf(stderr, "wifi: %.*s\n", (int)(e ? e - r - 6 : (long)strlen(r) - 6), r + 6);
	return 1;
}

static const char *sec_text(const char *s)
{
	if (!strcmp(s, "wpa2")) return "WPA2";
	if (!strcmp(s, "wpa3")) return "WPA3";
	if (!strcmp(s, "wpa2/wpa3")) return "WPA2/WPA3";
	if (!strcmp(s, "open")) return "open";
	if (!strcmp(s, "wpa1") || !strcmp(s, "tkip")) return "old WPA/TKIP";
	if (!strcmp(s, "enterprise")) return "Enterprise";
	return "other";
}

static const char *band(unsigned f)
{
	return f >= 5925 ? "6 GHz" : f >= 4900 ? "5 GHz" : "2.4 GHz";
}

static void addresses(const char *ifname)
{
	struct ifaddrs *ifa, *i;
	if (getifaddrs(&ifa)) return;
	for (i = ifa; i; i = i->ifa_next) {
		if (!i->ifa_addr || strcmp(i->ifa_name, ifname)) continue;
		char a[INET6_ADDRSTRLEN];
		if (i->ifa_addr->sa_family == AF_INET) {
			inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, a, sizeof a);
			printf("  IPv4 address: %s\n", a);
		} else if (i->ifa_addr->sa_family == AF_INET6) {
			struct in6_addr *x = &((struct sockaddr_in6 *)i->ifa_addr)->sin6_addr;
			if (IN6_IS_ADDR_LINKLOCAL(x)) continue;
			inet_ntop(AF_INET6, x, a, sizeof a);
			printf("  IPv6 address: %s\n", a);
		}
	}
	freeifaddrs(ifa);
}

static int status(void)
{
	char *r = ask("status\n");
	if (has_error(r)) return 1;
	char state[32] = "", ifname[32] = "", net[160] = "", bssid[32] = "", sec[32] = "", mac[32] = "", note[200] = "";
	unsigned freq = 0;
	int signal = 0;
	for (char *l = strtok(r, "\n"); l; l = strtok(NULL, "\n")) {
		if (!strncmp(l, "state ", 6)) snprintf(state, sizeof state, "%s", l + 6);
		else if (!strncmp(l, "interface ", 10)) snprintf(ifname, sizeof ifname, "%s", l + 10);
		else if (!strncmp(l, "network ", 8)) name_from_hex(net, sizeof net, l + 8);
		else if (!strncmp(l, "bssid ", 6)) snprintf(bssid, sizeof bssid, "%s", l + 6);
		else if (!strncmp(l, "freq ", 5)) freq = atoi(l + 5);
		else if (!strncmp(l, "signal ", 7)) signal = atoi(l + 7);
		else if (!strncmp(l, "security ", 9)) snprintf(sec, sizeof sec, "%s", l + 9);
		else if (!strncmp(l, "mac ", 4)) snprintf(mac, sizeof mac, "%s", l + 4);
		else if (!strncmp(l, "note ", 5)) snprintf(note, sizeof note, "%s", l + 5);
		else if (!strncmp(l, "wrong-password ", 15)) {
			char n[160];
			name_from_hex(n, sizeof n, l + 15);
			printf("Saved network \"%s\": the password seems wrong. Run: wifi add %s\n", n, n);
		}
	}
	if (!strcmp(state, "connected")) printf("Wi-Fi: connected to \"%s\"\n", net);
	else if (!strcmp(state, "connecting")) printf("Wi-Fi: connecting to \"%s\"\n", net);
	else printf("Wi-Fi: %s\n", state);
	if (freq) {
		printf("  Band: %s (%u MHz), signal %d dBm when joined\n", band(freq), freq, signal);
		printf("  Security: %s%s\n", !strncmp(sec, "wpa3-h2e", 8) ? "WPA3 (hash-to-element)" : !strncmp(sec, "wpa3", 4) ? "WPA3" :
		       !strncmp(sec, "wpa2-sha256", 11) ? "WPA2 (SHA-256)" : "WPA2",
		       strstr(sec, "+pmf") ? ", protected management frames" : "");
		printf("  Router: %s\n", bssid);
	}
	if (mac[0]) printf("  This computer's Wi-Fi address: %s (random, new each connection)\n", mac);
	if (note[0]) printf("  Last problem: %s\n", note);
	if (ifname[0] && !strcmp(state, "connected")) addresses(ifname);
	free(r);
	return 0;
}

struct row { char name[160]; int signal; unsigned bands; char sec[16]; int ok, saved; };

static int scan(void)
{
	printf("Scanning...\n");
	char *r = ask("scan\n");
	if (has_error(r)) return 1;
	static struct row rows[128];
	int n = 0, hidden = 0;
	for (char *l = strtok(r, "\n"); l; l = strtok(NULL, "\n")) {
		char bssid[32], sec[16], hex[80];
		unsigned freq;
		int sig, ok, saved;
		if (sscanf(l, "bss %31s %u %d %15s %d %d %79s", bssid, &freq, &sig, sec, &ok, &saved, hex) != 7) continue;
		/* Hidden networks send no name, or a name of only zero bytes. */
		if (!strcmp(hex, "-") || !hex[strspn(hex, "0")]) { hidden++; continue; }
		char name[160];
		name_from_hex(name, sizeof name, hex);
		int i;
		for (i = 0; i < n && strcmp(rows[i].name, name); i++);
		if (i == n) {
			if (n == 128) continue;
			memset(&rows[n], 0, sizeof rows[n]);
			snprintf(rows[n].name, sizeof rows[n].name, "%s", name);
			rows[n].signal = -1000;
			n++;
		}
		struct row *w = &rows[i];
		w->bands |= freq >= 5925 ? 4 : freq >= 4900 ? 2 : 1;
		if (sig > w->signal) { w->signal = sig; snprintf(w->sec, sizeof w->sec, "%s", sec); w->ok = ok; }
		w->saved |= saved;
	}
	if (!n) printf("No networks found.\n");
	else printf("Signal   Bands          Security       Name\n");
	for (int i = 0; i < n; i++) {
		char b[32] = "";
		if (rows[i].bands & 1) strcat(b, "2.4 ");
		if (rows[i].bands & 2) strcat(b, "5 ");
		if (rows[i].bands & 4) strcat(b, "6 ");
		strcat(b, "GHz");
		printf("%4d dBm %-14s %-14s %s%s%s\n", rows[i].signal, b, sec_text(rows[i].sec), rows[i].name,
		       rows[i].saved ? "  (saved)" : "", rows[i].ok ? "" : "  (can't join: not supported)");
	}
	if (hidden) printf("(%d hidden network%s not shown)\n", hidden, hidden == 1 ? "" : "s");
	free(r);
	return 0;
}

static int read_password(char *out, size_t max, const char *name)
{
	int tty = open("/dev/tty", O_RDWR | O_CLOEXEC);
	FILE *in = stdin;
	struct termios old, t;
	int echo_off = 0;
	if (tty >= 0 && isatty(tty)) {
		dprintf(tty, "Password for \"%s\": ", name);
		tcgetattr(tty, &old);
		t = old;
		t.c_lflag &= ~(ECHO | ECHONL);
		tcsetattr(tty, TCSAFLUSH, &t);
		echo_off = 1;
		in = fdopen(tty, "r");
	}
	int ok = fgets(out, max, in) != NULL;
	if (echo_off) {
		tcsetattr(tty, TCSAFLUSH, &old);
		dprintf(tty, "\n");
		fclose(in);
	} else if (tty >= 0) {
		close(tty);
	}
	if (!ok) return -1;
	out[strcspn(out, "\r\n")] = 0;
	return 0;
}

static char *join(int argc, char **argv)
{
	static char name[256];
	name[0] = 0;
	for (int i = 0; i < argc; i++) {
		if (i) strncat(name, " ", sizeof name - strlen(name) - 1);
		strncat(name, argv[i], sizeof name - strlen(name) - 1);
	}
	return name;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "status";
	if (!strcmp(cmd, "status")) return status();
	if (!strcmp(cmd, "scan")) return scan();
	if (!strcmp(cmd, "list")) {
		char *r = ask("list\n");
		if (has_error(r)) return 1;
		int any = 0;
		for (char *l = strtok(r, "\n"); l; l = strtok(NULL, "\n")) {
			char hex[80], st[32], name[160];
			if (sscanf(l, "net %79s %31s", hex, st) != 2) continue;
			name_from_hex(name, sizeof name, hex);
			printf("%s%s\n", name, strcmp(st, "ok") ? "  (password seems wrong)" : "");
			any = 1;
		}
		if (!any) printf("No saved networks. Add one with: wifi add NAME\n");
		free(r);
		return 0;
	}
	if ((!strcmp(cmd, "add") || !strcmp(cmd, "forget")) && argc > 2) {
		char *name = join(argc - 2, argv + 2);
		size_t nl = strlen(name);
		if (nl > 32) { fprintf(stderr, "wifi: network names are at most 32 bytes\n"); return 1; }
		char hexname[65], line[256];
		tohex(hexname, name, nl);
		if (cmd[0] == 'f') {
			snprintf(line, sizeof line, "forget %s\n", hexname);
			char *r = ask(line);
			if (has_error(r)) return 1;
			printf("Forgot \"%s\".\n", name);
			return 0;
		}
		char pass[128], hexpass[129];
		if (read_password(pass, sizeof pass, name)) return 1;
		size_t pl = strlen(pass);
		if (pl < 8 || pl > 64) {
			explicit_bzero(pass, sizeof pass);
			fprintf(stderr, "wifi: Wi-Fi passwords are 8 to 63 characters\n");
			return 1;
		}
		tohex(hexpass, pass, pl);
		snprintf(line, sizeof line, "add %s %s\n", hexname, hexpass);
		explicit_bzero(pass, sizeof pass);
		explicit_bzero(hexpass, sizeof hexpass);
		char *r = ask(line);
		explicit_bzero(line, sizeof line);
		if (has_error(r)) return 1;
		printf("Saved \"%s\". Joining it when it's in range; check with: wifi status\n", name);
		return 0;
	}
	fprintf(stderr, "usage: wifi [status | scan | list | add NAME | forget NAME]\n");
	return 2;
}
