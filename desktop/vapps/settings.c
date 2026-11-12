/* vsettings: the Settings app (milestone 9b, maintainer 2026-11-08). Runs as root and is one of our own (trusted) apps.
 *
 *   Apps                 per app: internet allowed, may run in the background, trusted (the files in /etc/voidix that
 *                        vapp, vcomp and vshell read: network, background, trusted)
 *   Wi-Fi                the switch, flight mode, saved networks (forget), nearby networks (join with a password), over
 *                        vwifi's control socket and vpower
 *   Display and sound    brightness, volume, mute, microphone (vpower)
 *   Power and security   battery, Power Saver, lock / sleep / restart / power off, the idle lock and sleep times (vpower), and the disk
 *                        password (vdiskpw)
 *
 * For tests, VSETTINGS_ROOT puts the files, the app list and the sockets under another folder (see path()).
 */
#define _GNU_SOURCE
#include "vui.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static const char *root = "";
static char *path(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char *path(const char *fmt, ...)
{
	static char b[4][600];
	static int k;
	char *o = b[k++ & 3], t[500];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	snprintf(o, 600, "%s%s", root, t);
	return o;
}

static struct vwin *win;
static struct vui ui;

enum { PG_APPS, PG_WIFI, PG_DISPLAY, PG_POWER, PG_COUNT };
static const char *const page_name[PG_COUNT] = { "Apps", "Wi-Fi", "Display and sound", "Power and security" };
static const int page_icon[PG_COUNT] = { VK_ICON_APP, VK_ICON_WIFI, VK_ICON_BRIGHTNESS, VK_ICON_BATTERY };
static int page;
static int scroll_off[PG_COUNT], page_h[PG_COUNT];

/* ---- small file helpers ---------------------------------------------------------------------------------------------- */

static int write_atomic(const char *p, const char *text)
{
	char tmp[700];
	snprintf(tmp, sizeof tmp, "%s.new", p);
	FILE *f = fopen(tmp, "w");
	if (!f) return -1;
	fputs(text, f);
	if (fflush(f) || fsync(fileno(f))) { fclose(f); unlink(tmp); return -1; }
	if (fclose(f)) { unlink(tmp); return -1; }
	chmod(tmp, 0644);
	return rename(tmp, p);
}

static char *read_all(const char *p)
{
	FILE *f = fopen(p, "re");
	if (!f) return NULL;
	size_t cap = 4096, n = 0;
	char *b = malloc(cap);
	while (b) {
		size_t r = fread(b + n, 1, cap - n - 1, f);
		n += r;
		if (n + 1 < cap) break;
		char *nb = realloc(b, cap *= 2);
		if (!nb) { free(b); b = NULL; }
		else b = nb;
	}
	fclose(f);
	if (b) b[n] = 0;
	return b;
}

/* In a file of lines "ID WORD" (network): the last word for ID, or NULL. */
static int net_state(const char *id)         /* 1 allowed, 0 denied, -1 never asked */
{
	char *t = read_all(path("/etc/voidix/network"));
	int d = -1;
	if (!t) return -1;
	for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
		char a[64], b[16];
		if (sscanf(l, "%63s %15s", a, b) == 2 && !strcmp(a, id)) d = !strcmp(b, "allow");
	}
	free(t);
	return d;
}

static int net_set(const char *id, int allow)
{
	char *t = read_all(path("/etc/voidix/network"));
	size_t cap = (t ? strlen(t) : 0) + 128;
	char *o = calloc(1, cap);
	if (!o) { free(t); return -1; }
	if (t) {
		for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
			char a[64];
			if (sscanf(l, "%63s", a) == 1 && !strcmp(a, id)) continue;
			strcat(o, l);
			strcat(o, "\n");
		}
	}
	char add[160];
	snprintf(add, sizeof add, "%.63s %s\n", id, allow ? "allow" : "deny");
	strcat(o, add);
	mkdir(path("/etc/voidix"), 0755);
	int r = write_atomic(path("/etc/voidix/network"), o);
	free(t);
	free(o);
	return r;
}

/* A list of words (background, trusted): is ID in it? */
static int list_has(const char *file, const char *id)
{
	char *t = read_all(file);
	int yes = 0;
	if (!t) return 0;
	for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
		char *h = strchr(l, '#');
		if (h) *h = 0;
		char *save = NULL;
		for (char *w = strtok_r(l, " \t\r", &save); w; w = strtok_r(NULL, " \t\r", &save))
			if (!strcmp(w, id)) yes = 1;
	}
	free(t);
	return yes;
}

/* Put ID in the list or take it out, keeping comments and the other words. */
static int list_set(const char *file, const char *id, int on)
{
	char *t = read_all(file);
	size_t cap = (t ? strlen(t) : 0) + 128;
	char *o = calloc(1, cap);
	if (!o) { free(t); return -1; }
	if (t) {
		for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
			/* The words of the line, without its comment. (Whole lines, however long: until the review of 2026-11 a line
			   was cut at 600 characters here, which could have cut an app's name short in the list of trusted apps.) */
			char *h = strchr(l, '#');
			size_t cl = h ? (size_t)(h - l) : strlen(l);
			char *code = strndup(l, cl);
			if (!code) { free(t); free(o); return -1; }
			int found = 0;
			char *save = NULL;
			for (char *w = strtok_r(code, " \t\r", &save); w; w = strtok_r(NULL, " \t\r", &save)) if (!strcmp(w, id)) found = 1;
			if (!found) { strcat(o, l); strcat(o, "\n"); free(code); continue; }
			/* the line has ID in it: rewrite it without ID (and drop it if nothing is left) */
			memcpy(code, l, cl);
			code[cl] = 0;
			int wrote = 0;
			save = NULL;
			for (char *w = strtok_r(code, " \t\r", &save); w; w = strtok_r(NULL, " \t\r", &save))
				if (strcmp(w, id)) { if (wrote) strcat(o, " "); strcat(o, w); wrote = 1; }
			if (wrote) strcat(o, "\n");
			free(code);
		}
	}
	if (on) { strcat(o, id); strcat(o, "\n"); }
	int r = write_atomic(file, o);
	free(t);
	free(o);
	return r;
}

/* ---- apps -------------------------------------------------------------------------------------------------------------- */

#define MAX_APPS 64
struct app {
	char id[64], name[64], icon[128];
	int vk_icon;
	int pkg_trusted;                      /* trusted by a package (Voidix's own): cannot be changed here */
	int trusted, net, bg;                 /* what the settings files say: read when the list is loaded and after a change made
	                                         here, not for every picture (net: 1 allowed, 0 denied, -1 never asked) */
};
static struct app apps[MAX_APPS];
static int napps;
static char confirm_id[64];                /* the app whose "Trust" is being confirmed */
static char apps_note[160];

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static int pkg_trusted(const char *id)
{
	DIR *d = opendir(path("/usr/share/voidix/trusted.d"));
	int yes = 0;
	if (!d) return 0;
	struct dirent *e;
	while (!yes && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (list_has(path("/usr/share/voidix/trusted.d/%s", e->d_name), id)) yes = 1;
	}
	closedir(d);
	return yes;
}

static void load_states(void)
{
	for (int i = 0; i < napps; i++) {
		struct app *a = &apps[i];
		a->trusted = a->pkg_trusted || list_has(path("/etc/voidix/trusted"), a->id);
		a->net = net_state(a->id);
		a->bg = list_has(path("/etc/voidix/background"), a->id);
	}
}

static int by_name(const void *x, const void *y) { return strcasecmp(((const struct app *)x)->name, ((const struct app *)y)->name); }

static void load_apps(void)
{
	napps = 0;
	DIR *d = opendir(path("/usr/share/apps"));
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d)) && napps < MAX_APPS) {
		size_t n = strlen(e->d_name);
		if (n < 5 || strcmp(e->d_name + n - 4, ".app")) continue;
		FILE *f = fopen(path("/usr/share/apps/%s", e->d_name), "re");
		if (!f) continue;
		struct app *a = &apps[napps];
		memset(a, 0, sizeof *a);
		a->vk_icon = VK_ICON_NONE;
		snprintf(a->id, sizeof a->id, "%.*s", (int)n - 4, e->d_name);
		char line[600], command[300] = "";
		int lines = 0;
		while (fgets(line, sizeof line, f) && lines++ < 64) {
			char *hash = strchr(line, '#');
			if (hash && (hash == line || isspace((unsigned char)hash[-1]))) *hash = 0;
			char *eq = strchr(line, '=');
			if (!eq) continue;
			*eq = 0;
			trim(line);
			trim(eq + 1);
			if (!strcmp(line, "name")) snprintf(a->name, sizeof a->name, "%s", eq + 1);
			else if (!strcmp(line, "icon")) snprintf(a->icon, sizeof a->icon, "%s", eq + 1);
			else if (!strcmp(line, "command")) snprintf(command, sizeof command, "%s", eq + 1);
		}
		fclose(f);
		if (!command[0]) continue;
		if (!a->name[0]) {
			size_t il = strlen(a->id);
			if (il >= sizeof a->name) il = sizeof a->name - 1;
			memcpy(a->name, a->id, il);
			a->name[il] = 0;
		}
		if (!strncmp(a->icon, "vk:", 3)) a->vk_icon = vk_icon_by_name(a->icon + 3);
		a->pkg_trusted = pkg_trusted(a->id);
		napps++;
	}
	closedir(d);
	qsort(apps, (size_t)napps, sizeof apps[0], by_name);
	load_states();
}

/* ---- the power service (vpower) ---------------------------------------------------------------------------------------- */

static int power_fd = -1;
static char power_in[512];
static size_t power_inlen;
static int volume = 40, muted, bright = 0, bright_steps = 0, airplane, saver, mic, idle_lock = 0, idle_sleep = 0;
static char wifi_state[32] = "", wifi_ssid[96] = "";
static long long power_retry;

static int unix_connect(const char *p)
{
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	if (strlen(p) >= sizeof a.sun_path) { close(fd); return -1; }
	strcpy(a.sun_path, p);
	if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

static void power_send(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void power_send(const char *fmt, ...)
{
	if (power_fd < 0) return;
	char b[160];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b - 1, fmt, ap);
	va_end(ap);
	if (n <= 0) return;
	b[n++] = '\n';
	if (send(power_fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) { close(power_fd); power_fd = -1; }
}

static void power_line(char *line)
{
	int a, b;
	if (sscanf(line, "volume %d %d", &a, &b) == 2) { volume = a < 0 ? 0 : a > 100 ? 100 : a; muted = b != 0; }
	else if (sscanf(line, "brightness %d %d", &a, &b) == 2 && b > 0) { bright_steps = b; bright = a < 1 ? 1 : a > b ? b : a; }
	else if (sscanf(line, "airplane %d", &a) == 1) airplane = a != 0;
	else if (sscanf(line, "powersaver %d", &a) == 1) saver = a != 0;
	else if (sscanf(line, "mic %d", &a) == 1) mic = a != 0;
	else if (sscanf(line, "idle %d %d", &a, &b) == 2) { idle_lock = a; idle_sleep = b; }
	else if (!strncmp(line, "wifi ", 5)) {
		char st[32];
		if (sscanf(line + 5, "%31s", st) == 1) {
			const char *rest = line + 5 + strlen(st);
			while (*rest == ' ') rest++;
			snprintf(wifi_state, sizeof wifi_state, "%s", st);
			snprintf(wifi_ssid, sizeof wifi_ssid, "%s", strcmp(rest, "-") ? rest : "");
		}
	} else return;
	vwin_redraw(win);
}

static void power_read(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	ssize_t n = recv(fd, power_in + power_inlen, sizeof power_in - 1 - power_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { vwin_unwatch_fd(win, fd); close(fd); power_fd = -1; power_retry = vwin_now_ms() + 2000; vwin_wake_at(win, power_retry); return; }
	if (n < 0) return;
	power_inlen += (size_t)n;
	power_in[power_inlen] = 0;
	char *nl;
	while ((nl = memchr(power_in, '\n', power_inlen))) {
		*nl = 0;
		power_line(power_in);
		size_t used = (size_t)(nl - power_in) + 1;
		memmove(power_in, power_in + used, power_inlen - used);
		power_inlen -= used;
		power_in[power_inlen] = 0;
	}
	if (power_inlen >= sizeof power_in - 1) power_inlen = 0;
}

static void power_connect(void)
{
	if (power_fd >= 0) return;
	const char *p = getenv("VSETTINGS_POWER");
	power_fd = unix_connect(p ? p : path("/run/vpower/shell"));
	power_inlen = 0;
	if (power_fd >= 0) vwin_watch_fd(win, power_fd, power_read, NULL);
	else power_retry = vwin_now_ms() + 2000;
}

/* ---- Wi-Fi (vwifi's control socket) ------------------------------------------------------------------------------------- */

#define MAX_NETS 64
struct wnet { char ssid[40]; char hex[72]; int saved; int signal; int secure; int joinable; int bad; };
static struct wnet saved[MAX_NETS], nearby[MAX_NETS];
static int nsaved, nnearby;
static int wifi_fd = -1;
static char wifi_in[8192];
static size_t wifi_inlen;
static char wifi_cmds[8][700];
static int wifi_ncmds, wifi_busy;           /* a command is out and its answer (up to "end") has not come */
static char wifi_cur[16];                   /* its name */
static int scanning;
static char wifi_msg[200];
static char join_hex[72], join_name[40], join_pass[80];
static int joining;                         /* the password field for join_name is shown */
static struct wnet tmp_saved[MAX_NETS], tmp_nearby[MAX_NETS];
static int ntmp_saved, ntmp_nearby;
static long long wifi_retry;

static int unhex_text(const char *hex, char *out, size_t cap)
{
	size_t n = 0;
	for (size_t i = 0; hex[i] && hex[i + 1] && n + 1 < cap; i += 2) {
		unsigned v;
		if (sscanf(hex + i, "%2x", &v) != 1) break;
		out[n++] = isprint(v) || v >= 0x80 ? (char)v : '?';
	}
	out[n] = 0;
	return (int)n;
}

static void hex_text(const char *s, char *out)
{
	for (; *s; s++, out += 2) sprintf(out, "%02x", (unsigned char)*s);
	*out = 0;
}

static void wifi_pump(void)
{
	if (wifi_fd < 0 || wifi_busy || !wifi_ncmds) return;
	char *c = wifi_cmds[0];
	size_t n = strlen(c);
	c[n] = '\n';
	ssize_t r = send(wifi_fd, c, n + 1, MSG_NOSIGNAL);
	c[n] = 0;
	if (r < 0) return;
	snprintf(wifi_cur, sizeof wifi_cur, "%.15s", c);
	char *sp = strchr(wifi_cur, ' ');
	if (sp) *sp = 0;
	if (!strcmp(wifi_cur, "list")) ntmp_saved = 0;
	else if (!strcmp(wifi_cur, "scan")) ntmp_nearby = 0;
	wifi_busy = 1;
	memmove(wifi_cmds[0], wifi_cmds[1], sizeof wifi_cmds[0] * (size_t)(wifi_ncmds - 1));
	wifi_ncmds--;
}

static void wifi_cmd(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void wifi_cmd(const char *fmt, ...)
{
	if (wifi_ncmds >= 8) return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(wifi_cmds[wifi_ncmds], sizeof wifi_cmds[0], fmt, ap);
	va_end(ap);
	wifi_ncmds++;
	wifi_pump();
}

static void wifi_line(char *l)
{
	if (!strcmp(l, "changed")) { wifi_cmd("list"); return; }
	if (!strcmp(l, "end")) {
		if (!strcmp(wifi_cur, "list")) { memcpy(saved, tmp_saved, sizeof saved); nsaved = ntmp_saved; }
		else if (!strcmp(wifi_cur, "scan")) { memcpy(nearby, tmp_nearby, sizeof nearby); nnearby = ntmp_nearby; scanning = 0; }
		else if (!strcmp(wifi_cur, "add")) { wifi_cmd("list"); }
		else if (!strcmp(wifi_cur, "forget")) { wifi_cmd("list"); }
		wifi_busy = 0;
		wifi_cur[0] = 0;
		wifi_pump();
		vwin_redraw(win);
		return;
	}
	if (!strncmp(l, "net ", 4) && ntmp_saved < MAX_NETS) {
		char hex[72], st[32];
		if (sscanf(l + 4, "%71s %31s", hex, st) >= 1) {
			struct wnet *n = &tmp_saved[ntmp_saved++];
			memset(n, 0, sizeof *n);
			snprintf(n->hex, sizeof n->hex, "%s", hex);
			unhex_text(hex, n->ssid, sizeof n->ssid);
			n->saved = 1;
			n->bad = !strcmp(st, "wrong-password");
		}
	} else if (!strncmp(l, "bss ", 4) && ntmp_nearby < MAX_NETS) {
		char mac[24], sec[24], hex[72];
		unsigned freq;
		int sig, akm, sv;
		if (sscanf(l + 4, "%23s %u %d %23s %d %d %71s", mac, &freq, &sig, sec, &akm, &sv, hex) == 7 && strcmp(hex, "-")) {
			for (int i = 0; i < ntmp_nearby; i++) if (!strcmp(tmp_nearby[i].hex, hex)) return;   /* one entry per name */
			struct wnet *n = &tmp_nearby[ntmp_nearby++];
			memset(n, 0, sizeof *n);
			snprintf(n->hex, sizeof n->hex, "%s", hex);
			unhex_text(hex, n->ssid, sizeof n->ssid);
			n->signal = sig;
			n->secure = strcmp(sec, "open") != 0;
			n->joinable = akm;
			n->saved = sv;
		}
	} else if (!strncmp(l, "error ", 6)) {
		snprintf(wifi_msg, sizeof wifi_msg, "%.199s", l + 6);
		if (!strcmp(wifi_cur, "scan")) scanning = 0;
		vwin_redraw(win);
	}
}

static void wifi_read(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	ssize_t n = recv(fd, wifi_in + wifi_inlen, sizeof wifi_in - 1 - wifi_inlen, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		vwin_unwatch_fd(win, fd);
		close(fd);
		wifi_fd = -1; wifi_busy = 0; wifi_ncmds = 0; scanning = 0;
		wifi_retry = vwin_now_ms() + 2000;
		vwin_wake_at(win, wifi_retry);
		return;
	}
	if (n < 0) return;
	wifi_inlen += (size_t)n;
	wifi_in[wifi_inlen] = 0;
	char *nl;
	while ((nl = memchr(wifi_in, '\n', wifi_inlen))) {
		*nl = 0;
		wifi_line(wifi_in);
		size_t used = (size_t)(nl - wifi_in) + 1;
		memmove(wifi_in, wifi_in + used, wifi_inlen - used);
		wifi_inlen -= used;
		wifi_in[wifi_inlen] = 0;
	}
	if (wifi_inlen >= sizeof wifi_in - 1) wifi_inlen = 0;
}

static void wifi_connect(void)
{
	if (wifi_fd >= 0) return;
	const char *p = getenv("VSETTINGS_WIFI");
	wifi_fd = unix_connect(p ? p : path("/run/vwifi/control"));
	wifi_inlen = 0; wifi_busy = 0; wifi_ncmds = 0;
	if (wifi_fd < 0) { wifi_retry = vwin_now_ms() + 2000; return; }
	vwin_watch_fd(win, wifi_fd, wifi_read, NULL);
	wifi_cmd("watch");
	wifi_cmd("list");
}

static void wifi_scan_start(void)
{
	if (scanning || wifi_fd < 0) return;
	scanning = 1;
	ntmp_nearby = 0;
	wifi_msg[0] = 0;
	wifi_cmd("scan");
}

/* ---- the disk password (vdiskpw) ----------------------------------------------------------------------------------------- */

static char pw_old[100], pw_new[100], pw_new2[100];
static char pw_msg[200];
static int pw_ok;

/* The change runs in the background (the key derivation takes a few seconds): the window keeps drawing and answering. */
static pid_t pw_pid = -1;
static int pw_out = -1;
static char pw_res[300];
static size_t pw_reslen;

static void pw_finish(void)
{
	if (pw_out >= 0) { vwin_unwatch_fd(win, pw_out); close(pw_out); pw_out = -1; }
	int st = 0;
	if (pw_pid > 0) waitpid(pw_pid, &st, 0);
	pw_pid = -1;
	pw_res[pw_reslen] = 0;
	char *nl = strchr(pw_res, '\n');
	if (nl) *nl = 0;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
		snprintf(pw_msg, sizeof pw_msg, "The disk password was changed. Use the new one from the next start.");
		pw_ok = 1;
		memset(pw_old, 0, sizeof pw_old); memset(pw_new, 0, sizeof pw_new); memset(pw_new2, 0, sizeof pw_new2);
	} else {
		pw_ok = 0;
		snprintf(pw_msg, sizeof pw_msg, "%.199s", pw_res[0] ? pw_res : "The password was not changed.");
	}
	vwin_redraw(win);
}

static void pw_read(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	ssize_t r = read(fd, pw_res + pw_reslen, sizeof pw_res - 1 - pw_reslen);
	if (r > 0) { pw_reslen += (size_t)r; return; }
	if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
	pw_finish();                                       /* end of output: the program is done */
}

static void change_disk_password(void)
{
	pw_ok = 0;
	if (pw_pid > 0) return;                            /* one at a time */
	if (!pw_old[0]) { snprintf(pw_msg, sizeof pw_msg, "Type your current disk password."); return; }
	if (strlen(pw_new) < 8) { snprintf(pw_msg, sizeof pw_msg, "The new password must be at least 8 characters."); return; }
	if (strcmp(pw_new, pw_new2)) { snprintf(pw_msg, sizeof pw_msg, "The two new passwords are not the same."); return; }
	int in[2], out[2];
	if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC)) { snprintf(pw_msg, sizeof pw_msg, "Cannot start the password program."); return; }
	pid_t pid = fork();
	if (pid < 0) { close(in[0]); close(in[1]); close(out[0]); close(out[1]); snprintf(pw_msg, sizeof pw_msg, "Cannot start the password program."); return; }
	if (!pid) {
		dup2(in[0], 0); dup2(out[1], 1); dup2(out[1], 2);
		const char *prog = getenv("VSETTINGS_DISKPW");
		execl(prog ? prog : "/usr/bin/vdiskpw", "vdiskpw", (char *)NULL);
		_exit(127);
	}
	close(in[0]); close(out[1]);
	char msg[400];
	snprintf(msg, sizeof msg, "%s\n%s\n", pw_old, pw_new);
	ssize_t w = write(in[1], msg, strlen(msg));
	(void)w;
	close(in[1]);
	memset(msg, 0, sizeof msg);
	pw_pid = pid;
	pw_out = out[0];
	pw_reslen = 0;
	snprintf(pw_msg, sizeof pw_msg, "Changing the password... this takes a few seconds.");
	vwin_watch_fd(win, pw_out, pw_read, NULL);
	vwin_redraw(win);
}

/* ---- drawing ----------------------------------------------------------------------------------------------------------- */

#define SIDEBAR 220
#define PAD 32

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* A title and its small grey line. Returns the y below it. */
static int heading(int x, int y, int w, const char *title, const char *sub)
{
	vui_text(&ui, x, y, S(&ui, 36), title, S(&ui, 26), C_TEXT, VK_SEMIBOLD, w);
	y += S(&ui, 36);
	if (sub && sub[0]) {
		vui_text(&ui, x, y, S(&ui, 20), sub, S(&ui, 13), C_TEXT2, VK_REGULAR, w);
		y += S(&ui, 20);
	}
	return y + S(&ui, 16);
}

static int section(int x, int y, int w, const char *title)
{
	vui_text(&ui, x, y, S(&ui, 24), title, S(&ui, 12), C_TEXT2, VK_SEMIBOLD, w);
	return y + S(&ui, 28);
}

/* A card background of the given height. */
static void card(int x, int y, int w, int h) { vk_rrect(ui.cv, (float)VX(&ui, x), (float)VY(&ui, y), (float)w, (float)h, (float)S(&ui, 12), C_TILE); }

static void draw_apps(int x, int y, int w)
{
	y = heading(x, y, w, "Apps", "Internet, background and trust for each app. Changes to internet and trust apply the next time the app starts.");
	if (!napps) { vui_text(&ui, x, y, S(&ui, 24), "No apps found.", S(&ui, 14), C_TEXT2, VK_REGULAR, w); return; }
	int rowh = S(&ui, 64), colw = S(&ui, 120);
	int ic = x + w - 3 * colw;          /* internet column */
	card(x, y, w, napps * rowh + S(&ui, 40));
	int hy = y + S(&ui, 8);
	vui_text(&ui, x + S(&ui, 16), hy, S(&ui, 24), "App", S(&ui, 12), C_TEXT2, VK_SEMIBOLD, S(&ui, 200));
	const char *cols[3] = { "Internet", "Background", "Trusted" };
	for (int c = 0; c < 3; c++) {
		int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 12), cols[c]);
		vui_text(&ui, ic + c * colw + (colw - tw) / 2, hy, S(&ui, 24), cols[c], S(&ui, 12), C_TEXT2, VK_SEMIBOLD, colw);
	}
	y += S(&ui, 40);
	for (int i = 0; i < napps; i++) {
		struct app *a = &apps[i];
		int ry = y + i * rowh;
		if (i) vui_divider(&ui, x + S(&ui, 16), ry, w - S(&ui, 32));
		int isz = S(&ui, 32);
		if (a->vk_icon != VK_ICON_NONE) vk_icon(ui.cv, a->vk_icon, VX(&ui, x + S(&ui, 16)), VY(&ui, ry + (rowh - isz) / 2), isz, C_LIGHT);
		else {
			vk_rrect(ui.cv, (float)VX(&ui, x + S(&ui, 16)), (float)VY(&ui, ry + (rowh - isz) / 2), (float)isz, (float)isz, (float)S(&ui, 8), C_PANEL);
			char l[2] = { (char)toupper((unsigned char)a->name[0]), 0 };
			int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 16), l);
			vui_text(&ui, x + S(&ui, 16) + (isz - tw) / 2, ry + (rowh - isz) / 2, isz, l, S(&ui, 16), C_LIGHT, VK_SEMIBOLD, isz);
		}
		int tx = x + S(&ui, 16) + isz + S(&ui, 12), tmax = ic - tx - S(&ui, 8);
		int trusted = a->trusted;
		vui_text(&ui, tx, ry + S(&ui, 10), S(&ui, 24), a->name, S(&ui, 15), C_TEXT, VK_SEMIBOLD, tmax);
		vui_text(&ui, tx, ry + S(&ui, 32), S(&ui, 20), a->pkg_trusted ? "Voidix app" : trusted ? "Trusted: runs without the sandbox" : "Runs in the sandbox",
		         S(&ui, 12), C_TEXT2, VK_REGULAR, tmax);
		int ty = ry + (rowh - S(&ui, 24)) / 2;
		/* internet */
		if (trusted) {
			const char *t = "Always";
			int tw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 13), t);
			vui_text(&ui, ic + (colw - tw) / 2, ry, rowh, t, S(&ui, 13), C_TEXT2, VK_REGULAR, colw);
		} else {
			int ns = a->net;
			if (vui_toggle(&ui, ic + (colw - S(&ui, 44)) / 2, ty, ns == 1, 1)) {
				if (net_set(a->id, ns != 1)) snprintf(apps_note, sizeof apps_note, "Could not save the internet setting.");
				else snprintf(apps_note, sizeof apps_note, "%s: internet %s from its next start.", a->name, ns != 1 ? "allowed" : "not allowed");
				load_states();
			}
			if (ns < 0) {
				const char *t = "not asked yet";
				int tw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 11), t);
				vui_text(&ui, ic + (colw - tw) / 2, ty + S(&ui, 26), S(&ui, 14), t, S(&ui, 11), C_OFF, VK_REGULAR, colw);
			}
		}
		/* background */
		int bg = a->bg;
		if (vui_toggle(&ui, ic + colw + (colw - S(&ui, 44)) / 2, ty, bg, 1)) {
			if (list_set(path("/etc/voidix/background"), a->id, !bg)) snprintf(apps_note, sizeof apps_note, "Could not save the background setting.");
			else snprintf(apps_note, sizeof apps_note, "%s %s run in the background.", a->name, !bg ? "may" : "may not");
			load_states();
		}
		/* trusted */
		if (a->pkg_trusted) {
			vui_toggle(&ui, ic + 2 * colw + (colw - S(&ui, 44)) / 2, ty, 1, 0);
		} else if (vui_toggle(&ui, ic + 2 * colw + (colw - S(&ui, 44)) / 2, ty, trusted, 1)) {
			if (trusted) {
				if (list_set(path("/etc/voidix/trusted"), a->id, 0)) snprintf(apps_note, sizeof apps_note, "Could not save the trust setting.");
				else snprintf(apps_note, sizeof apps_note, "%s is sandboxed again from its next start.", a->name);
				load_states();
			} else { snprintf(confirm_id, sizeof confirm_id, "%.63s", a->id); scroll_off[PG_APPS] = 1 << 20; }
		}
	}
	y += napps * rowh + S(&ui, 16);
	if (confirm_id[0]) {
		const char *nm = confirm_id;
		for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, confirm_id)) nm = apps[i].name;
		char q[200];
		snprintf(q, sizeof q, "Trust %s?", nm);
		card(x, y, w, S(&ui, 104));
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 12), S(&ui, 24), q, S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 36), S(&ui, 20), "A trusted app has no sandbox: it can use the internet and all your files, but not other apps' private folders.", S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 32));
		if (vui_button(&ui, R(x + S(&ui, 16), y + S(&ui, 60), S(&ui, 100), S(&ui, 32)), "Cancel", 0, 1)) confirm_id[0] = 0;
		if (vui_button(&ui, R(x + S(&ui, 124), y + S(&ui, 60), S(&ui, 100), S(&ui, 32)), "Trust", 2, 1)) {
			if (list_set(path("/etc/voidix/trusted"), confirm_id, 1)) snprintf(apps_note, sizeof apps_note, "Could not save the trust setting.");
			else snprintf(apps_note, sizeof apps_note, "%s is trusted from its next start.", nm);
			confirm_id[0] = 0;
			load_states();
		}
		y += S(&ui, 120);
	}
	if (apps_note[0]) {
		vui_text(&ui, x, y, S(&ui, 24), apps_note, S(&ui, 13), C_LIGHT, VK_REGULAR, w);
		y += S(&ui, 32);
	}
	page_h[PG_APPS] = y + S(&ui, 24);
}

static int signal_bars(int dbm) { return dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1; }

static void draw_wifi(int x, int y, int w)
{
	y = heading(x, y, w, "Wi-Fi", NULL);
	int rowh = S(&ui, 56);
	/* switches */
	card(x, y, w, 2 * rowh);
	int off = !strcmp(wifi_state, "paused") && !airplane;
	int on = strcmp(wifi_state, "paused") != 0 && !airplane;
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 8), S(&ui, 24), "Wi-Fi", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	{
		char st[160];
		if (airplane) snprintf(st, sizeof st, "Off: flight mode is on");
		else if (!strcmp(wifi_state, "connected")) snprintf(st, sizeof st, "Connected to %s", wifi_ssid);
		else if (off) snprintf(st, sizeof st, "Off");
		else if (!wifi_state[0]) snprintf(st, sizeof st, "Waiting for the system");
		else snprintf(st, sizeof st, "%s", !strcmp(wifi_state, "scanning") ? "Looking for a network" : !strcmp(wifi_state, "connecting") ? "Connecting" : !strcmp(wifi_state, "waiting") ? "Waiting to try again" : "Not connected");
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 30), S(&ui, 20), st, S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 120));
	}
	if (vui_toggle(&ui, x + w - S(&ui, 60), y + (rowh - S(&ui, 24)) / 2, on, !airplane)) power_send("wifi %s", on ? "off" : "on");
	vui_divider(&ui, x + S(&ui, 16), y + rowh, w - S(&ui, 32));
	vui_text(&ui, x + S(&ui, 16), y + rowh + S(&ui, 8), S(&ui, 24), "Flight mode", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	vui_text(&ui, x + S(&ui, 16), y + rowh + S(&ui, 30), S(&ui, 20), "Switches Wi-Fi off", S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 120));
	if (vui_toggle(&ui, x + w - S(&ui, 60), y + rowh + (rowh - S(&ui, 24)) / 2, airplane, 1)) power_send("airplane %d", !airplane);
	y += 2 * rowh + S(&ui, 24);

	if (wifi_fd < 0) {
		vui_text(&ui, x, y, S(&ui, 24), on ? "The Wi-Fi program is not answering yet." : "Turn Wi-Fi on to see networks.", S(&ui, 13), C_TEXT2, VK_REGULAR, w);
		page_h[PG_WIFI] = y + S(&ui, 60);
		return;
	}
	/* saved */
	y = section(x, y, w, "SAVED NETWORKS");
	if (!nsaved) { vui_text(&ui, x, y, S(&ui, 24), "None yet. Pick a nearby network below.", S(&ui, 13), C_TEXT2, VK_REGULAR, w); y += S(&ui, 36); }
	else {
		card(x, y, w, nsaved * rowh);
		for (int i = 0; i < nsaved; i++) {
			int ry = y + i * rowh;
			if (i) vui_divider(&ui, x + S(&ui, 16), ry, w - S(&ui, 32));
			int cur = !strcmp(wifi_state, "connected") && !strcmp(wifi_ssid, saved[i].ssid);
			vui_text(&ui, x + S(&ui, 16), ry + S(&ui, 8), S(&ui, 24), saved[i].ssid, S(&ui, 15), C_TEXT, VK_SEMIBOLD, w - S(&ui, 200));
			vui_text(&ui, x + S(&ui, 16), ry + S(&ui, 30), S(&ui, 20), saved[i].bad ? "Wrong password" : cur ? "Connected" : "Saved", S(&ui, 12), saved[i].bad ? C_DANGER : cur ? C_LIGHT : C_TEXT2, VK_REGULAR, w - S(&ui, 200));
			if (vui_button(&ui, R(x + w - S(&ui, 100), ry + (rowh - S(&ui, 32)) / 2, S(&ui, 84), S(&ui, 32)), "Forget", 0, 1)) wifi_cmd("forget %s", saved[i].hex);
		}
		y += nsaved * rowh + S(&ui, 24);
	}
	/* nearby */
	y = section(x, y, w, "NEARBY NETWORKS");
	if (vui_button(&ui, R(x, y, S(&ui, 140), S(&ui, 34)), scanning ? "Looking..." : "Look again", 0, !scanning && !airplane && on)) wifi_scan_start();
	y += S(&ui, 46);
	if (wifi_msg[0]) { vui_text(&ui, x, y, S(&ui, 24), wifi_msg, S(&ui, 13), C_DANGER, VK_REGULAR, w); y += S(&ui, 32); }
	int shown = 0;
	for (int i = 0; i < nnearby; i++) if (!nearby[i].saved) shown++;
	if (shown) {
		int total = shown * rowh + (joining ? S(&ui, 76) : 0);
		card(x, y, w, total);
		int ry = y, first = 1;
		for (int i = 0; i < nnearby; i++) {
			struct wnet *n = &nearby[i];
			if (n->saved) continue;
			if (!first) vui_divider(&ui, x + S(&ui, 16), ry, w - S(&ui, 32));
			first = 0;
			int sel = joining && !strcmp(join_hex, n->hex);
			if (vui_row(&ui, R(x + S(&ui, 4), ry + S(&ui, 2), w - S(&ui, 8), rowh - S(&ui, 4)), sel, (float)S(&ui, 10)) && n->joinable) {
				if (n->secure) { joining = 1; snprintf(join_hex, sizeof join_hex, "%s", n->hex); snprintf(join_name, sizeof join_name, "%s", n->ssid); join_pass[0] = 0; vui_focus_next(&ui); }
			}
			vui_text(&ui, x + S(&ui, 16), ry + S(&ui, 8), S(&ui, 24), n->ssid, S(&ui, 15), C_TEXT, VK_SEMIBOLD, w - S(&ui, 160));
			char sub[80];
			snprintf(sub, sizeof sub, "%s%s", n->secure ? "Password protected" : "Open network", n->joinable ? "" : " (not supported)");
			vui_text(&ui, x + S(&ui, 16), ry + S(&ui, 30), S(&ui, 20), sub, S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 160));
			/* signal: four bars */
			int bars = signal_bars(n->signal);
			for (int b = 0; b < 4; b++) {
				int bh = S(&ui, 6 + 4 * b), bx = x + w - S(&ui, 52) + b * S(&ui, 8);
				vk_rrect(ui.cv, (float)VX(&ui, bx), (float)VY(&ui, ry + (rowh + S(&ui, 20)) / 2 - bh), (float)S(&ui, 5), (float)bh, 1.5f, b < bars ? C_TEXT : VK_RGB(0x3a3f4d));
			}
			ry += rowh;
			if (sel) {
				int fy = ry + S(&ui, 4);
				int r = vui_field(&ui, R(x + S(&ui, 16), fy + S(&ui, 8), w - S(&ui, 16 + 120 + 16 + 100), S(&ui, 40)), join_pass, sizeof join_pass, 1, "Password");
				int go = vui_button(&ui, R(x + w - S(&ui, 16 + 100 + 100 + 8), fy + S(&ui, 12), S(&ui, 100), S(&ui, 32)), "Cancel", 0, 1);
				int ok = vui_button(&ui, R(x + w - S(&ui, 16 + 100), fy + S(&ui, 12), S(&ui, 100), S(&ui, 32)), "Join", 1, strlen(join_pass) >= 8);
				if (go || r == -1) { joining = 0; join_pass[0] = 0; vui_focus(&ui, -1); }
				else if ((ok || r == 1) && strlen(join_pass) >= 8) {
					char ph[200];
					hex_text(join_pass, ph);
					wifi_cmd("add %s %s", join_hex, ph);
					memset(ph, 0, sizeof ph);
					memset(join_pass, 0, sizeof join_pass);
					joining = 0;
					vui_focus(&ui, -1);
					snprintf(wifi_msg, sizeof wifi_msg, "%s", "");
				}
				ry += S(&ui, 76) - S(&ui, 4);
			}
		}
		y += total + S(&ui, 16);
	} else if (!scanning) {
		vui_text(&ui, x, y, S(&ui, 24), nnearby ? "All the networks in range are saved." : "No scan yet, or nothing in range.", S(&ui, 13), C_TEXT2, VK_REGULAR, w);
		y += S(&ui, 36);
	}
	page_h[PG_WIFI] = y + S(&ui, 24);
}

static void draw_display(int x, int y, int w)
{
	y = heading(x, y, w, "Display and sound", NULL);
	int rowh = S(&ui, 72);
	card(x, y, w, 4 * rowh);
	/* brightness */
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 10), S(&ui, 24), "Brightness", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	if (bright_steps > 0) {
		int v = bright;
		if (vui_slider(&ui, R(x + S(&ui, 8), y + S(&ui, 34), w - S(&ui, 16), S(&ui, 28)), &v, bright_steps)) {
			if (v < 1) v = 1;
			bright = v;
			power_send("brightness %d", v);
		}
	} else vui_text(&ui, x + S(&ui, 16), y + S(&ui, 38), S(&ui, 20), "This screen's brightness cannot be changed.", S(&ui, 12), C_TEXT2, VK_REGULAR, w);
	vui_divider(&ui, x + S(&ui, 16), y + rowh, w - S(&ui, 32));
	/* volume */
	int vy = y + rowh;
	char vl[40];
	snprintf(vl, sizeof vl, "Volume  %d%%", muted ? 0 : volume);
	vui_text(&ui, x + S(&ui, 16), vy + S(&ui, 10), S(&ui, 24), vl, S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	{
		int v = volume;
		if (vui_slider(&ui, R(x + S(&ui, 8), vy + S(&ui, 34), w - S(&ui, 16), S(&ui, 28)), &v, 100)) { volume = v; muted = 0; power_send("volume %d", v); }
	}
	vui_divider(&ui, x + S(&ui, 16), y + 2 * rowh, w - S(&ui, 32));
	int my = y + 2 * rowh;
	vui_text(&ui, x + S(&ui, 16), my + S(&ui, 14), S(&ui, 24), "Mute", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	vui_text(&ui, x + S(&ui, 16), my + S(&ui, 38), S(&ui, 20), "Silences the speakers", S(&ui, 12), C_TEXT2, VK_REGULAR, w);
	if (vui_toggle(&ui, x + w - S(&ui, 60), my + (rowh - S(&ui, 24)) / 2, muted, 1)) { muted = !muted; power_send("mute %d", muted); }
	vui_divider(&ui, x + S(&ui, 16), y + 3 * rowh, w - S(&ui, 32));
	/* microphone (maintainer, 2026-11-09: switched on only by him, off at every start; only trusted apps can record, and a card says so) */
	int my2 = y + 3 * rowh;
	vui_text(&ui, x + S(&ui, 16), my2 + S(&ui, 14), S(&ui, 24), "Microphone", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	vui_text(&ui, x + S(&ui, 16), my2 + S(&ui, 38), S(&ui, 20), "Only apps you trust can record, and only while this is on. Off at every start.", S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 100));
	if (vui_toggle(&ui, x + w - S(&ui, 60), my2 + (rowh - S(&ui, 24)) / 2, mic, power_fd >= 0)) power_send("mic %d", !mic);
	page_h[PG_DISPLAY] = y + 4 * rowh + S(&ui, 24);
}

static int read_int(const char *p, int def)
{
	char *t = read_all(p);
	int v = def;
	if (t) { v = atoi(t); free(t); }
	return v;
}

static const int idle_choices[] = { 0, 60, 120, 300, 600, 900, 1800, 3600 };
static const char *const idle_names[] = { "Never", "1 min", "2 min", "5 min", "10 min", "15 min", "30 min", "1 hour" };

/* A row of chips: returns the choice clicked (index) or -1. */
static int chips(int x, int y, int w, int current)
{
	int n = (int)(sizeof idle_choices / sizeof idle_choices[0]), gap = S(&ui, 6), cw = (w - (n - 1) * gap) / n, hit = -1;
	for (int i = 0; i < n; i++) {
		struct vui_rect r = R(x + i * (cw + gap), y, cw, S(&ui, 32));
		int sel = idle_choices[i] == current;
		int clicked = 0;
		if (sel) vk_rrect(ui.cv, (float)VX(&ui, r.x), (float)VY(&ui, r.y), (float)r.w, (float)r.h, (float)S(&ui, 8), C_ACCENT);
		else clicked = vui_button(&ui, r, idle_names[i], 0, 1);
		if (sel) {
			int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 12), idle_names[i]);
			vui_text(&ui, r.x + (r.w - tw) / 2, r.y, r.h, idle_names[i], S(&ui, 12), C_TEXT, VK_SEMIBOLD, r.w);
		}
		if (clicked) hit = i;
	}
	return hit;
}

static void draw_power(int x, int y, int w)
{
	y = heading(x, y, w, "Power and security", NULL);
	int rowh = S(&ui, 72);
	/* battery */
	y = section(x, y, w, "BATTERY");
	card(x, y, w, rowh);
	static int cap = -1;                       /* read at most once a second, not for every picture */
	static char st[32];
	static long long read_at;
	long long now = vwin_now_ms();
	if (!read_at || now - read_at >= 1000) {
		int bat = 0;
		read_at = now;
		cap = read_int(path("/sys/class/power_supply/BAT0/capacity"), -1);
		if (cap < 0) { bat = 1; cap = read_int(path("/sys/class/power_supply/BAT1/capacity"), -1); }
		char *t = read_all(path("/sys/class/power_supply/BAT%d/status", bat));
		st[0] = 0;
		if (t) { t[strcspn(t, "\n")] = 0; snprintf(st, sizeof st, "%s", t); free(t); }
	}
	int found = cap >= 0;
	if (found) {
		char t[80];
		snprintf(t, sizeof t, "%d%%", cap);
		vk_battery(ui.cv, VX(&ui, x + S(&ui, 16)), VY(&ui, y + (rowh - S(&ui, 28)) / 2), S(&ui, 28), cap, C_TEXT);
		vui_text(&ui, x + S(&ui, 60), y + S(&ui, 12), S(&ui, 26), t, S(&ui, 18), C_TEXT, VK_SEMIBOLD, w);
		vui_text(&ui, x + S(&ui, 60), y + S(&ui, 38), S(&ui, 20), st, S(&ui, 12), C_TEXT2, VK_REGULAR, w);
	} else vui_text(&ui, x + S(&ui, 16), y, rowh, "No battery found.", S(&ui, 14), C_TEXT2, VK_REGULAR, w);
	y += rowh + S(&ui, 24);
	/* Power Saver (maintainer, 2026-11-09: switched on only here or in the quick panel; vpower remembers it) */
	y = section(x, y, w, "POWER SAVER");
	card(x, y, w, rowh);
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 12), S(&ui, 24), "Power Saver", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 38), S(&ui, 20), "Slower processor with no turbo boost, apps get half the processor, disk saves power.", S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 100));
	if (vui_toggle(&ui, x + w - S(&ui, 60), y + (rowh - S(&ui, 24)) / 2, saver, power_fd >= 0)) power_send("powersaver %d", !saver);
	y += rowh + S(&ui, 24);
	/* buttons */
	y = section(x, y, w, "THIS COMPUTER");
	int bw = (w - 3 * S(&ui, 10)) / 4;
	struct { const char *t; const char *cmd; int kind; } b[4] = { { "Lock", "lock", 0 }, { "Sleep", "sleep", 0 }, { "Restart", "reboot", 0 }, { "Power off", "poweroff", 2 } };
	for (int i = 0; i < 4; i++)
		if (vui_button(&ui, R(x + i * (bw + S(&ui, 10)), y, bw, S(&ui, 40)), b[i].t, b[i].kind, 1)) power_send("%s", b[i].cmd);
	y += S(&ui, 40) + S(&ui, 28);
	/* idle */
	y = section(x, y, w, "WHEN YOU ARE AWAY");
	card(x, y, w, 2 * S(&ui, 84));
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 10), S(&ui, 24), "Lock the screen after", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	int c = chips(x + S(&ui, 16), y + S(&ui, 38), w - S(&ui, 32), idle_lock);
	if (c >= 0) { idle_lock = idle_choices[c]; power_send("idle lock %d", idle_lock); }
	vui_divider(&ui, x + S(&ui, 16), y + S(&ui, 84), w - S(&ui, 32));
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 94), S(&ui, 24), "Go to sleep after", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
	c = chips(x + S(&ui, 16), y + S(&ui, 122), w - S(&ui, 32), idle_sleep);
	if (c >= 0) { idle_sleep = idle_choices[c]; power_send("idle sleep %d", idle_sleep); }
	y += 2 * S(&ui, 84) + S(&ui, 8);
	vui_text(&ui, x, y, S(&ui, 20), "Sleep waits while a sound is playing.", S(&ui, 12), C_TEXT2, VK_REGULAR, w);
	y += S(&ui, 40);
	/* disk password */
	y = section(x, y, w, "DISK PASSWORD");
	int ph = S(&ui, 232);
	card(x, y, w, ph);
	int fx = x + S(&ui, 16), fw = w - S(&ui, 32);
	vui_text(&ui, fx, y + S(&ui, 8), S(&ui, 24), "Change the password that unlocks the disk at start-up", S(&ui, 13), C_TEXT2, VK_REGULAR, fw);
	int r1 = vui_field(&ui, R(fx, y + S(&ui, 40), fw, S(&ui, 38)), pw_old, sizeof pw_old, 1, "Current password");
	int r2 = vui_field(&ui, R(fx, y + S(&ui, 84), fw, S(&ui, 38)), pw_new, sizeof pw_new, 1, "New password (8 or more characters)");
	int r3 = vui_field(&ui, R(fx, y + S(&ui, 128), fw, S(&ui, 38)), pw_new2, sizeof pw_new2, 1, "New password again");
	int go = vui_button(&ui, R(fx, y + S(&ui, 180), S(&ui, 180), S(&ui, 36)), "Change password", 1, pw_pid < 0);
	if (pw_msg[0]) vui_text(&ui, fx + S(&ui, 196), y + S(&ui, 180), S(&ui, 36), pw_msg, S(&ui, 12), pw_pid > 0 ? C_TEXT2 : pw_ok ? C_LIGHT : C_DANGER, VK_REGULAR, fw - S(&ui, 196));
	(void)r1; (void)r2;
	if ((go || r3 == 1) && pw_pid < 0) change_disk_password();
	y += ph + S(&ui, 24);
	page_h[PG_POWER] = y;
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	vui_begin(&ui, c);
	for (int i = 0; i < c->w * c->h; i++) c->pix[i] = C_BG;
	int sw = S(&ui, SIDEBAR);
	vk_rrect(c, 0, 0, (float)sw, (float)c->h, 0, C_PANEL);
	vk_rrect(c, (float)sw, 0, (float)S(&ui, 1), (float)c->h, 0, C_LINE);
	/* the sidebar */
	int y = S(&ui, 20);
	for (int i = 0; i < PG_COUNT; i++) {
		struct vui_rect r = R(S(&ui, 10), y, sw - S(&ui, 20), S(&ui, 44));
		if (vui_row(&ui, r, page == i, (float)S(&ui, 10))) {
			if (page != i) { page = i; confirm_id[0] = 0; vui_focus(&ui, -1); if (i == PG_WIFI && wifi_fd >= 0) { wifi_cmd("list"); } }
		}
		vk_icon(c, page_icon[i], r.x + S(&ui, 12), r.y + (r.h - S(&ui, 22)) / 2, S(&ui, 22), page == i ? C_LIGHT : C_TEXT2);
		vui_text(&ui, r.x + S(&ui, 46), r.y, r.h, page_name[i], S(&ui, 14), page == i ? C_TEXT : C_TEXT2, page == i ? VK_SEMIBOLD : VK_REGULAR, r.w - S(&ui, 52));
		y += S(&ui, 48);
	}
	/* the page, in a scroll area */
	struct vui_rect area = R(sw + S(&ui, 1), 0, c->w - sw - S(&ui, 1), c->h);
	vui_scroll_begin(&ui, area, page_h[page], &scroll_off[page]);
	int cx = area.x + S(&ui, PAD), cw = area.w - 2 * S(&ui, PAD);
	if (cw > S(&ui, 760)) cw = S(&ui, 760);
	int cy = S(&ui, PAD);
	switch (page) {
	case PG_APPS: draw_apps(cx, cy, cw); break;
	case PG_WIFI: draw_wifi(cx, cy, cw); break;
	case PG_DISPLAY: draw_display(cx, cy, cw); break;
	case PG_POWER: draw_power(cx, cy, cw); break;
	}
	vui_scroll_end(&ui);
	/* a thin scroll bar */
	if (page_h[page] > area.h) {
		int th = (int)((long long)area.h * area.h / page_h[page]), ty = (int)((long long)scroll_off[page] * area.h / page_h[page]);
		vk_rrect(c, (float)(area.x + area.w - S(&ui, 8)), (float)(ty + S(&ui, 2)), (float)S(&ui, 4), (float)(th - S(&ui, 4)), (float)S(&ui, 2), C_BORDER);
	}
	vui_end(&ui);
}

/* ---- window callbacks ------------------------------------------------------------------------------------------------- */

static void on_pointer(struct vwin *w, int what, int x, int y, int button) { (void)w; vui_pointer(&ui, what, x, y, button); }
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; vui_scroll(&ui, dy); }
static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	if (ui.focus < 0 && (mods & VW_CTRL) && code == KEY_W) { vwin_quit(win); return; }
	vui_key(&ui, code, ch, mods);
}
static void on_resized(struct vwin *w) { ui.s = w->scale; }
static long long quit_at;
static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(win); return; }
	if (power_fd < 0 && now >= power_retry) power_connect();
	if (wifi_fd < 0 && now >= wifi_retry) wifi_connect();
	long long next = quit_at;
	if (power_fd < 0 && (!next || power_retry < next)) next = power_retry;
	if (wifi_fd < 0 && (!next || wifi_retry < next)) next = wifi_retry;
	if (next) vwin_wake_at(win, next);
	vwin_redraw(win);
}
static void on_focus(struct vwin *w, int has) { (void)w; if (has) { load_apps(); ui.blink0 = vwin_now_ms(); } vwin_redraw(win); }

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (getenv("VSETTINGS_ROOT")) root = getenv("VSETTINGS_ROOT");
	int shot = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--page") && i + 1 < argc) page = atoi(argv[++i]) % PG_COUNT;
		else if (!strcmp(argv[i], "--secs") && i + 1 < argc) shot = atoi(argv[++i]);
	}
	win = vwin_create("Settings", "settings", 960, 640, 640, 420, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	load_apps();
	power_connect();
	wifi_connect();
	if (shot) { quit_at = vwin_now_ms() + shot * 1000L; vwin_wake_at(win, quit_at); }
	vwin_redraw(win);
	vwin_run(win);
	vwin_destroy(win);
	return 0;
}
