/* vsettings: the Settings app. Runs as root and is one of our own (trusted) apps.
 *
 *   Apps                 per app: internet allowed, may run in the background, trusted (the files in /etc/voidix that
 *                        vapp, vcomp and vshell read: network, background, trusted)
 *   Wi-Fi                the switch, flight mode, saved networks (forget), nearby networks (join with a password), over
 *                        vwifi's control socket and vpower
 *   Display and sound    brightness, when the screen dims (2026-12-11), volume, mute, microphone (vpower)
 *   Personalisation      (2026-11-22) the pill or a bar at the bottom, the apps centred or on the left, the size, how solid the
 *                        background is, and the wallpaper: built-in ones or one of the user's pictures (LOOK_DIR, vcomp/look.h)
 *   Power and security   battery, Power Saver, lock / sleep / restart / power off, the idle lock and sleep times (vpower), and the disk
 *                        password (vdiskpw)
 *   About                (2026-11-24) which kit the running system came from, the kernel, voidix-core and voidix-desktop, and
 *                        each service with the version of its package and whether it runs (see draw_about)
 *
 * For tests, VSETTINGS_ROOT puts the files, the app list and the sockets under another folder (see path()).
 */
#define _GNU_SOURCE
#include "vui.h"
#include "draw.h"
#include "look.h"
#include <ctype.h>
#include <grp.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/utsname.h>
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

enum { PG_APPS, PG_WIFI, PG_DISPLAY, PG_POWER, PG_LOOK, PG_ABOUT, PG_UPDATES, PG_COUNT };
/* Retain the page numbers used by --page and by the underlying settings handlers. */
struct destination { int page, tab, icon; const char *group, *name; };
static const struct destination sidebar[] = {
	{ PG_DISPLAY, 0, VK_ICON_BRIGHTNESS, "Device", "Display and sound" },
	{ PG_WIFI,    0, VK_ICON_WIFI,       "Device", "Wi-Fi" },
	{ PG_POWER,   0, VK_ICON_BATTERY,    "Device", "Power" },
	{ PG_LOOK,    0, VK_ICON_BAR,        "Personalisation", "Desktop bar" },
	{ PG_LOOK,    1, VK_ICON_COLOURS,    "Personalisation", "Colours" },
	{ PG_LOOK,    2, VK_ICON_WINDOWS,    "Personalisation", "Windows" },
	{ PG_LOOK,    3, VK_ICON_IMAGE,      "Personalisation", "Wallpaper" },
	{ PG_APPS,    0, VK_ICON_APP,        "System", "Apps" },
	{ PG_POWER,   1, VK_ICON_LOCK,       "System", "Security" },
	{ PG_UPDATES, 0, VK_ICON_DOWNLOAD,   "System", "Updates" },
	{ PG_ABOUT,   0, VK_ICON_INFO,       "System", "About" },
};
#define DEST_COUNT ((int)(sizeof sidebar / sizeof *sidebar))
static int destination(int pg, int tab)
{
	for (int i = 0; i < DEST_COUNT; i++)
		if (sidebar[i].page == pg && sidebar[i].tab == tab) return i;
	return 0;
}
static int page = PG_DISPLAY, side_off, reveal = 1;
static int task[PG_COUNT];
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

/* What the text of the network file (lines "ID WORD") says of ID, its last line for it: 1 allowed, 2 local only (2026-11-27), 0 denied,
   -1 never asked. */
static int net_in(const char *text, const char *id)
{
	size_t n = strlen(id);
	int d = -1;
	for (const char *l = text; l && *l; l = strchr(l, '\n'), l = l ? l + 1 : NULL) {
		const char *w = l + strspn(l, " \t"), *v = w + strcspn(w, " \t\r\n");
		if ((size_t)(v - w) != n || memcmp(w, id, n)) continue;
		v += strspn(v, " \t");
		size_t m = strcspn(v, " \t\r\n");
		if (m) d = m == 5 && !memcmp(v, "allow", 5) ? 1 : m == 5 && !memcmp(v, "local", 5) ? 2 : 0;
	}
	return d;
}

static const char *net_word(int v) { return v == 1 ? "allowed" : v == 2 ? "local only" : "not allowed"; }

static int net_set(const char *id, int allow)                 /* allow: 1 allow, 2 local, 0 deny */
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
	snprintf(add, sizeof add, "%.63s %s\n", id, allow == 1 ? "allow" : allow == 2 ? "local" : "deny");
	strcat(o, add);
	mkdir(path("/etc/voidix"), 0755);
	int r = write_atomic(path("/etc/voidix/network"), o);
	free(t);
	free(o);
	return r;
}

/* The text of a list of words (background, trusted; # begins a comment): is ID in it? */
static int list_in(const char *text, const char *id)
{
	size_t n = strlen(id);
	for (const char *w = text; w && *w; w += strspn(w, " \t\r\n")) {
		size_t l = strcspn(w, " \t\r\n#");
		if (l && l == n && !memcmp(w, id, n)) return 1;
		w += l;
		if (*w == '#') w += strcspn(w, "\n");
	}
	return 0;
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

struct app {
	char id[64], name[64], icon[128];
	int vk_icon;
	int pkg_trusted;                      /* trusted by a package (Voidix's own): cannot be changed here */
	int trusted, net, bg;                 /* what the settings files say: read when the list is loaded and after a change made
	                                         here, not for every picture (net: 1 allowed, 0 denied, -1 never asked) */
};
/* The app icons that are files (Chromium's, Homelab's), at the size they are shown: read once each. */
static struct app_pic { char path[128]; int px; struct vk_image *im; } *app_pics;
static int napp_pics, app_pics_cap;

static const struct vk_image *app_picture(const char *file, int px)
{
	for (int i = 0; i < napp_pics; i++) if (app_pics[i].px == px && !strcmp(app_pics[i].path, file)) return app_pics[i].im;
	struct app_pic *g = vk_grow(app_pics, &app_pics_cap, napp_pics + 1, sizeof *app_pics);
	if (!g) return NULL;
	app_pics = g;
	struct app_pic *p = &app_pics[napp_pics++];
	snprintf(p->path, sizeof p->path, "%s", file);
	p->px = px;
	char err[128];
	struct vk_image *im = vk_png_load(path("%s", file), err, sizeof err);
	p->im = im ? vk_image_scaled(im, px, px) : NULL;     /* (NULL is kept too: the letter is drawn, the file not tried again) */
	vk_image_free(im);
	return p->im;
}

static struct app *apps;                  /* every app file, by name (grows as needed; before 2026-12-06 64, the rest not shown) */
static int napps, apps_cap;
static char confirm_id[64];                /* the app whose "Trust" is being confirmed */
static char netask_id[64];                 /* the open app whose internet was just changed: "End now" or "Next start" */
static int netask_allow;

/* Is the app running? (its control group, made by vapp, has processes). The network is fixed when an app starts, so a
   changed internet setting reaches a running app only when it is ended and started again. */
static int app_running(const char *id)
{
	char *t = path("/sys/fs/cgroup/apps/%.63s/cgroup.procs", id);
	FILE *f = fopen(t, "re");
	if (!f) return 0;
	int c = fgetc(f);
	fclose(f);
	return c != EOF;
}

static int app_end(const char *id)
{
	int fd = open(path("/sys/fs/cgroup/apps/%.63s/cgroup.kill", id), O_WRONLY | O_CLOEXEC);
	int ok = fd >= 0 && write(fd, "1", 1) == 1;
	if (fd >= 0) close(fd);
	return ok;
}
static char apps_note[160];

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

/* The files are read when the Apps page is shown for the first time, again after the window got the focus, and after a change made here;
   each once for all apps. */
static int apps_known;

static void load_states(void)
{
	char *trusted = read_all(path("/etc/voidix/trusted")), *net = read_all(path("/etc/voidix/network")), *bg = read_all(path("/etc/voidix/background"));
	for (int i = 0; i < napps; i++) {
		struct app *a = &apps[i];
		a->trusted = a->pkg_trusted || list_in(trusted, a->id);
		a->net = net_in(net, a->id);
		a->bg = list_in(bg, a->id);
	}
	free(trusted); free(net); free(bg);
}

/* The apps trusted by a package. */
static void load_pkg_trusted(void)
{
	DIR *d = opendir(path("/usr/share/voidix/trusted.d"));
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char *t = e->d_name[0] == '.' ? NULL : read_all(path("/usr/share/voidix/trusted.d/%s", e->d_name));
		for (int i = 0; t && i < napps; i++) if (list_in(t, apps[i].id)) apps[i].pkg_trusted = 1;
		free(t);
	}
	if (d) closedir(d);
}

static int by_name(const void *x, const void *y) { return strcasecmp(((const struct app *)x)->name, ((const struct app *)y)->name); }

static void load_apps_in(const char *dir)
{
	int before = napps;                                /* what the packages have counts, not a second one of that name */
	DIR *d = opendir(path("%s", dir));
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		size_t n = strlen(e->d_name);
		if (n < 5 || strcmp(e->d_name + n - 4, ".app")) continue;
		struct app *g = vk_grow(apps, &apps_cap, napps + 1, sizeof *apps);
		if (!g) break;
		apps = g;
		FILE *f = fopen(path("%s/%s", dir, e->d_name), "re");
		if (!f) continue;
		struct app *a = &apps[napps];
		memset(a, 0, sizeof *a);
		a->vk_icon = VK_ICON_NONE;
		snprintf(a->id, sizeof a->id, "%.*s", (int)n - 4, e->d_name);
		int have = 0;
		for (int i = 0; i < before && !have; i++) have = !strcmp(apps[i].id, a->id);
		if (have) { fclose(f); continue; }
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
		napps++;
	}
	closedir(d);
}

static void load_apps(void)
{
	apps_known = 1;
	napps = 0;
	load_apps_in("/usr/share/apps");
	load_apps_in("/var/apps");                         /* what the Apps app installed (2026-12-24) */
	if (napps > 1) qsort(apps, (size_t)napps, sizeof apps[0], by_name);
	load_pkg_trusted();
	load_states();
}

/* ---- the power service (vpower) ---------------------------------------------------------------------------------------- */

static int power_fd = -1;
static char power_in[512];
static size_t power_inlen;
static int volume = 40, muted, bright = 0, bright_steps = 0, airplane, saver, mic, idle_lock = 0, idle_sleep = 0, idle_dim = 120;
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

/* The power service is gone: what needs it turns grey now, and it is looked for again in 2 seconds. */
static void power_lost(void)
{
	vwin_unwatch_fd(win, power_fd);
	close(power_fd);
	power_fd = -1;
	power_retry = vwin_now_ms() + 2000;
	vwin_wake_sooner(win, power_retry);
	vwin_redraw(win);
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
	if (send(power_fd, b, (size_t)n, MSG_NOSIGNAL | MSG_DONTWAIT) < 0 && errno != EAGAIN) power_lost();
}

static void power_line(char *line)
{
	int a, b, c = -1;
	if (sscanf(line, "volume %d %d", &a, &b) == 2) { volume = a < 0 ? 0 : a > 100 ? 100 : a; muted = b != 0; }
	else if (sscanf(line, "brightness %d %d", &a, &b) == 2 && b > 0) { bright_steps = b; bright = a < 1 ? 1 : a > b ? b : a; }
	else if (sscanf(line, "airplane %d", &a) == 1) airplane = a != 0;
	else if (sscanf(line, "powersaver %d", &a) == 1) saver = a != 0;
	else if (sscanf(line, "mic %d", &a) == 1) mic = a != 0;
	else if (sscanf(line, "idle %d %d %d", &a, &b, &c) >= 2) { idle_lock = a; idle_sleep = b; if (c >= 0) idle_dim = c; }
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
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { power_lost(); return; }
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

struct wnet { char ssid[40]; char hex[72]; int saved; int signal; int secure; int joinable; int bad; };
/* The saved and the nearby networks. Each answer is gathered in tmp_*; at its "end" the two lists swap. They grow as needed
   (before 2026-12-06, 64 each: more were not shown). */
static struct wnet *saved, *nearby, *tmp_saved, *tmp_nearby;
static int nsaved, nnearby, ntmp_saved, ntmp_nearby, saved_cap, nearby_cap, tmp_saved_cap, tmp_nearby_cap;
static int wifi_fd = -1;
static char *wifi_part;                     /* the start of a line whose end has not come yet (malloc'd; usually none) */
static size_t wifi_partlen;
static char *wifi_cmds[8];                  /* waiting to be sent, malloc'd (wiped when sent: "add" carries the password) */
static int wifi_ncmds, wifi_busy;           /* a command is out and its answer (up to "end") has not come */
static char wifi_cur[16];                   /* its name */
static int scanning;
static char wifi_msg[200];
static char join_hex[72], join_name[40], join_pass[80];
static int joining;                         /* the password field for join_name is shown */
static long long wifi_retry;

static void wifi_drop(char *c) { if (c) { explicit_bzero(c, strlen(c)); free(c); } }

static void wifi_reset(void)                /* the connection is new or gone: nothing waits, nothing is half read */
{
	for (int i = 0; i < wifi_ncmds; i++) wifi_drop(wifi_cmds[i]);
	wifi_ncmds = 0; wifi_busy = 0;
	free(wifi_part); wifi_part = NULL; wifi_partlen = 0;
}

static void swap_nets(struct wnet **a, int *acap, struct wnet **b, int *bcap)
{
	struct wnet *t = *a; *a = *b; *b = t;
	int c = *acap; *acap = *bcap; *bcap = c;
}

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
	wifi_drop(c);
	memmove(wifi_cmds, wifi_cmds + 1, sizeof wifi_cmds[0] * (size_t)(wifi_ncmds - 1));
	wifi_ncmds--;
}

static void wifi_cmd(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void wifi_cmd(const char *fmt, ...)
{
	if (wifi_ncmds >= 8) return;
	va_list ap;
	va_start(ap, fmt);
	char *c = NULL;
	int r = vasprintf(&c, fmt, ap);
	va_end(ap);
	if (r < 0) return;
	wifi_cmds[wifi_ncmds++] = c;
	wifi_pump();
}

static void wifi_line(char *l)
{
	if (!strcmp(l, "changed")) { wifi_cmd("list"); return; }
	if (!strcmp(l, "end")) {
		if (!strcmp(wifi_cur, "list")) { swap_nets(&saved, &saved_cap, &tmp_saved, &tmp_saved_cap); nsaved = ntmp_saved; }
		else if (!strcmp(wifi_cur, "scan")) { swap_nets(&nearby, &nearby_cap, &tmp_nearby, &tmp_nearby_cap); nnearby = ntmp_nearby; scanning = 0; }
		else if (!strcmp(wifi_cur, "add")) { wifi_cmd("list"); }
		else if (!strcmp(wifi_cur, "forget")) { wifi_cmd("list"); }
		wifi_busy = 0;
		wifi_cur[0] = 0;
		wifi_pump();
		vwin_redraw(win);
		return;
	}
	if (!strncmp(l, "net ", 4)) {
		char hex[72], st[32] = "";
		struct wnet *g;
		if (sscanf(l + 4, "%71s %31s", hex, st) >= 1 && (g = vk_grow(tmp_saved, &tmp_saved_cap, ntmp_saved + 1, sizeof *g))) {
			tmp_saved = g;
			struct wnet *n = &tmp_saved[ntmp_saved++];
			memset(n, 0, sizeof *n);
			snprintf(n->hex, sizeof n->hex, "%s", hex);
			unhex_text(hex, n->ssid, sizeof n->ssid);
			n->saved = 1;
			n->bad = !strcmp(st, "wrong-password");
		}
	} else if (!strncmp(l, "bss ", 4)) {
		char mac[24], sec[24], hex[72];
		unsigned freq;
		int sig, akm, sv;
		if (sscanf(l + 4, "%23s %u %d %23s %d %d %71s", mac, &freq, &sig, sec, &akm, &sv, hex) == 7 && strcmp(hex, "-")) {
			for (int i = 0; i < ntmp_nearby; i++) if (!strcmp(tmp_nearby[i].hex, hex)) return;   /* one entry per name */
			struct wnet *g = vk_grow(tmp_nearby, &tmp_nearby_cap, ntmp_nearby + 1, sizeof *g);
			if (!g) return;
			tmp_nearby = g;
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
	char buf[4096];                             /* (on the stack: nothing is kept between reads but an unfinished line) */
	ssize_t n = recv(fd, buf, sizeof buf, MSG_DONTWAIT);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
		vwin_unwatch_fd(win, fd);
		close(fd);
		wifi_fd = -1; scanning = 0;
		wifi_reset();
		wifi_retry = vwin_now_ms() + 2000;
		vwin_wake_at(win, wifi_retry);
		return;
	}
	if (n < 0) return;
	char *data = buf, *joined = NULL;
	size_t len = (size_t)n;
	if (wifi_partlen) {                         /* the rest of the line the last read ended in */
		joined = malloc(wifi_partlen + len);
		if (joined) {
			memcpy(joined, wifi_part, wifi_partlen);
			memcpy(joined + wifi_partlen, buf, len);
			data = joined;
			len += wifi_partlen;
		}
		free(wifi_part); wifi_part = NULL; wifi_partlen = 0;
	}
	size_t start = 0;
	char *nl;
	while ((nl = memchr(data + start, '\n', len - start))) {
		*nl = 0;
		wifi_line(data + start);
		start = (size_t)(nl - data) + 1;
	}
	if (start < len && len - start < 8192 && (wifi_part = malloc(len - start))) {   /* (a longer line is dropped, as before) */
		wifi_partlen = len - start;
		memcpy(wifi_part, data + start, wifi_partlen);
	}
	free(joined);
}

static void wifi_connect(void)
{
	if (wifi_fd >= 0) return;
	const char *p = getenv("VSETTINGS_WIFI");
	wifi_fd = unix_connect(p ? p : path("/run/vwifi/control"));
	wifi_reset();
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

#define PAD LOOK_MARGIN

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* Targets report their actual content position, including expanded colour editors. */
static const char *target;
static int jumping, target_top, target_x;
static void mark_setting(const char *label, int y)
{
	if (!target || strcmp(target, label)) return;
	if (jumping) target_top = y;
	vk_rrect(ui.cv, VX(&ui, target_x), VY(&ui,y+S(&ui,8)), S(&ui,3), S(&ui,28), S(&ui,1), C_LIGHT);
}

/* The page's name: at the same place on every page, and it stays there while the page scrolls. */
#define PAGE_Y (LOOK_TOP + 14)
#define PAGE_TOP (PAGE_Y + 46)
static void page_title(int x, int w, const char *title)
{
	vui_text(&ui, x, S(&ui, PAGE_Y), S(&ui, 36), title, S(&ui, 26), C_TEXT, VK_SEMIBOLD, w);
}

static int section(int x, int y, int w, const char *title)
{
	mark_setting(title, y);
	vui_section(&ui, x, y, w, title);
	return y + S(&ui, VUI_SECTION);
}

/* A card background of the given height. */
static void card(int x, int y, int w, int h) { vui_card(&ui, R(x, y, w, h)); }

static void draw_apps(int x, int y, int w)
{
	if (!apps_known) load_apps();
	vui_text(&ui, x, y, S(&ui, 20), "Local means home network only. Applies next launch.", S(&ui, 13), C_TEXT2, VK_REGULAR, w);
	y += S(&ui, 34);
	mark_setting("App permissions", y);
	if (!napps) { vui_text(&ui, x, y, S(&ui, 24), "No apps found.", S(&ui, 14), C_TEXT2, VK_REGULAR, w); return; }
	int compact = w < S(&ui,620);
	int rowh = S(&ui,compact ? 144 : 64), netw = S(&ui,190);
	int colw = compact ? (w - netw)/2 : S(&ui,120);
	int ic = x + w - 2 * colw - netw;   /* internet column (wider since 2026-11-27: On / Local / Off) */
	card(x, y, w, napps * rowh + (compact ? 0 : S(&ui,40)));
	int hy = y + S(&ui, 8);
	if (!compact) vui_text(&ui, x + S(&ui, 16), hy, S(&ui, 24), "App", S(&ui, 12), C_TEXT2, VK_SEMIBOLD, S(&ui, 200));
	const char *cols[3] = { "Internet", "Background", "Trusted" };
	if (!compact) y += S(&ui,40);
	for (int i = 0; i < napps; i++) {
		struct app *a = &apps[i];
		int ry = y + i * rowh;
		if (i) vui_divider(&ui, x + S(&ui, 16), ry, w - S(&ui, 32));
		if (compact) hy = ry + S(&ui,55);
		if (compact || i == 0) {
			for (int c = 0; c < 3; c++) {
				int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 12), cols[c]);
				int cx = c ? ic + netw + (c - 1) * colw : ic, cw = c ? colw : netw;
				vui_text(&ui, cx + (cw - tw) / 2, hy, S(&ui, 24), cols[c], S(&ui, 12), C_TEXT2, VK_SEMIBOLD, cw);
			}
		}
		int isz = S(&ui, 32);
		const struct vk_image *pic = a->vk_icon == VK_ICON_NONE && a->icon[0] ? app_picture(a->icon, isz) : NULL;
		if (a->vk_icon != VK_ICON_NONE) vk_icon(ui.cv, a->vk_icon, VX(&ui, x + S(&ui, 16)), VY(&ui, ry + S(&ui,16)), isz, C_LIGHT);
		else if (pic) vk_image_draw(ui.cv, pic, VX(&ui, x + S(&ui, 16)), VY(&ui, ry + S(&ui, 16)));
		else {
			vk_rrect(ui.cv, (float)VX(&ui, x + S(&ui, 16)), (float)VY(&ui, ry + S(&ui,16)), (float)isz, (float)isz, (float)S(&ui, 8), C_PANEL);
			char l[2] = { (char)toupper((unsigned char)a->name[0]), 0 };
			int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 16), l);
			vui_text(&ui, x + S(&ui, 16) + (isz - tw) / 2, ry + S(&ui,16), isz, l, S(&ui, 16), C_LIGHT, VK_SEMIBOLD, isz);
		}
		int tx = x + S(&ui, 16) + isz + S(&ui, 12), tmax = (compact ? x + w : ic) - tx - S(&ui, 8);
		int trusted = a->trusted;
		vui_text(&ui, tx, ry + S(&ui, 10), S(&ui, 24), a->name, S(&ui, 15), C_TEXT, VK_SEMIBOLD, tmax);
		vui_text(&ui, tx, ry + S(&ui, 32), S(&ui, 20), a->pkg_trusted ? "Voidix app" : trusted ? "Trusted: runs without the sandbox" : "Runs in the sandbox",
		         S(&ui, 12), C_TEXT2, VK_REGULAR, tmax);
		int controls = ry + (compact ? S(&ui,80) : 0);
		int ty = controls + S(&ui,20);
		/* internet */
		if (a->pkg_trusted) {
			const char *t = "Always";
			int tw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 13), t);
			vui_text(&ui, ic + (netw - tw) / 2, controls, S(&ui,64), t, S(&ui, 13), C_TEXT2, VK_REGULAR, netw);
		} else {
			int ns = a->net, allow = -1;
			if (trusted) {                              /* a trusted app has the internet unless it was switched off; no "local" */
				int on = ns != 0;
				if (vui_toggle(&ui, ic + (netw - S(&ui, 44)) / 2, ty, on, 1)) allow = !on;
			} else {                                    /* the sandbox: On / Local only / Off */
				static const char *const lab[3] = { "On", "Local", "Off" };
				static const int val[3] = { 1, 2, 0 };
				int sel = ns == 1 ? 0 : ns == 2 ? 1 : ns == 0 ? 2 : -1;
				int pw = S(&ui, 168), ph = S(&ui, 28);
				int k = vui_choice(&ui, R(ic + (netw - pw) / 2, controls + (S(&ui,64) - ph) / 2, pw, ph), lab, 3, sel, 1, C_TILE);
				if (k >= 0 && k != sel) allow = val[k];
			}
			if (allow >= 0) {
				if (net_set(a->id, allow)) snprintf(apps_note, sizeof apps_note, "Could not save the internet setting.");
				else if (app_running(a->id)) {
					apps_note[0] = 0;
					snprintf(netask_id, sizeof netask_id, "%.63s", a->id);
					netask_allow = allow;
					scroll_off[PG_APPS] = 1 << 20;
				} else snprintf(apps_note, sizeof apps_note, "%s: internet %s from its next start.", a->name, net_word(allow));
				load_states();
			}
			if (ns < 0) {
				const char *t = "not asked yet";
				int tw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 11), t);
				int ny = trusted ? ty + S(&ui, 26) : ry + rowh - S(&ui, 16);
				vui_text(&ui, ic + (netw - tw) / 2, ny, S(&ui, 14), t, S(&ui, 11), C_OFF, VK_REGULAR, netw);
			}
		}
		/* background */
		int bg = a->bg;
		if (vui_toggle(&ui, ic + netw + (colw - S(&ui, 44)) / 2, ty, bg, 1)) {
			if (list_set(path("/etc/voidix/background"), a->id, !bg)) snprintf(apps_note, sizeof apps_note, "Could not save the background setting.");
			else snprintf(apps_note, sizeof apps_note, "%s %s run in the background.", a->name, !bg ? "may" : "may not");
			load_states();
		}
		/* trusted */
		if (a->pkg_trusted) {
			vui_toggle(&ui, ic + netw + colw + (colw - S(&ui, 44)) / 2, ty, 1, 0);
		} else if (vui_toggle(&ui, ic + netw + colw + (colw - S(&ui, 44)) / 2, ty, trusted, 1)) {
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
	if (netask_id[0]) {
		const char *nm = netask_id;
		for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, netask_id)) nm = apps[i].name;
		char q[200];
		snprintf(q, sizeof q, "%s is open", nm);
		card(x, y, w, S(&ui, 126));
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 12), S(&ui, 24), q, S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
		char m[260];
		snprintf(m, sizeof m, "Its internet is now %s, from its next start.", net_word(netask_allow));
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 36), S(&ui, 20), m, S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 32));
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 56), S(&ui, 20), "Ending the app now will discard unsaved work.", S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 32));
		if (vui_button(&ui, R(x + S(&ui, 16), y + S(&ui, 84), S(&ui, 110), S(&ui, 32)), "Next start", 0, 1)) { snprintf(apps_note, sizeof apps_note, "%s: internet %s from its next start.", nm, net_word(netask_allow)); netask_id[0] = 0; }
		if (vui_button(&ui, R(x + S(&ui, 134), y + S(&ui, 84), S(&ui, 100), S(&ui, 32)), "End now", 2, 1)) {
			if (app_end(netask_id)) snprintf(apps_note, sizeof apps_note, "%s was ended. Its internet is %s the next time you open it.", nm, net_word(netask_allow));
			else snprintf(apps_note, sizeof apps_note, "%s could not be ended.", nm);
			netask_id[0] = 0;
		}
		y += S(&ui, 142);
	}
	if (apps_note[0] && !netask_id[0]) {
		vui_text(&ui, x, y, S(&ui, 24), apps_note, S(&ui, 13), C_LIGHT, VK_REGULAR, w);
		y += S(&ui, 32);
	}
	page_h[PG_APPS] = y + S(&ui, 24);
}

static int signal_bars(int dbm) { return dbm >= -55 ? 4 : dbm >= -65 ? 3 : dbm >= -75 ? 2 : 1; }

static void draw_wifi(int x, int y, int w)
{
	mark_setting("Wi-Fi", y);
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
	mark_setting("Flight mode", y + rowh);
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
	y = section(x, y, w, "Saved networks");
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
	y = section(x, y, w, "Nearby networks");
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
				vk_rrect(ui.cv, (float)VX(&ui, bx), (float)VY(&ui, ry + (rowh + S(&ui, 20)) / 2 - bh), (float)S(&ui, 5), (float)bh, 1.5f, b < bars ? C_TEXT : C_TILE);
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

/* The times for the idle rows (Power and security) and for dimming. Seconds, 0 = never. */
static const int idle_choices[] = { 0, 60, 120, 300, 600, 900, 1800, 3600 };
static const char *const idle_names[] = { "Never", "1 min", "2 min", "5 min", "10 min", "15 min", "30 min", "1 hour" };
static const int dim_choices[] = { 0, 30, 60, 120, 300, 600, 900 };
static const char *const dim_names[] = { "Never", "30 s", "1 min", "2 min", "5 min", "10 min", "15 min" };
#define NCHOICES(a) ((int)(sizeof a / sizeof a[0]))

/* A row of times: returns the one clicked (its index) or -1. */
static int times(int x, int y, int w, int current, const int *choices, const char *const *names, int n)
{
	int sel = -1;
	for (int i = 0; i < n; i++) if (choices[i] == current) sel = i;
	int c = vui_choice(&ui, R(x, y, w, S(&ui, 34)), names, n, sel, 1, C_TILE);
	return c == sel ? -1 : c;
}

static int level(int x, int y, int w, const char *name, int *value, int max)
{
	int left = w / 3, right = S(&ui,58);
	if (left > S(&ui,202)) left = S(&ui,202);
	if (left < S(&ui,108)) left = S(&ui,108);
	vui_text(&ui,x,y,S(&ui,30),name,S(&ui,15),C_TEXT,VK_SEMIBOLD,left);
	if (max <= 0) {
		vui_text(&ui,x+left,y,S(&ui,30),"Unavailable on this screen",S(&ui,13),C_TEXT2,VK_REGULAR,w-left);
		return 0;
	}
	int changed = vui_slider(&ui,R(x+left,y,w-left-right,S(&ui,30)),value,max);
	char text[24];
	snprintf(text,sizeof text,"%d%%",(int)((100LL * *value + max/2)/max));
	int tw = vk_text_width(ui.font,VK_SEMIBOLD,S(&ui,14),text);
	vui_text(&ui,x+w-tw,y,S(&ui,30),text,S(&ui,14),C_LIGHT,VK_SEMIBOLD,tw);
	return changed;
}

static void draw_display(int x, int y, int w)
{
	int narrow = w < S(&ui,480), left = x + S(&ui,16), width = w - S(&ui,32), v = bright;
	y = section(x,y,w,"Display");
	int dims = bright_steps > 0;                       /* (a PC's monitor sets its own brightness: nothing to dim either) */
	card(x,y,w,S(&ui,dims ? 64 + 114 : 64));
	mark_setting("Brightness",y);
	if (level(left,y+S(&ui,17),width,"Brightness",&v,bright_steps)) {
		bright = v < 1 ? 1 : v;
		power_send("brightness %d",bright);
	}
	y += S(&ui,64);
	mark_setting("Screen dimming",dims ? y : y-S(&ui,64));
	if (dims) {
		vui_divider(&ui,left,y,width);
		vui_text(&ui,left,y+S(&ui,10),S(&ui,24),"Dim the screen after",S(&ui,15),C_TEXT,VK_SEMIBOLD,width);
		vui_text(&ui,left,y+S(&ui,33),S(&ui,20),narrow ? "Dims to 30% unless audio is playing." :
		         "The screen dims to 30% unless audio is playing.",S(&ui,13),C_TEXT2,VK_REGULAR,width);
		int c = times(left,y+S(&ui,63),width,idle_dim,dim_choices,dim_names,NCHOICES(dim_choices));
		if (c >= 0) { idle_dim = dim_choices[c]; power_send("idle dim %d",idle_dim); }
		y += S(&ui,114);
	}
	y += S(&ui,24);

	y = section(x,y,w,"Sound");
	card(x,y,w,S(&ui,64 + 56 + 66));
	mark_setting("Volume",y);
	v = volume;
	if (level(left,y+S(&ui,17),width,"Volume",&v,100)) {
		volume = v; muted = 0; power_send("volume %d",v);
	}
	y += S(&ui,64);
	vui_divider(&ui,left,y,width);
	mark_setting("Mute",y);
	vui_text(&ui,left,y,S(&ui,56),"Mute",S(&ui,15),C_TEXT,VK_SEMIBOLD,width);
	int tx = x + w - S(&ui,60);
	if (vui_toggle(&ui,tx,y+S(&ui,16),muted,1)) { muted = !muted; power_send("mute %d",muted); }
	y += S(&ui,56);
	vui_divider(&ui,left,y,width);
	mark_setting("Microphone",y);
	vui_text(&ui,left,y+S(&ui,10),S(&ui,24),"Microphone",S(&ui,15),C_TEXT,VK_SEMIBOLD,width);
	vui_text(&ui,left,y+S(&ui,33),S(&ui,20),narrow ? "Trusted apps only. Off at startup." :
	         "Only trusted apps can record. Off at startup.",S(&ui,13),C_TEXT2,VK_REGULAR,width-S(&ui,56));
	if (vui_toggle(&ui,tx,y+S(&ui,21),mic,power_fd >= 0)) power_send("mic %d",!mic);
	page_h[PG_DISPLAY] = y + S(&ui,66 + 24);
}

static int read_int(const char *p, int def)
{
	char *t = read_all(p);
	int v = def;
	if (t) { v = atoi(t); free(t); }
	return v;
}

/* ---- Personalisation --------------------------------------------------------------------------------- */
/* The look file (vcomp/look.h) is written here and read by the shell and the compositor, which change at once. While a slider
   is dragged it is written at most every 150 ms (and once more at the end). A wallpaper from one of the user's pictures
   (PNG or JPEG in Gallery or Downloads) is decoded by a child process that gives up root first (user nobody, no new rights,
   limited memory and time): our own decoders (vkit) read the user's file, which could be broken or made to harm, and that
   process can do nothing with what it reads but write the picture cut and sized for the screen into LOOK_DIR/wallpaper. */

static struct look look;
static int bar_wall = -2;
static int look_loaded, look_dirty;
static long long look_written;
/* The pictures that can be the wallpaper: all of them in Gallery (3 folders deep) and Downloads, newest first. name: the
   end of path; where: "Gallery" or "Downloads". */
struct pic { char *path; const char *name, *where; long long mtime; };
static struct pic *pics;
static int npics, pics_cap;
static uint32_t *thumbs[WP_COUNT + 1];             /* premultiplied, thumb_w x thumb_h; [i]: look_wallpapers[i], [WP_COUNT]: the user's picture */
static int thumb_w, thumb_h;
static char pthumb_key[64];
static pid_t prep_pid = -1;
static int prep_fd = -1;
static char prep_msg[200], *prep_path = vk_nothing, prep_out[100];
static int prep_ok;
static int pick = -1;                               /* --pick N: the tests click picture N of the list */

static void look_flush(void)
{
	if (!look_dirty) return;
	int r = look_write(path(LOOK_DIR), &look);
	if (r) snprintf(prep_msg, sizeof prep_msg, "Cannot save the look: %s", strerror(-r)), prep_ok = 0, vwin_redraw(win);
	look_dirty = 0;
	look_written = vwin_now_ms();
}

static void look_changed(void)
{
	look_dirty = 1;
	long long now = vwin_now_ms();
	if (!ui.down || now - look_written >= 150) look_flush();
	else vwin_wake_sooner(win, look_written + 150);
}

static int pic_newer(const void *a, const void *b)
{
	long long x = ((const struct pic *)a)->mtime, y = ((const struct pic *)b)->mtime;
	return x < y ? 1 : x > y ? -1 : 0;
}

static const char *home_dir(void)
{
	const char *h = getenv("VSETTINGS_HOME");
	if (!h || !h[0]) h = getenv("HOME");
	return h && h[0] ? h : "/root";
}

static void scan_dir(const char *dir, const char *where, int depth)
{
	DIR *d = opendir(dir);
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		char p[PATH_MAX];
		if ((size_t)snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= sizeof p) continue;
		struct stat st;
		if (stat(p, &st)) continue;
		if (S_ISDIR(st.st_mode)) { if (depth > 0) scan_dir(p, where, depth - 1); continue; }
		const char *dot = strrchr(e->d_name, '.');
		if (!S_ISREG(st.st_mode) || !dot || (strcasecmp(dot, ".png") && strcasecmp(dot, ".jpg") && strcasecmp(dot, ".jpeg"))) continue;
		if (strlen(p) >= sizeof look.picture) continue;         /* the look file could not keep where it came from */
		struct pic *g = vk_grow(pics, &pics_cap, npics + 1, sizeof *pics);
		if (g) pics = g;                                        /* (the old list is gone, also when the next line fails) */
		char *cp = g ? strdup(p) : NULL;
		if (!cp) break;
		struct pic *q = &pics[npics++];
		q->path = cp;
		q->name = cp + strlen(cp) - strlen(e->d_name);
		q->where = where;
		q->mtime = (long long)st.st_mtime;
	}
	closedir(d);
}

static void pics_scan(void)
{
	for (int i = 0; i < npics; i++) free(pics[i].path);
	npics = 0;
	char d[PATH_MAX];
	snprintf(d, sizeof d, "%s/Gallery", home_dir());
	scan_dir(d, "Gallery", 3);
	snprintf(d, sizeof d, "%s/Downloads", home_dir());
	scan_dir(d, "Downloads", 1);
	if (npics) qsort(pics, (size_t)npics, sizeof pics[0], pic_newer);
}

/* The screen's size, for cutting the picture: the laptop's own screen (eDP) from the kernel, else the Book's 2880 x 1800. */
static void screen_size(int *w, int *h)
{
	*w = 2880; *h = 1800;
	DIR *d = opendir(path("/sys/class/drm"));
	if (!d) return;
	struct dirent *e;
	while ((e = readdir(d))) {
		if (!strstr(e->d_name, "-eDP-")) continue;
		char *t = read_all(path("/sys/class/drm/%s/modes", e->d_name));
		int a, b;
		if (t && sscanf(t, "%dx%d", &a, &b) == 2 && a > 0 && b > 0) { *w = a; *h = b; }
		free(t);
		if (t) break;
	}
	closedir(d);
}

/* Small pictures of the wallpapers (made once for the window's scale). The user's one comes from LOOK_DIR/wallpaper. */
static void to_thumb(uint32_t **out, const uint32_t *rgb)
{
	free(*out);
	*out = malloc((size_t)thumb_w * thumb_h * 4);
	if (!*out) return;
	for (int i = 0; i < thumb_w * thumb_h; i++) (*out)[i] = 0xff000000u | rgb[i];
}

/* Apply the same mask once per thumbnail, including custom pictures. */
static void round_thumb(uint32_t *pixels)
{
	if (!pixels) return;
	int r = S(&ui,15);
	struct vk_canvas corner = { .w=2*r, .h=2*r, .pix=calloc(4*r*r,sizeof(uint32_t)) };
	if (!corner.pix) return;
	vk_soft_rect(&corner,0,0,2*r,2*r,r,VK_RGB(0xffffff));
	for (int y=0; y<2*r; y++) for (int x=0; x<2*r; x++) {
		int ix = x < r ? x : thumb_w-2*r+x;
		int iy = y < r ? y : thumb_h-2*r+y;
		uint32_t *px = pixels + iy*thumb_w+ix;
		*px = vk_blend(0,VK_RGB(*px),vk_row(&corner,y)[x] >> 24);
	}
	free(corner.pix);
}

static void thumbs_make(int tw)
{
	int th = tw*5/8;
	if (tw != thumb_w || th != thumb_h) {
		thumb_w = tw; thumb_h = th;
		for (int index = 0; index < WP_COUNT; index++) {
			free(thumbs[index]);
			thumbs[index] = NULL;
			struct vk_image small;
			small.pix = look_picture_read(path(LOOK_ART_DIR "/%s.thumb", look_wallpapers[index].id), &small.w, &small.h);
			if (!small.pix) continue;
			if (small.w == tw && small.h == th) thumbs[index] = small.pix;
			else {
				struct vk_image *scaled = vk_image_scaled(&small, tw, th);
				free(small.pix);
				if (scaled) {
					thumbs[index] = scaled->pix;
					free(scaled);
				}
			}
			round_thumb(thumbs[index]);
		}
		free(thumbs[WP_COUNT]);
		thumbs[WP_COUNT] = NULL;
		pthumb_key[0] = 0;
	}
	struct stat st;
	char key[64] = "";
	if (stat(path("%s/wallpaper", LOOK_DIR), &st) == 0) snprintf(key, sizeof key, "%lld.%ld", (long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
	if (!strcmp(key, pthumb_key)) return;
	snprintf(pthumb_key, sizeof pthumb_key, "%s", key);
	free(thumbs[WP_COUNT]);
	thumbs[WP_COUNT] = NULL;
	int pw, ph, w, h;
	uint32_t *pix = key[0] ? look_picture_read(path("%s/wallpaper", LOOK_DIR), &pw, &ph) : NULL;
	uint32_t *fit = pix ? draw_fill_picture(pix, pw, ph, thumb_w, thumb_h, &w, &h) : NULL;
	free(pix);
	if (fit && w == thumb_w && h == thumb_h) to_thumb(&thumbs[WP_COUNT], fit);
	else if (fit) {                                            /* (a picture smaller than the box: drawn as large as it is) */
		uint32_t *big = calloc((size_t)thumb_w * thumb_h, 4);
		if (big) { for (int y = 0; y < h; y++) memcpy(big + (size_t)y * thumb_w, fit + (size_t)y * w, (size_t)w * 4); to_thumb(&thumbs[WP_COUNT], big); free(big); }
	}
	free(fit);
	round_thumb(thumbs[WP_COUNT]);
}

static void thumbs_free(void)
{
	for (int i = 0; i <= WP_COUNT; i++) { free(thumbs[i]); thumbs[i] = NULL; }
	thumb_w = thumb_h = 0;
}

static void put_thumb(const uint32_t *t, int x, int y)
{
	if (!t) return;
	struct vk_canvas c = { thumb_w, thumb_h, (uint32_t *)t, 0 };
	vk_blit(ui.cv, &c, VX(&ui, x), VY(&ui, y));
}

/* The child: decode, cut for the screen, write. Never returns. */
static void prep_child(int in, int out, int msg, int sw, int sh)
{
	if (getuid() == 0 && (setgroups(0, NULL) || setgid(65534) || setuid(65534))) { dprintf(msg, "cannot give up root"); _exit(1); }
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	struct rlimit cpu = { 30, 30 };
	setrlimit(RLIMIT_CPU, &cpu);
#ifndef __SANITIZE_ADDRESS__                                   /* (the memory checker of the test builds needs terabytes of address space) */
	struct rlimit mem = { 1536ul << 20, 1536ul << 20 };
	setrlimit(RLIMIT_AS, &mem);
#endif
	size_t cap = 64u << 20, n = 0;
	uint8_t *buf = malloc(cap);
	if (!buf) { dprintf(msg, "out of memory"); _exit(1); }
	for (;;) {
		ssize_t r = read(in, buf + n, cap - n);
		if (r < 0 && errno == EINTR) continue;
		if (r < 0) { dprintf(msg, "cannot read the picture"); _exit(1); }
		if (r == 0) break;
		n += (size_t)r;
		if (n == cap) { dprintf(msg, "the file is too big (more than 64 MB)"); _exit(1); }
	}
	char err[160] = "";
	struct vk_image *im = n > 3 && buf[0] == 0xff && buf[1] == 0xd8 ? vk_jpeg_decode(buf, n, 8192, err, sizeof err) : vk_png_decode_big(buf, n, err, sizeof err);
	free(buf);
	if (!im) { dprintf(msg, "%s", err[0] ? err : "it is not a picture that can be read"); _exit(1); }
	for (int i = 0; i < im->w * im->h; i++) {                 /* (premultiplied: a see-through PNG's pixels lie on black) */
		uint32_t p = im->pix[i];
		im->pix[i] = p & 0xffffff;
	}
	int w, h;
	uint32_t *fit = draw_fill_picture(im->pix, im->w, im->h, sw, sh, &w, &h);
	if (!fit) { dprintf(msg, "out of memory"); _exit(1); }
	uint8_t hd[12] = { 'V', 'X', 'W', 'P' };
	for (int i = 0; i < 4; i++) { hd[4 + i] = (uint8_t)((unsigned)w >> (8 * i)); hd[8 + i] = (uint8_t)((unsigned)h >> (8 * i)); }
	const char *p = (const char *)hd;
	size_t left = sizeof hd;
	for (int part = 0; part < 2; part++) {
		while (left) {
			ssize_t r = write(out, p, left);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) { dprintf(msg, "cannot write the wallpaper"); _exit(1); }
			p += r; left -= (size_t)r;
		}
		p = (const char *)fit; left = (size_t)w * h * 4;
	}
	if (fsync(out)) { dprintf(msg, "cannot write the wallpaper"); _exit(1); }
	dprintf(msg, "ok %dx%d", w, h);
	_exit(0);
}

static void prep_done(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	ssize_t r = read(fd, prep_out, sizeof prep_out - 1);
	if (r > 0) { prep_out[r] = 0; return; }                    /* more until the pipe closes */
	vwin_unwatch_fd(win, fd);
	close(fd);
	prep_fd = -1;
	int st = 0;
	if (prep_pid > 0) waitpid(prep_pid, &st, 0);
	prep_pid = -1;
	const char *nw = path("%s/wallpaper.new", LOOK_DIR);
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0 && !strncmp(prep_out, "ok", 2) && rename(nw, path("%s/wallpaper", LOOK_DIR)) == 0) {
		bar_wall = -2;
		snprintf(look.wallpaper, sizeof look.wallpaper, "picture");
		snprintf(look.picture, sizeof look.picture, "%s", prep_path);
		look_dirty = 1;
		look_flush();
		snprintf(prep_msg, sizeof prep_msg, "Wallpaper changed.");
		prep_ok = 1;
	} else {
		unlink(nw);
		snprintf(prep_msg, sizeof prep_msg, "This picture can't be used: %s.", prep_out[0] ? prep_out : WIFSIGNALED(st) ? "it took too long or too much memory" : "it could not be read");
		prep_ok = 0;
	}
	fprintf(stderr, "vsettings: %s (%s)\n", prep_msg, prep_path);
	vwin_redraw(win);
}

static void prep_start(const struct pic *q)
{
	if (prep_pid > 0) return;
	int sw, sh;
	screen_size(&sw, &sh);
	mkdir(path(LOOK_DIR), 0755);
	int in = open(q->path, O_RDONLY | O_CLOEXEC);
	int out = open(path("%s/wallpaper.new", LOOK_DIR), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	int pp[2];
	if (in < 0 || out < 0 || pipe2(pp, O_CLOEXEC)) {
		snprintf(prep_msg, sizeof prep_msg, "Cannot open the picture: %s.", strerror(errno));
		prep_ok = 0;
		if (in >= 0) close(in);
		if (out >= 0) close(out);
		return;
	}
	pid_t pid = fork();
	if (pid == 0) { close(pp[0]); prep_child(in, out, pp[1], sw, sh); }
	close(in); close(out); close(pp[1]);
	if (pid < 0) { close(pp[0]); snprintf(prep_msg, sizeof prep_msg, "Cannot start the picture reader."); prep_ok = 0; return; }
	prep_pid = pid;
	prep_fd = pp[0];
	prep_out[0] = 0;
	vk_set(&prep_path, "%s", q->path);
	snprintf(prep_msg, sizeof prep_msg, "Making the wallpaper from %.120s...", q->name);
	prep_ok = 1;
	vwin_watch_fd(win, prep_fd, prep_done, NULL);
}

/* Two or more choices side by side; returns the one clicked or -1. */
static int choice(int x, int y, int w, const char *const *names, int n, int current, int enabled)
{
	return vui_choice(&ui, R(x, y, w, S(&ui, 32)), names, n, current, enabled, C_TILE);
}

/* ---- The look redesign: colours, windows and animations -------------------------------------------- */

/* A row of a card: its name on the left, a choice on the right. Returns the part clicked, or -1. */
static int row_choice(int x, int y, int w, int rowh, const char *title, const char *const *names, int n, int cur, int enabled)
{
	mark_setting(title, y);
	int split = w / 2;
	if (w < S(&ui, 570)) split = S(&ui, n == 4 ? 113 : 148);
	vui_text(&ui, x + S(&ui, 16), y, rowh, title, S(&ui, 14), enabled ? C_TEXT : C_TEXT2, VK_SEMIBOLD, split - S(&ui, 20));
	return choice(x + split, y + (rowh - S(&ui, 32)) / 2, w - split - S(&ui, 16), names, n, cur, enabled);
}

static uint32_t *look_colour(int i)
{
	return i == LOOK_COL_PILL ? &look.pill : i == LOOK_COL_PILLTEXT ? &look.pilltext : i == LOOK_COL_ACCENT ? &look.accent : &look.menus;
}

/* Custom colours: hue 0..359, saturation and brightness 0..100 (HSV). */
static void rgb_hsv(uint32_t c, int *h, int *sat, int *v)
{
	float r = (float)(c >> 16 & 255) / 255.0f, g = (float)(c >> 8 & 255) / 255.0f, b = (float)(c & 255) / 255.0f;
	float mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn, hh = 0;
	if (d > 0) {
		if (mx == r) hh = 60.0f * ((g - b) / d);
		else if (mx == g) hh = 60.0f * ((b - r) / d + 2.0f);
		else hh = 60.0f * ((r - g) / d + 4.0f);
		if (hh < 0) hh += 360.0f;
	}
	*h = (int)(hh + 0.5f) % 360;
	*sat = mx > 0 ? (int)(d / mx * 100.0f + 0.5f) : 0;
	*v = (int)(mx * 100.0f + 0.5f);
}

static uint32_t hsv_rgb(int h, int sat, int v)
{
	float S_ = (float)sat / 100.0f, V = (float)v / 100.0f, C = V * S_, hp = (float)(h % 360) / 60.0f;
	float X = C * (1.0f - (float)fabs(fmod(hp, 2.0) - 1.0)), r = 0, g = 0, b = 0, m = V - C;
	if (hp < 1) { r = C; g = X; } else if (hp < 2) { r = X; g = C; } else if (hp < 3) { g = C; b = X; }
	else if (hp < 4) { g = X; b = C; } else if (hp < 5) { r = X; b = C; } else { r = C; b = X; }
	return (uint32_t)((int)((r + m) * 255.0f + 0.5f) << 16 | (int)((g + m) * 255.0f + 0.5f) << 8 | (int)((b + m) * 255.0f + 0.5f));
}

static int custom_open = -1;                        /* the colour whose Custom editor is open (LOOK_COL_*), -1 none */
static int cu_h, cu_s, cu_v;
static char cu_hex[16];

static void custom_from(uint32_t c)
{
	rgb_hsv(c, &cu_h, &cu_s, &cu_v);
	snprintf(cu_hex, sizeof cu_hex, "#%06x", (unsigned)(c & 0xffffff));
}

/* One colour: its name, a note, the ready colours (round swatches, the chosen one ringed) and Custom, which opens hue and
   brightness sliders and a hex box under it. Returns the height drawn. */
static int colour_row(int x, int y, int w, int i, const char *title, const char *note)
{
	uint32_t *col = look_colour(i);
	vui_text(&ui, x + S(&ui, 16), y + S(&ui, 12), S(&ui, 24), title, S(&ui, 15), C_TEXT, VK_SEMIBOLD, S(&ui, 200));
	int compact = w < S(&ui,570);
	if (!compact)
		vui_text(&ui, x + S(&ui, 190), y + S(&ui, 12), S(&ui, 24), note, S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 210));
	int d = S(&ui, 30), sy = y + S(&ui, 44), sx = x + S(&ui, 16);
	int gap = (w - S(&ui, compact ? 32 : 188) - 10*d)/9;
	if (gap > S(&ui,16)) gap = S(&ui,16);
	for (int k = 0; k < 10; k++) {
		uint32_t c = look_swatches[i][k];
		struct vui_rect r = R(sx + k * (d + gap), sy, d, d);
		if (vui_row(&ui, r, 0, (float)d / 2) && *col != c) {
			*col = c;
			if (custom_open == i) custom_from(c);
			look_changed();
		}
		float cx = (float)VX(&ui, r.x) + (float)d / 2, cy = (float)VY(&ui, r.y) + (float)d / 2;
		if (*col == c) vk_circle(ui.cv, cx, cy, (float)d / 2, C_TEXT);
		vk_circle(ui.cv, cx, cy, (float)d / 2 - (float)S(&ui, 3), C_OFF);   /* (a ring: dark ones show on the card) */
		vk_circle(ui.cv, cx, cy, (float)d / 2 - (float)S(&ui, 4), VK_RGB(c));
	}
	int bx = x + w - S(&ui,134);
	int by = compact ? y + S(&ui,24) : sy + d/2, bw = S(&ui,84);
	if (vui_button(&ui, R(bx, by - S(&ui,16), bw, S(&ui, 32)), custom_open == i ? "Close" : "Custom", custom_open == i, 1)) {
		custom_open = custom_open == i ? -1 : i;
		if (custom_open == i) custom_from(*col);
	}
	vk_circle(ui.cv, (float)VX(&ui, bx + bw + S(&ui, 22)), (float)VY(&ui, by), (float)S(&ui, 11), C_OFF);
	vk_circle(ui.cv, (float)VX(&ui, bx + bw + S(&ui, 22)), (float)VY(&ui, by), (float)S(&ui, 10), VK_RGB(*col));   /* the colour now */
	int h = S(&ui, 88);
	if (custom_open != i) return h;
	int ly = y + h, sw = w - S(&ui, 140) - S(&ui, 16);
	char t[32];
	int changed = 0;
	snprintf(t, sizeof t, "Hue  %d", cu_h);
	vui_text(&ui, x + S(&ui, 16), ly + S(&ui, 2), S(&ui, 28), t, S(&ui, 13), C_TEXT2, VK_REGULAR, S(&ui, 120));
	if (vui_slider(&ui, R(x + S(&ui, 140), ly, sw, S(&ui, 28)), &cu_h, 359)) {
		if (cu_s < 5) cu_s = 45;                       /* (a grey has no hue to turn: give it some colour) */
		changed = 1;
	}
	ly += S(&ui, 36);
	snprintf(t, sizeof t, "Brightness  %d%%", cu_v);
	vui_text(&ui, x + S(&ui, 16), ly + S(&ui, 2), S(&ui, 28), t, S(&ui, 13), C_TEXT2, VK_REGULAR, S(&ui, 120));
	if (vui_slider(&ui, R(x + S(&ui, 140), ly, sw, S(&ui, 28)), &cu_v, 100)) changed = 1;
	ly += S(&ui, 36);
	if (changed) {
		*col = hsv_rgb(cu_h, cu_s, cu_v);
		snprintf(cu_hex, sizeof cu_hex, "#%06x", (unsigned)*col);
		look_changed();
	}
	vui_text(&ui, x + S(&ui, 16), ly + S(&ui, 2), S(&ui, 32), "Hex", S(&ui, 13), C_TEXT2, VK_REGULAR, S(&ui, 120));
	vui_field(&ui, R(x + S(&ui, 140), ly, S(&ui, 120), S(&ui, 32)), cu_hex, sizeof cu_hex, 0, "#rrggbb");
	const char *hx = cu_hex[0] == '#' ? cu_hex + 1 : cu_hex;
	char *end;
	unsigned long v = strtoul(hx, &end, 16);
	if (strlen(hx) == 6 && !*end && (uint32_t)v != *col) {      /* six hex digits typed: the colour, at once */
		*col = (uint32_t)v;
		int hh, ss, vv;
		rgb_hsv(*col, &hh, &ss, &vv);
		cu_h = hh; cu_s = ss; cu_v = vv;
		look_changed();
	}
	return h + S(&ui, 120);
}

static int draw_look_more(int x, int y, int w)
{
	int rowh = S(&ui, 72);
	if (task[PG_LOOK] == 1) {
		mark_setting("Colours", y);
		static const char *const titles[4] = { "Pill or bar", "Bar text and icons", "Accent", "Menus and panels" };
		static const char *const notes[4] = {
			"Desktop bar background",
			"Clock, status icons and running apps",
			"Selections, switches, sliders and buttons",
			"Home, Quick Settings and notifications",
		};
		static const int order[] = { LOOK_COL_ACCENT, LOOK_COL_PILL, LOOK_COL_PILLTEXT, LOOK_COL_MENUS };
		for (int k = 0; k < 4; k++) {
			int i = order[k];
			mark_setting(titles[i], y);
			card(x, y, w, S(&ui, custom_open == i ? 208 : 88));
			y += colour_row(x, y, w, i, titles[i], notes[i]) + S(&ui, 8);
		}
		if (vui_button(&ui, R(x, y, S(&ui, 150), S(&ui, 32)), "Default colours", 0,
		               look.pill != LOOK_PILL_DEFAULT || look.pilltext != LOOK_PILLTEXT_DEFAULT || look.accent != LOOK_ACCENT_DEFAULT || look.menus != LOOK_MENUS_DEFAULT)) {
			look.pill = LOOK_PILL_DEFAULT; look.pilltext = LOOK_PILLTEXT_DEFAULT; look.accent = LOOK_ACCENT_DEFAULT; look.menus = LOOK_MENUS_DEFAULT;
			if (custom_open >= 0) custom_from(*look_colour(custom_open));
			look_changed();
		}
		y += S(&ui, 32) + S(&ui, 24);
		mark_setting("Writer paper", y);
		/* Light or dark; so far Writer's paper follows it */

		card(x, y, w, rowh);
		{
			vui_text(&ui, x + S(&ui, 16), y + 0, rowh, "Writer paper", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w - S(&ui, 32));
			static const char *const themes[] = { "Light", "Dark" };
			int tc = choice(x + w / 2, y + (rowh - S(&ui, 32)) / 2, w / 2 - S(&ui, 16), themes, 2, look.dark, 1);
			if (tc >= 0) { look.dark = tc; look_changed(); }
		}
		y += rowh + S(&ui, 24);
		return y;
	}
	rowh = S(&ui, 54);
	y = section(x, y, w, "Appearance");
	card(x, y, w, 2 * rowh);
	static const char *const sets[] = { "Blues", "Bright" };
	int c = row_choice(x, y, w, rowh, "Window buttons", sets, 2, look.buttons == LOOK_BTN_MAGENTA, 1);
	if (c >= 0) { look.buttons = c ? LOOK_BTN_MAGENTA : LOOK_BTN_COBALT; look_changed(); }
	int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 15), "Window buttons");
	for (int k = 0; k < 3 && w >= S(&ui, 490); k++) {     /* the three dots as they look (with their symbols, if on) */
		float dx = (float)VX(&ui, x + S(&ui, 16) + tw + S(&ui, 18) + k * S(&ui, LOOK_DOT_STEP)), dy = (float)VY(&ui, y + S(&ui, 26));
		uint32_t dc = look_dot_colour(&look, k, 1, 0, 0);
		vk_circle(ui.cv, dx, dy, (float)S(&ui, LOOK_DOT_D) / 2, VK_RGB(dc));
		float l[2][4], sc = (float)ui.s;
		int n = look.symbols != LOOK_SYM_OFF ? look_dot_symbol(k, l) : 0;
		for (int j = 0; j < n; j++)
			vk_line(ui.cv, dx + l[j][0] * sc, dy + l[j][1] * sc, dx + l[j][2] * sc, dy + l[j][3] * sc, LOOK_SYM_THICK * sc, VK_RGB(look_symbol_colour(dc)));
	}
	vui_divider(&ui, x + S(&ui, 16), y + rowh, w - S(&ui, 32));
	static const char *const syms[] = { "Off", "On hover", "Always" };
	c = row_choice(x, y + rowh, w, rowh, "Button symbols", syms, 3, look.symbols, 1);
	if (c >= 0) { look.symbols = c; look_changed(); }
	y += 2 * rowh + S(&ui, 21);
	y = section(x, y, w, "Window behaviour");
	card(x, y, w, 4 * rowh);
	static const char *const opens[] = { "Maximised", "Original" };
	c = row_choice(x, y, w, rowh, "Open apps", opens, 2, !look.openmax, 1);
	if (c >= 0) { look.openmax = !c; look_changed(); }
	vui_divider(&ui, x + S(&ui, 16), y + rowh, w - S(&ui, 32));
	static const char *const corners[] = { "Square", "Small", "Normal", "Large" };
	c = row_choice(x, y + rowh, w, rowh, "Corners", corners, 4, look.corners, 1);
	if (c >= 0) { look.corners = c; look_changed(); }
	vui_divider(&ui, x + S(&ui, 16), y + 2 * rowh, w - S(&ui, 32));
	static const char *const maxs[] = { "Full", "Small gap" };
	c = row_choice(x, y + 2 * rowh, w, rowh, "Maximise", maxs, 2, look.max_gap, 1);
	if (c >= 0) { look.max_gap = c; look_changed(); }
	vui_divider(&ui, x + S(&ui, 16), y + 3 * rowh, w - S(&ui, 32));
	static const char *const mins[] = { "Its app icon", "One spot" };
	int moving = look.anim == LOOK_ANIM_FLOW || look.anim == LOOK_ANIM_SCALE;
	c = row_choice(x, y + 3 * rowh, w, rowh, "Minimise into", mins, 2, look.min_shared, moving);
	if (c >= 0) { look.min_shared = c; look_changed(); }
	y += 4 * rowh + S(&ui, 24);
	/* animations */
	y = section(x, y, w, "Motion");
	card(x, y, w, 2 * rowh);
	static const char *const anims[] = { "Flow", "Scale", "Fade", "Off" };
	c = row_choice(x, y, w, rowh, "Animation", anims, 4, look.anim, 1);
	if (c >= 0) { look.anim = c; look_changed(); }
	vui_divider(&ui, x + S(&ui, 16), y + rowh, w - S(&ui, 32));
	static const char *const speeds[] = { "Slow", "Normal", "Fast" };
	c = row_choice(x, y + rowh, w, rowh, "Speed", speeds, 3, look.speed, look.anim != LOOK_ANIM_OFF);
	if (c >= 0) { look.speed = c; look_changed(); }
	y += 2 * rowh + S(&ui, 24);
	return y;
}

/* Keep one crop for the active wallpaper. The preview never captures the desktop. */
static struct vk_canvas bar_art;
static struct vui_rect reveal_strip;

static void bar_background(int x, int y, int w, int h)
{
	int id = look_wallpaper_kind(look.wallpaper);
	if (bar_wall != id || bar_art.w != w || bar_art.h != h) {
		free(bar_art.pix);
		bar_wall = id;
		bar_art = (struct vk_canvas){ .w=w, .h=h, .pix=calloc((size_t)w*h,4) };
		if (!bar_art.pix) return;
		int aw, ah;
		uint32_t *pixels = look_picture_read(id < 0 ? path("%s/wallpaper",LOOK_DIR) :
		                                    path(LOOK_ART_DIR "/%s.thumb",look.wallpaper),&aw,&ah);
		vk_soft_rect(&bar_art,0,0,w,h,S(&ui,22),VK_RGB(0xffffff));
		int ch = pixels ? aw*h/w : 0;
		if (pixels && ch > ah) ch = ah;
		for (int j=0; j<h; j++) {
			uint32_t *row = vk_row(&bar_art,j);
			int sy = pixels ? (ah-ch)/2 + j*ch/h : 0;
			for (int i=0; i<w; i++) {
				uint32_t colour = pixels ? pixels[sy*aw + i*aw/w] : C_PANEL;
				row[i] = vk_blend(C_BG,VK_RGB(colour),row[i] >> 24);
			}
		}
		free(pixels);
	}
	if (bar_art.pix) vk_blit(ui.cv,&bar_art,VX(&ui,x),VY(&ui,y));
}

static void bar_sample(int x, int y, int w, int h)
{
	int s = ui.s, bh = look.size*s*3/4;
	int by = y+h-bh-(look.bar ? 0 : 10*s), cy = by+bh/2;
	int end = x+w-15*s, step = bh*4/5;
	int left = look.bar && look.left;
	int count = !left && 5*step+12*s > w-310*s ? 3 : 5;
	if (!left && count*step+12*s > w-310*s) end = x+w-8*s;
	int start = left ? x+12*s+step/2 : x+w/2-(count/2)*step;
	int is = bh*look.icons/220;
	uint32_t ink = VK_RGB(look.pilltext), back = VK_RGBA(look.pill,look.opacity*255/100);
	if (look_autohide(&look)) {
		int showing = vui_over(&ui,R(x,y+h-10*s,w,10*s));
		reveal_strip = R(x,y+h-10*s+ui.shy,w,10*s);
		vk_soft_rect(ui.cv,VX(&ui,x),VY(&ui,y),w,h,22*s,C_PANEL);
		vui_text(&ui,x+20*s,y+12*s,28*s,"Maximised window",14*s,C_TEXT2,VK_SEMIBOLD,w-40*s);
		if (!showing) return;
	} else bar_background(x,y,w,h);
	int compact = w < 540*s;
	int status_w = (compact ? 74 : 156)*s;
	if (look.bar) {
		/* Clip the top corners so the bar runs straight across the picture. */
		struct vk_canvas strip = *ui.cv;
		strip.clip_y0 = vk_top(ui.cv) > VY(&ui,by) ? vk_top(ui.cv) : VY(&ui,by);
		strip.clip_y1 = vk_bottom(ui.cv);
		strip.clip_on = 1;
		vk_soft_rect(&strip,VX(&ui,x),VY(&ui,by-22*s),w,bh+22*s,22*s,back);
	} else {
		vk_rrect(ui.cv,VX(&ui,start-step/2-6*s),VY(&ui,by),count*step+12*s,bh,bh/2,back);
		vk_rrect(ui.cv,VX(&ui,end-status_w),VY(&ui,by),status_w,bh,bh/2,back);
	}
	static const int apps[] = { VK_ICON_HOME,VK_ICON_FILES,VK_ICON_SETTINGS,VK_ICON_TEXT,VK_ICON_TERMINAL };
	for (int i=0; i<count; i++) vk_icon(ui.cv,apps[i],VX(&ui,start+i*step-is/2),VY(&ui,cy-is/2),is,ink);
	vk_rrect(ui.cv,VX(&ui,start+2*step-5*s),VY(&ui,by+bh-4*s),10*s,2*s,s,C_LIGHT);
	static const int status[] = { VK_ICON_WIFI,VK_ICON_VOLUME,VK_ICON_BATTERY };
	for (int i=0; i<3; i++) vk_icon(ui.cv,status[i],VX(&ui,end-status_w+(compact?7:14)*s+i*22*s),VY(&ui,cy-8*s),16*s,ink);
	if (!compact) vui_text(&ui,end-70*s,by,bh,"10:24 AM",12*s,ink,VK_SEMIBOLD,64*s);
}

static int draw_bar(int x, int y, int w)
{
	int s = ui.s, h = w < 540*s ? 120*s : 166*s;
	int choice_y = y+h+12*s;
	mark_setting("Desktop bar",choice_y);
	mark_setting("App alignment",choice_y);
	static const char *const layouts[] = { "Pills", "Centred bar", "Left bar" };
	int current = look.bar ? 1+look.left : 0;
	int picked = vui_choice(&ui,R(x,choice_y,w,40*s),layouts,3,current,1,C_PANEL);
	if (picked >= 0 && picked != current) {
		look.bar = picked != 0;
		if (look.bar) look.left = picked == 2;
		look_changed();
	}
	int top = choice_y+56*s;
	vk_soft_rect(ui.cv,VX(&ui,x),VY(&ui,top),w,210*s,23*s,C_PANEL);
	int *values[] = { &look.size,&look.icons,&look.opacity };
	static const int mins[] = { LOOK_SIZE_MIN,LOOK_ICONS_MIN,0 };
	static const int maxs[] = { LOOK_SIZE_MAX,LOOK_ICONS_MAX,100 };
	static const char *const labels[] = { "Bar height","App icon size","Opacity" };
	static const char *const targets[] = { "Bar size","App icons","Opacity" };
	for (int i=0; i<3; i++) {
		int ry = top+i*46*s, v = *values[i]-mins[i];
		mark_setting(targets[i],ry);
		vui_text(&ui,x+21*s,ry,46*s,labels[i],15*s,C_TEXT,VK_SEMIBOLD,132*s);
		if (vui_slider(&ui,R(x+146*s,ry+6*s,w-232*s,34*s),&v,maxs[i]-mins[i])) {
			*values[i] = v+mins[i];
			look_changed();
		}
		char value[24];
		snprintf(value,sizeof value,"%d%s",*values[i],i ? "%" : " px");
		int tw = vk_text_width(ui.font,VK_SEMIBOLD,14*s,value);
		vui_text(&ui,x+w-21*s-tw,ry,46*s,value,14*s,C_LIGHT,VK_SEMIBOLD,tw);
		vui_divider(&ui,x+21*s,ry+46*s,w-42*s);
	}
	mark_setting("Auto-hide",top+138*s);
	int can = look.opacity == 0;
	vui_text(&ui,x+21*s,top+149*s,24*s,"Hide behind maximised windows",15*s,C_TEXT,VK_SEMIBOLD,w-100*s);
	vui_text(&ui,x+21*s,top+173*s,22*s,can ? "Point at the bottom to show the bar." :
	         "Set opacity to 0% to enable this.",13*s,C_TEXT2,VK_REGULAR,w-100*s);
	if (vui_toggle(&ui,x+w-65*s,top+162*s,look.autohide && can,can)) {
		look.autohide = !look.autohide;
		look_changed();
	}
	bar_sample(x,y,w,h);
	return top+234*s;
}

static void draw_look(int x, int y, int w)
{
	if (!look_loaded) { look_read(path(LOOK_DIR), &look); look_loaded = 1; }
	if (pick >= 0 && pick < npics && prep_pid < 0) { prep_start(&pics[pick]); pick = -1; }
	if (task[PG_LOOK] == 0) {
		y = draw_bar(x,y,w);
	} else if (task[PG_LOOK] < 3) {
		y = draw_look_more(x, y, w);
	} else {
		/* the wallpaper */

		mark_setting("Desktop background", y);
		int s = ui.s, cols = w >= 540*s ? 3 : 2, gap = 16*s;
		int tw = (w - (cols-1)*gap)/cols;
		thumbs_make(tw);
		int n = WP_COUNT + (thumbs[WP_COUNT] != NULL);
		for (int i = 0; i < n; i++) {
			int tx = x + (i % cols)*(tw+gap), ty = y + (i / cols)*(thumb_h+42*s);
			const char *id = i < WP_COUNT ? look_wallpapers[i].id : "picture";
			int sel = !strcmp(look.wallpaper,id);
			struct vui_rect r = R(tx-4*s,ty-4*s,tw+8*s,thumb_h+33*s);
			if (vui_row(&ui,r,sel,18*s) && !sel) {
				snprintf(look.wallpaper,sizeof look.wallpaper,"%s",id);
				look_changed();
			}
			if (sel) vk_soft_border(ui.cv,VX(&ui,tx-2*s),VY(&ui,ty-2*s),tw+4*s,thumb_h+4*s,17*s,2*s,0,C_LIGHT);
			put_thumb(thumbs[i],tx,ty);
			vui_text(&ui,tx+8*s,ty+thumb_h+3*s,24*s,i < WP_COUNT ? look_wallpapers[i].name : "Your picture",
			         13*s,sel ? C_TEXT : C_TEXT2,sel ? VK_SEMIBOLD : VK_REGULAR,tw-16*s);
		}
		y += ((n+cols-1)/cols)*(thumb_h+42*s)+8*s;
		if (prep_msg[0]) {
			vui_text(&ui, x, y, S(&ui, 22), prep_msg, S(&ui, 13), prep_pid > 0 ? C_TEXT2 : prep_ok ? C_LIGHT : C_DANGER, VK_REGULAR, w);
			y += S(&ui, 30);
		}
		/* the user's pictures */
		y = section(x, y, w, "Gallery and Downloads");
		if (!npics) {
			vui_text(&ui, x, y, S(&ui, 22), "No PNG or JPEG pictures in Gallery or Downloads.", S(&ui, 13), C_TEXT2, VK_REGULAR, w);
			y += S(&ui, 40);
		} else {
			int rh = S(&ui, 44);
			card(x, y, w, npics * rh);
			for (int i = 0; i < npics; i++) {
				struct vui_rect r = R(x, y + i * rh, w, rh);
				int cur = !strcmp(look.wallpaper, "picture") && !strcmp(look.picture, pics[i].path);
				if (vui_row(&ui, r, cur, (float)S(&ui, 12)) && prep_pid < 0) prep_start(&pics[i]);
				vk_icon(ui.cv, VK_ICON_IMAGE, VX(&ui, x + S(&ui, 14)), VY(&ui, r.y + (rh - S(&ui, 20)) / 2), S(&ui, 20), C_TEXT2);
				vui_text(&ui, x + S(&ui, 46), r.y, rh, pics[i].name, S(&ui, 14), C_TEXT, VK_REGULAR, w - S(&ui, 180));
				vui_text(&ui, x + w - S(&ui, 120), r.y, rh, pics[i].where, S(&ui, 12), C_TEXT2, VK_REGULAR, S(&ui, 110));
				if (i + 1 < npics) vui_divider(&ui, x + S(&ui, 16), r.y + rh, w - S(&ui, 32));
			}
			y += npics * rh + S(&ui, 8);
			vui_text(&ui, x, y, S(&ui, 20), "Pictures fill the screen. Progressive JPEGs are unsupported.", S(&ui, 12), C_TEXT2, VK_REGULAR, w);
			y += S(&ui, 40);
		}
	}
	page_h[PG_LOOK] = y;
}

/* The battery. The laptop's controller takes up to 100 ms to answer, so a short-lived thread asks it (until 2026-12-27 every picture of
   this page did, at most once a second: the pointer stood still meanwhile). The page shows the last answer, and is drawn again when
   there is another one. */
static struct battery { int percent; char state[32]; } battery = { -2, "" };     /* percent -1: there is none; -2: not known yet */
static int battery_fd = -1;
static long long battery_asked;

static void *battery_thread(void *out)
{
	int fd = (int)(intptr_t)out;
	struct battery b = { -1, "" };
	for (int i = 0; i < 2 && b.percent < 0; i++) {
		char p[600];                                 /* (not path(): its room is the drawing's) */
		snprintf(p, sizeof p, "%.500s/sys/class/power_supply/BAT%d/capacity", root, i);
		b.percent = read_int(p, -1);
		snprintf(p, sizeof p, "%.500s/sys/class/power_supply/BAT%d/status", root, i);
		char *t = b.percent < 0 ? NULL : read_all(p);
		if (t) snprintf(b.state, sizeof b.state, "%.*s", (int)strcspn(t, "\n"), t);
		free(t);
	}
	ssize_t r = write(fd, &b, sizeof b);
	(void)r;
	close(fd);
	return NULL;
}

static void battery_answer(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	struct battery b;
	if (read(fd, &b, sizeof b) == sizeof b && (b.percent != battery.percent || strcmp(b.state, battery.state))) { battery = b; vwin_redraw(win); }
	vwin_unwatch_fd(win, fd);
	close(fd);
	battery_fd = -1;
}

static void battery_ask(void)                   /* (by a picture of the page, at most once a second) */
{
	int p[2];
	pthread_t t;
	if (battery_fd >= 0 || (battery_asked && vwin_picture_ms() - battery_asked < 1000) || pipe2(p, O_CLOEXEC)) return;
	battery_asked = vwin_picture_ms();
	if (pthread_create(&t, NULL, battery_thread, (void *)(intptr_t)p[1])) { close(p[0]); close(p[1]); return; }
	pthread_detach(t);
	battery_fd = p[0];
	vwin_watch_fd(win, battery_fd, battery_answer, NULL);
}

static void draw_power(int x, int y, int w)
{
	if (task[PG_POWER] == 0) {
		int rowh = S(&ui, 72);
		/* battery */
		y = section(x, y, w, "Battery");
		card(x, y, w, rowh);
		battery_ask();
		if (battery.percent >= 0) {
			char t[80];
			snprintf(t, sizeof t, "%d%%", battery.percent);
			vk_battery(ui.cv, VX(&ui, x + S(&ui, 16)), VY(&ui, y + (rowh - S(&ui, 28)) / 2), S(&ui, 28), battery.percent, C_TEXT);
			vui_text(&ui, x + S(&ui, 60), y + S(&ui, 12), S(&ui, 26), t, S(&ui, 18), C_TEXT, VK_SEMIBOLD, w);
			vui_text(&ui, x + S(&ui, 60), y + S(&ui, 38), S(&ui, 20), battery.state, S(&ui, 12), C_TEXT2, VK_REGULAR, w);
		} else if (battery.percent == -1) vui_text(&ui, x + S(&ui, 16), y, rowh, "No battery found.", S(&ui, 14), C_TEXT2, VK_REGULAR, w);
		y += rowh + S(&ui, 24);
		/* Power Saver */
		y = section(x, y, w, "Power saver");
		card(x, y, w, rowh);
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 12), S(&ui, 24), "Enable power saver", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 38), S(&ui, 20), "Limits CPU use and disables turbo boost.", S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 100));
		if (vui_toggle(&ui, x + w - S(&ui, 60), y + (rowh - S(&ui, 24)) / 2, saver, power_fd >= 0)) power_send("powersaver %d", !saver);
		y += rowh + S(&ui, 24);
		/* buttons */
		y = section(x, y, w, "Session");
		int bw = (w - 3 * S(&ui, 10)) / 4;
		int live = access(LIVE_FILE, F_OK) == 0;           /* from the USB stick: no lock and no sleep */
		struct { const char *t; const char *cmd; int kind; } b[4] = { { "Lock", "lock", 0 }, { "Sleep", "sleep", 0 }, { "Restart", "ask reboot", 0 }, { "Shut down", "ask poweroff", 2 } };
		for (int i = 0; i < 4; i++)
			if (vui_button(&ui, R(x + i * (bw + S(&ui, 10)), y, bw, S(&ui, 40)), b[i].t, b[i].kind, i >= 2 || !live)) power_send("%s", b[i].cmd);
		y += S(&ui, 40) + S(&ui, 28);
		/* idle */
		y = section(x, y, w, "When away");
		card(x, y, w, 2 * S(&ui, 84));
		mark_setting("Lock the screen after", y);
		mark_setting("Go to sleep after", y + S(&ui,84));
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 10), S(&ui, 24), "Lock the screen after", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
		int c = times(x + S(&ui, 16), y + S(&ui, 38), w - S(&ui, 32), idle_lock, idle_choices, idle_names, NCHOICES(idle_choices));
		if (c >= 0) { idle_lock = idle_choices[c]; power_send("idle lock %d", idle_lock); }
		vui_divider(&ui, x + S(&ui, 16), y + S(&ui, 84), w - S(&ui, 32));
		vui_text(&ui, x + S(&ui, 16), y + S(&ui, 94), S(&ui, 24), "Go to sleep after", S(&ui, 15), C_TEXT, VK_SEMIBOLD, w);
		c = times(x + S(&ui, 16), y + S(&ui, 122), w - S(&ui, 32), idle_sleep, idle_choices, idle_names, NCHOICES(idle_choices));
		if (c >= 0) { idle_sleep = idle_choices[c]; power_send("idle sleep %d", idle_sleep); }
		y += 2 * S(&ui, 84) + S(&ui, 8);
		vui_text(&ui, x, y, S(&ui, 20), "Sleep waits while a sound is playing.", S(&ui, 12), C_TEXT2, VK_REGULAR, w);
		y += S(&ui, 40);
	} else {
		y = section(x, y, w, "Disk password");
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
	}
	page_h[PG_POWER] = y;
}

/* ---- About ------------------------------------------------------------------------------------------ */
/* "Voidix m16 (2026.11.24)": every kit's next.sh adds a line "GENERATION KIT DATE" to KITS_FILE once it has installed, so the
   kit of the running system is the line of the generation mounted at /usr (/proc/self/mountinfo). Generations made before
   kit m16 have no line. A service's version is its package's: the package whose file list (vx's db) holds its service file.
   The packages are read once, when the page is first shown; whether each service runs is vinit's status file, read at most
   once a second. */
#define KITS_FILE "/var/lib/voidix/kits"
#define SVC_DIR "/usr/lib/voidix/services"
#define VX_DB "/usr/lib/vx/db"

struct svc { char name[32], pkg[48], ver[48], state[24]; };
static struct svc *svc;                     /* grows as needed (before 2026-12-06, 32: more were not shown) */
static int nsvc, svc_cap, kit_known, services_known, run_gen = -1;
static char kit_name[48], kit_date[24], kernel_ver[96], core_ver[48], desk_ver[48];

static void pkg_version(const char *pkg, char *out, size_t n)          /* "0.30-1", or "" when not installed */
{
	out[0] = 0;
	char *t = read_all(path(VX_DB "/%s/meta", pkg));
	if (!t) return;
	char ver[40] = "", rel[16] = "";
	for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
		if (sscanf(l, "version = %39s", ver) == 1) continue;
		sscanf(l, "release = %15s", rel);
	}
	if (ver[0]) snprintf(out, n, "%s%s%s", ver, rel[0] ? "-" : "", rel);
	free(t);
}

static int svc_cmp(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void kit_load(void)                      /* the running system: its kernel, packages, generation and kit */
{
	if (kit_known) return;
	kit_known = 1;
	struct utsname u;
	snprintf(kernel_ver, sizeof kernel_ver, "%s", uname(&u) == 0 ? u.release : "unknown");
	pkg_version("voidix-core", core_ver, sizeof core_ver);
	pkg_version("voidix-desktop", desk_ver, sizeof desk_ver);
	/* the running generation */
	char *mi = read_all(path("/proc/self/mountinfo"));
	if (mi) {
		for (char *l = strtok(mi, "\n"); l; l = strtok(NULL, "\n")) {
			char src[300], dst[300];
			int g;
			if (sscanf(l, "%*d %*d %*s %299s %299s", src, dst) == 2 && !strcmp(dst, "/usr") &&
			    sscanf(src, "/var/lib/vx/generations/%d", &g) == 1) run_gen = g;
		}
		free(mi);
	}
	char *k = read_all(path(KITS_FILE));
	if (k) {
		for (char *l = strtok(k, "\n"); l; l = strtok(NULL, "\n")) {
			int g;
			char kn[48], kd[24];
			if (sscanf(l, "%d %47s %23s", &g, kn, kd) == 3 && g == run_gen) {   /* the last line for it wins */
				snprintf(kit_name, sizeof kit_name, "%s", kn);
				snprintf(kit_date, sizeof kit_date, "%s", kd);
				for (char *d = kit_date; *d; d++) if (*d == '-') *d = '.';
			}
		}
		free(k);
	}
}

static void services_load(void)                 /* the services and the package each comes from */
{
	if (services_known) return;
	services_known = 1;
	DIR *d = opendir(path(SVC_DIR));
	struct dirent *e;
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		struct svc *g = vk_grow(svc, &svc_cap, nsvc + 1, sizeof *svc);
		if (!g) break;
		svc = g;
		snprintf(svc[nsvc].name, sizeof svc[0].name, "%.31s", e->d_name);
		svc[nsvc].pkg[0] = svc[nsvc].ver[0] = svc[nsvc].state[0] = 0;
		nsvc++;
	}
	if (d) closedir(d);
	if (nsvc > 1) qsort(svc, (size_t)nsvc, sizeof svc[0], svc_cmp);
	DIR *db = opendir(path(VX_DB));
	while (db && (e = readdir(db))) {
		if (e->d_name[0] == '.') continue;
		char *f = read_all(path(VX_DB "/%s/files", e->d_name));
		if (!f) continue;
		static const char in[] = "\tusr/lib/voidix/services/";
		for (char *q = f; (q = strstr(q, in)); ) {
			q += sizeof in - 1;
			size_t l = strcspn(q, "\n");
			for (int i = 0; i < nsvc; i++) {
				if (svc[i].pkg[0] || strlen(svc[i].name) != l || memcmp(svc[i].name, q, l)) continue;
				snprintf(svc[i].pkg, sizeof svc[0].pkg, "%.47s", e->d_name);
				pkg_version(e->d_name, svc[i].ver, sizeof svc[0].ver);
			}
		}
		free(f);
		int missing = 0;
		for (int i = 0; i < nsvc; i++) if (!svc[i].pkg[0]) missing++;
		if (!missing) break;
	}
	if (db) closedir(db);
}

static void about_states(void)                  /* vinit's status file: "NAME STATE... PID RESTARTS ABOUT" */
{
	static long long read_at;
	long long now = vwin_now_ms();
	if (read_at && now - read_at < 1000) return;
	read_at = now;
	for (int i = 0; i < nsvc; i++) snprintf(svc[i].state, sizeof svc[0].state, "not started");
	char *t = read_all(path("/run/vinit/status"));
	if (!t) { for (int i = 0; i < nsvc; i++) svc[i].state[0] = 0; return; }
	for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
		char name[32], st[24], st2[24];
		int n = sscanf(l, "%31s %23s %23s", name, st, st2);
		if (n < 2) continue;
		for (int i = 0; i < nsvc; i++)
			if (!strcmp(svc[i].name, name)) {
				if (n == 3 && !strcmp(st, "on") && !strcmp(st2, "demand")) snprintf(svc[i].state, sizeof svc[0].state, "on demand");
				else snprintf(svc[i].state, sizeof svc[0].state, "%s", st);
			}
	}
	free(t);
}

static void draw_about(int x, int y, int w)
{
	kit_load();
	services_load();
	about_states();
	char t[160];
	/* the system */
	y = section(x, y, w, "System");
	int rowh = S(&ui, 40), rows = 4;
	card(x, y, w, S(&ui, 64) + (rows - 1) * rowh);
	vk_icon(ui.cv,VK_ICON_INFO,VX(&ui,x+S(&ui,17)),VY(&ui,y+S(&ui,17)),S(&ui,30),C_LIGHT);
	if (kit_name[0]) snprintf(t, sizeof t, "Voidix %s", kit_name);
	else snprintf(t, sizeof t, "Voidix");
	vui_text(&ui, x + S(&ui, 60), y + S(&ui, 10), S(&ui, 28), t, S(&ui, 20), C_TEXT, VK_SEMIBOLD, w - S(&ui, 76));
	if (run_gen >= 0) {
		if (kit_name[0]) snprintf(t, sizeof t, "Generation %d    ·    Installed %s", run_gen, kit_date);
		else snprintf(t, sizeof t, "System generation %d (installed by a kit older than m16, which did not record its name)", run_gen);
	} else snprintf(t, sizeof t, "System generation unknown");
	vui_text(&ui, x + S(&ui, 60), y + S(&ui, 38), S(&ui, 20), t, S(&ui, 12), C_TEXT2, VK_REGULAR, w - S(&ui, 76));
	int ry = y + S(&ui, 64);
	const char *lab[3] = { "Kernel", "voidix-core", "voidix-desktop" };
	const char *val[3] = { kernel_ver, core_ver[0] ? core_ver : "not installed", desk_ver[0] ? desk_ver : "not installed" };
	for (int i = 0; i < 3; i++, ry += rowh) {
		vui_divider(&ui, x + S(&ui, 16), ry, w - S(&ui, 32));
		vui_text(&ui, x + S(&ui, 16), ry, rowh, lab[i], S(&ui, 14), C_TEXT, VK_REGULAR, w / 2);
		int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 14), val[i]);
		vui_text(&ui, x + w - S(&ui, 16) - tw, ry, rowh, val[i], S(&ui, 14), C_TEXT, VK_SEMIBOLD, w / 2);
	}
	y = ry + S(&ui, 24);
	/* the services */
	y = section(x, y, w, "Services");
	if (!nsvc) {
		vui_text(&ui, x, y, S(&ui, 22), "No services found.", S(&ui, 13), C_TEXT2, VK_REGULAR, w);
		page_h[PG_ABOUT] = y + S(&ui, 40);
		return;
	}
	int sh = S(&ui, 40), c1 = x + S(&ui, 16), c2 = x + w * 30 / 100, c3 = x + w * 62 / 100;
	card(x, y, w, (nsvc + 1) * sh);
	vui_text(&ui, c1, y, sh, "Service", S(&ui, 12), C_TEXT2, VK_SEMIBOLD, c2 - c1);
	vui_text(&ui, c2, y, sh, "Version (package)", S(&ui, 12), C_TEXT2, VK_SEMIBOLD, c3 - c2);
	vui_text(&ui, c3, y, sh, "State", S(&ui, 12), C_TEXT2, VK_SEMIBOLD, x + w - c3);
	for (int i = 0; i < nsvc; i++) {
		int sy = y + (i + 1) * sh;
		vui_divider(&ui, x + S(&ui, 16), sy, w - S(&ui, 32));
		vui_text(&ui, c1, sy, sh, svc[i].name, S(&ui, 14), C_TEXT, VK_SEMIBOLD, c2 - c1 - S(&ui, 8));
		if (svc[i].pkg[0]) snprintf(t, sizeof t, "%s (%s)", svc[i].ver, svc[i].pkg);
		else snprintf(t, sizeof t, "unknown");
		vui_text(&ui, c2, sy, sh, t, S(&ui, 13), C_TEXT2, VK_REGULAR, c3 - c2 - S(&ui, 8));
		int run = !strcmp(svc[i].state, "running");
		vui_text(&ui, c3, sy, sh, svc[i].state[0] ? svc[i].state : "unknown", S(&ui, 13), run ? C_LIGHT : C_TEXT2, VK_REGULAR, x + w - c3 - S(&ui, 16));
	}
	y += (nsvc + 1) * sh + S(&ui, 24);
	page_h[PG_ABOUT] = y;
}

/* ---- Updates ---------------------------------------------------------------------------------------- */

/* The page only shows /run/vupdate/status and starts vupdate (core/update), which goes on when this window is closed. It looks for an
   update when the page is opened, never by itself. */
#include "para.h"
#define UP_STATUS "/run/vupdate/status"

static struct {
	char state[16], name[48], date[24], kernel[32], step[80], heat[24], note[240], error[240], news[12][160];
	char fits[160];                              /* new parts of the PC that Voidix gets fitted to */
	long long size;
	int programs, percent, pid, nnews, only_fits; /* only_fits: there is no newer Voidix, only that */
} up;
static long long up_asked, up_read;                  /* when this window last started vupdate, and read its status */
static pid_t up_child;

static int up_busy(void) { return !strcmp(up.state, "checking") || !strcmp(up.state, "working"); }

static void up_load(void)
{
	memset(&up, 0, sizeof up);
	up_read = vwin_now_ms();
	if (up_child > 0 && waitpid(up_child, NULL, WNOHANG) == up_child) up_child = 0;
	char *t = read_all(path(UP_STATUS));
	if (!t) return;
	for (char *l = strtok(t, "\n"); l; l = strtok(NULL, "\n")) {
		char *v = strchr(l, ' ');
		if (!v) continue;
		*v++ = 0;
#define TEXT(k) if (!strcmp(l, #k)) { snprintf(up.k, sizeof up.k, "%s", v); continue; }
		TEXT(state) TEXT(name) TEXT(date) TEXT(kernel) TEXT(step) TEXT(heat) TEXT(note) TEXT(error) TEXT(fits)
#undef TEXT
		if (!strcmp(l, "size")) up.size = atoll(v);
		else if (!strcmp(l, "programs")) up.programs = atoi(v);
		else if (!strcmp(l, "only-fits")) up.only_fits = 1;
		else if (!strcmp(l, "progress")) up.percent = atoi(v);
		else if (!strcmp(l, "pid")) up.pid = atoi(v);
		else if (!strcmp(l, "news") && up.nnews < 12) snprintf(up.news[up.nnews++], sizeof up.news[0], "%s", v);
	}
	free(t);
	/* A status without its program: the computer was switched off, or the program was stopped. */
	if (up_busy() && up.pid > 0 && kill(up.pid, 0) && errno == ESRCH) {
		snprintf(up.error, sizeof up.error, "The update was stopped before it was ready. Nothing is damaged: start it again.");
		snprintf(up.state, sizeof up.state, "failed");
	}
}

static void up_start(const char *what)
{
	if (up_child > 0) return;
	pid_t pid = fork();
	if (pid < 0) return;
	if (!pid) {
		const char *prog = getenv("VSETTINGS_VUPDATE");
		execl(prog ? prog : "/usr/bin/vupdate", "vupdate", "start", what, (char *)NULL);
		_exit(127);
	}
	up_child = pid;
	up_asked = vwin_now_ms();
	snprintf(up.state, sizeof up.state, "%s", !strcmp(what, "check") ? "checking" : "working");
	up.pid = 0;
	up_read = up_asked;                              /* its own status is there a moment later */
	vwin_redraw(win);
}

static const char *up_bytes(char *b, size_t n, long long v)
{
	if (v >= 1000000) snprintf(b, n, "%lld MB", (v + 500000) / 1000000);
	else snprintf(b, n, "%lld KB", (v + 999) / 1000);
	return b;
}

static void draw_updates(int x, int y, int w)
{
	long long now = vwin_now_ms();
	kit_load();
	int live = access(LIVE_FILE, F_OK) == 0;
	if (!up_read || (up_busy() && now - up_read >= 250) || (up_child > 0 && now - up_read >= 250)) up_load();
	if (!live && !up_asked && !up_busy() && strcmp(up.state, "restart")) up_start("check");

	char head[120], line[240] = "", b[32];
	const char *button = NULL, *what = "check";
	int kind = 0, work = !strcmp(up.state, "working");
	if (live) {
		snprintf(head, sizeof head, "Voidix from the USB stick");
		snprintf(line, sizeof line, "Updates are for an installed Voidix.");
	} else if (!strcmp(up.state, "available") && up.only_fits) {
		snprintf(head, sizeof head, "New in your computer");
		snprintf(line, sizeof line, "%s    ·    %s to download", up.fits, up_bytes(b, sizeof b, up.size));
		button = "Fit Voidix"; what = "install"; kind = 1;
	} else if (!strcmp(up.state, "available")) {
		snprintf(head, sizeof head, "Voidix %s is ready", up.name);
		snprintf(line, sizeof line, "%s to download", up_bytes(b, sizeof b, up.size));
		button = "Update now"; what = "install"; kind = 1;
	} else if (work) {
		if (up.only_fits) snprintf(head, sizeof head, "Fitting Voidix to your computer");
		else snprintf(head, sizeof head, up.name[0] ? "Updating to Voidix %s" : "Updating", up.name);
		snprintf(line, sizeof line, "%s", up.step[0] ? up.step : "Starting");
	} else if (!strcmp(up.state, "restart")) {
		if (up.only_fits) snprintf(head, sizeof head, "Voidix fits your computer again");
		else snprintf(head, sizeof head, "Voidix %s is installed", up.name);
		snprintf(line, sizeof line, "It starts at the next restart.");
		button = "Restart"; what = NULL; kind = 1;
	} else if (!strcmp(up.state, "failed")) {
		snprintf(head, sizeof head, "That did not work");
		button = "Try again";
	} else if (!strcmp(up.state, "uptodate")) {
		snprintf(head, sizeof head, "Voidix is up to date");
		if (kit_name[0]) snprintf(line, sizeof line, "Version %s", kit_name);
		else snprintf(line, sizeof line, "Version %s", up.name);
		button = "Look again";
	} else {
		snprintf(head, sizeof head, "Looking for updates");
		if (kit_name[0]) snprintf(line, sizeof line, "This is Voidix %s", kit_name);
	}

	mark_setting("Updates", y);
	int p = S(&ui, 16), h = S(&ui, work ? 96 : 72), bw = S(&ui, 124), tx = x + S(&ui, 60), tw = x + w - tx - p - (button ? bw + p : 0);
	card(x, y, w, h);
	vk_icon(ui.cv, VK_ICON_DOWNLOAD, VX(&ui, x + S(&ui, 17)), VY(&ui, y + S(&ui, 21)), S(&ui, 30), C_LIGHT);
	vui_text(&ui, tx, y + S(&ui, line[0] ? 13 : 22), S(&ui, 28), head, S(&ui, 18), C_TEXT, VK_SEMIBOLD, tw);
	vui_text(&ui, tx, y + S(&ui, 41), S(&ui, 20), line, S(&ui, 13), C_TEXT2, VK_REGULAR, tw);
	if (button && vui_button(&ui, R(x + w - p - bw, y + (h - S(&ui, 38)) / 2, bw, S(&ui, 38)), button, kind, up_child <= 0 && (what || power_fd >= 0))) {
		if (what) up_start(what);
		else power_send("ask reboot");
	}
	if (work) {
		char t[80];
		int by = y + S(&ui, 74), bh = S(&ui, 4), full = x + w - p - tx, done = full * (up.percent > 100 ? 100 : up.percent) / 100;
		vk_rrect(ui.cv, (float)VX(&ui, tx), (float)VY(&ui, by), (float)full, (float)bh, (float)bh / 2, C_LINE);
		if (done >= bh) vk_rrect(ui.cv, (float)VX(&ui, tx), (float)VY(&ui, by), (float)done, (float)bh, (float)bh / 2, C_LIGHT);
		int deg = atoi(up.heat);
		if (deg > 0) snprintf(t, sizeof t, strstr(up.heat, "paused") ? "%d%%    ·    Cooling down, %d °C" : "%d%%    ·    %d °C", up.percent, deg);
		else snprintf(t, sizeof t, "%d%%", up.percent);
		int l = vk_text_width(ui.font, VK_REGULAR, S(&ui, 13), t);
		vui_text(&ui, x + w - p - l, y + S(&ui, 41), S(&ui, 20), t, S(&ui, 13), C_TEXT2, VK_REGULAR, l + S(&ui, 4));
	}
	y += h + S(&ui, 14);

	const char *more = !strcmp(up.state, "failed") ? up.error : work ? "You can go on working and close this window. Leave the computer switched on until it is done." : up.note;
	if (more[0] && !live) y += para(x + S(&ui, 2), y, w - S(&ui, 4), more, S(&ui, 13), !strcmp(up.state, "failed") ? C_DANGER : C_TEXT2, VK_REGULAR, 1) + S(&ui, 14);
	if (up.nnews && (work || !strcmp(up.state, "available") || !strcmp(up.state, "restart"))) {
		y = section(x, y + S(&ui, 6), w, "What is new");
		int at = y + S(&ui, 12), nh = 2 * S(&ui, 12) - S(&ui, 8);
		for (int i = 0; i < up.nnews; i++) nh += para(0, 0, w - 2 * p - S(&ui, 18), up.news[i], S(&ui, 14), 0, VK_REGULAR, 0) + S(&ui, 8);
		card(x, y, w, nh);
		for (int i = 0; i < up.nnews; i++) {
			vk_rrect(ui.cv, (float)VX(&ui, x + p), (float)VY(&ui, at + S(&ui, 8)), (float)S(&ui, 5), (float)S(&ui, 5), (float)S(&ui, 5) / 2, C_LIGHT);
			at += para(x + p + S(&ui, 18), at, w - 2 * p - S(&ui, 18), up.news[i], S(&ui, 14), C_TEXT, VK_REGULAR, 1) + S(&ui, 8);
		}
		y += nh + S(&ui, 14);
	}
	if (!strcmp(up.state, "available") && up.kernel[0] && strcmp(up.kernel, "no")) {
		char t[300];
		snprintf(t, sizeof t, up.only_fits ? "Your computer builds its kernel again, with the drivers for the new part. That takes about 10 to 30 minutes. "
		                                     "If it does not start, switch the computer off and on: Voidix then goes back to the old one."
		                                   : "This update has a new kernel, Linux %s. Your computer builds it for its own hardware, which takes about 10 to 30 minutes. "
		                                     "If it does not start, switch the computer off and on: Voidix then goes back to the old one.", up.kernel);
		y += para(x + S(&ui, 2), y, w - S(&ui, 4), t, S(&ui, 13), C_TEXT2, VK_REGULAR, 1) + S(&ui, 14);
	}
	if (!live && !work) y += para(x + S(&ui, 2), y, w - S(&ui, 4), "Voidix looks for updates only on this page, or when you type vupdate in Terminal. It also looks whether you changed "
	                              "a part of your computer, such as the graphics card or the processor, and gets what fits it. The version from before "
	                              "stays, and comes back by itself if a new one does not start.", S(&ui, 13), C_TEXT2, VK_REGULAR, 1) + S(&ui, 14);
	page_h[PG_UPDATES] = y + S(&ui, 10);
	if (up_busy() || up_child > 0) vwin_wake_sooner(win, now + 300);
}

struct setting { int page, tab; const char *label, *keywords; };
static const struct setting index_items[] = {
	{ PG_APPS,0,"App permissions","internet local background trusted network access" },
	{ PG_WIFI,0,"Wi-Fi","wifi wireless networks password" }, { PG_WIFI,0,"Flight mode","airplane" },
	{ PG_WIFI,0,"Saved networks","forget" }, { PG_WIFI,0,"Nearby networks","join connect" },
	{ PG_DISPLAY,0,"Brightness","screen" }, { PG_DISPLAY,0,"Screen dimming","idle timeout" },
	{ PG_DISPLAY,0,"Volume","speaker audio" }, { PG_DISPLAY,0,"Mute","speaker audio" },
	{ PG_DISPLAY,0,"Microphone","mic recording privacy input" },
	{ PG_LOOK,0,"Desktop bar","style pill taskbar dock" }, { PG_LOOK,0,"App alignment","centre centred left bar layout" },
	{ PG_LOOK,0,"Bar size","height" }, { PG_LOOK,0,"App icons","icon size scale" },
	{ PG_LOOK,0,"Opacity","transparent transparency background bar" }, { PG_LOOK,0,"Auto-hide","hide bar" },
	{ PG_LOOK,1,"Pill or bar","colour color tint" }, { PG_LOOK,1,"Bar text and icons","bar colour color" },
	{ PG_LOOK,1,"Accent","colour color" }, { PG_LOOK,1,"Menus and panels","colour color" },
	{ PG_LOOK,1,"Writer paper","theme dark light document" },
	{ PG_LOOK,2,"Window buttons","close maximise minimise colours" }, { PG_LOOK,2,"Button symbols","hover" },
	{ PG_LOOK,2,"Open apps","window size maximised" }, { PG_LOOK,2,"Corners","round square radius" },
	{ PG_LOOK,2,"Maximise","gap maximize" }, { PG_LOOK,2,"Minimise into","minimize icon" },
	{ PG_LOOK,2,"Animation","motion flow scale fade" }, { PG_LOOK,2,"Speed","animation motion" },
	{ PG_LOOK,3,"Desktop background","wallpaper picture gallery" },
	{ PG_POWER,0,"Battery","charge" }, { PG_POWER,0,"Power saver","battery energy performance" },
	{ PG_POWER,0,"Session","restart reboot shutdown power off lock sleep" },
	{ PG_POWER,0,"Lock the screen after","away idle timeout" },
	{ PG_POWER,0,"Go to sleep after","away idle timeout" },
	{ PG_POWER,1,"Disk password","unlock login security change encryption" },
	{ PG_UPDATES,0,"Updates","update upgrade version new kernel download install vupdate" },
	{ PG_ABOUT,0,"System","version release kernel kit voidix" }, { PG_ABOUT,0,"Services","version state" }
};
static char search[96];
static int search_id, results_off, result_index, follow_result;

static void navigate(int dest, int tab, const char *label)
{
	if (dest != PG_LOOK || tab != 0) {
		free(bar_art.pix);
		bar_art = (struct vk_canvas){0};
	}
	if (dest != PG_LOOK || tab != 3) thumbs_free();
	if (task[dest] != tab) scroll_off[dest] = page_h[dest] = 0;
	reveal = 1;
	page = dest;
	task[page] = tab;
	target = label;
	jumping = label != NULL;
	if (jumping) scroll_off[page] = 0;
	search[0] = confirm_id[0] = 0;
	results_off = result_index = 0;
	vui_focus(&ui,-1);
	if (page == PG_LOOK && tab == 3) pics_scan();
	if (page == PG_WIFI && wifi_fd >= 0) wifi_cmd("list");
	if (page == PG_UPDATES && !up_busy()) up_asked = up_read = 0;             /* opened: look (again) */
	vwin_redraw(win);
}

static int matches_setting(const struct setting *item)
{
	const struct destination *d = &sidebar[destination(item->page,item->tab)];
	char words[sizeof search], *rest = words, *word;
	memcpy(words,search,sizeof words);
	while ((word = strsep(&rest," "))) {
		if (*word && !strcasestr(item->label,word) && !strcasestr(item->keywords,word) &&
		    !strcasestr(d->name,word) && !strcasestr(d->group,word)) return 0;
	}
	return 1;
}

static void results(struct vui_rect area, int x, int w, int enter)
{
	const struct setting *hits[sizeof index_items / sizeof *index_items];
	int count = 0;
	for (size_t i = 0; i < sizeof index_items / sizeof *index_items; i++)
		if (matches_setting(&index_items[i])) hits[count++] = &index_items[i];
	if (result_index >= count) result_index = count ? count-1 : 0;
	int y = area.y, h = S(&ui,54);
	page_title(x,w,count ? "Search results" : "No matching settings");
	if (follow_result) {
		follow_result = 0;
		if (result_index*h < results_off) results_off = result_index*h;
		if ((result_index+1)*h > results_off+area.h) results_off = (result_index+1)*h-area.h;
	}
	vui_scroll_begin(&ui,area,count*h,&results_off);
	int chosen = enter && count ? result_index : -1;
	for (int i=0; i<count; i++, y+=h) {
		struct vui_rect r = R(x,y,w,h-S(&ui,2));
		if (vui_row(&ui,r,i==result_index,S(&ui,12))) chosen = i;
		vui_text(&ui,x+S(&ui,14),y+S(&ui,4),S(&ui,24),hits[i]->label,S(&ui,15),C_TEXT,VK_SEMIBOLD,w-S(&ui,28));
		const struct setting *hit = hits[i];
		const struct destination *d = &sidebar[destination(hit->page,hit->tab)];
		char location[96];
		snprintf(location,sizeof location,"%s  /  %s",d->group,d->name);
		vui_text(&ui,x+S(&ui,14),y+S(&ui,27),S(&ui,20),location,S(&ui,12),C_TEXT2,VK_REGULAR,w-S(&ui,28));
	}
	vui_scroll_end(&ui);
	if (chosen >= 0) navigate(hits[chosen]->page,hits[chosen]->tab,hits[chosen]->label);
}

/* Only the list moves. Its offset is independent of the content pane's touchpad rebound. */
static void draw_sidebar(int sw, int height)
{
	int top = S(&ui,96), y = top, rows[DEST_COUNT], groups[DEST_COUNT] = {0};
	int active = destination(page,task[page]);
	for (int i = 0; i < DEST_COUNT; i++) {
		if (!i || strcmp(sidebar[i].group,sidebar[i-1].group)) {
			if (i) y += S(&ui,8);
			groups[i] = y;
			y += S(&ui,VUI_SIDE_TITLE);
		}
		rows[i] = y;
		y += S(&ui,VUI_SIDE_STEP);
	}
	struct vui_rect area = R(0,top,sw,height-top);
	int total = y + S(&ui,8) - top, limit = total - area.h;
	if (vui_over(&ui,area)) { side_off += ui.scroll; ui.scroll = 0; }
	if (reveal) {
		int first = groups[active] ? groups[active] : rows[active];
		if (first - side_off < top) side_off = first - top;
		if (rows[active] + S(&ui,VUI_SIDE_STEP) - side_off > height) side_off = rows[active] + S(&ui,VUI_SIDE_STEP) - height;
		reveal = 0;
	}
	if (side_off > limit) side_off = limit;
	if (side_off < 0) side_off = 0;
	vui_slide(&ui,area,side_off,limit);
	vui_scroll_part(&ui,area,top,height,side_off);
	for (int i = 0; i < DEST_COUNT; i++) {
		const struct destination *d = &sidebar[i];
		if (groups[i]) vui_side_title(&ui,groups[i],d->group);
		if (vui_side_row(&ui,rows[i],d->icon,d->name,NULL,active == i && !*search)) navigate(d->page,d->tab,NULL);
	}
	vui_scroll_end(&ui);
	if (limit > 0) {
		int th = area.h * area.h / total, ty = top + side_off * area.h / total;
		vk_rrect(ui.cv,sw-S(&ui,7),ty,S(&ui,3),th,S(&ui,1),C_OFF);
	}
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	int sw = S(&ui, LOOK_SIDEBAR);
	vui_header(&ui, "Settings", S(&ui, PAGE_TOP));       /* the page's name moves the window too */
	vui_side(&ui, c->h);
	search_id = ui.nid;
	char previous[sizeof search];
	memcpy(previous, search, sizeof search);
	int pending = ui.focus == -2;
	if (pending) ui.focus = -1;
	int enter = vui_search(&ui,R(S(&ui,10),S(&ui,VUI_SIDE_TOP+2),sw-S(&ui,20),S(&ui,36)),search,sizeof search,"Search","Ctrl+F");
	if (pending && ui.focus < 0) ui.focus = -2;
	if (strcmp(previous,search)) {
		results_off = result_index = 0;
		if (!*previous != !*search) vwin_redraw(win);
	}
	reveal_strip = R(0,0,0,0);
	draw_sidebar(sw,c->h);
	/* the page, in a scroll area under its name */
	struct vui_rect area = R(sw + S(&ui, 1), S(&ui, PAGE_TOP), c->w - sw - S(&ui, 1), c->h - S(&ui, PAGE_TOP));

	int margin = S(&ui,c->w < S(&ui,760) ? 16 : PAD);
	int cx, cw = area.w - 2 * margin;
	if (cw > S(&ui, 760)) cw = S(&ui, 760);
	cx = area.x + (area.w - cw) / 2;
	if (*search) { results(area,cx,cw,enter == 1); vui_end(&ui); return; }
	page_title(cx, cw, sidebar[destination(page,task[page])].name);
	int cy = area.y + S(&ui, 6);
	vui_scroll_begin(&ui, area, page_h[page], &scroll_off[page]);
	target_x = cx - S(&ui, 9);
	target_top = area.y;
	switch (page) {
	case PG_APPS: draw_apps(cx, cy, cw); break;
	case PG_WIFI: draw_wifi(cx, cy, cw); break;
	case PG_DISPLAY: draw_display(cx, cy, cw); break;
	case PG_POWER: draw_power(cx, cy, cw); break;
	case PG_LOOK: draw_look(cx, cy, cw); break;
	case PG_ABOUT: draw_about(cx, cy, cw); break;
	case PG_UPDATES: draw_updates(cx, cy, cw); break;
	}
	vui_scroll_end(&ui);
	page_h[page] -= area.y;                              /* the name stays outside the scrolling content */
	if (jumping) {
		jumping = 0;
		scroll_off[page] = target_top - area.y;
		vui_end(&ui);
		vwin_redraw(win);
		return;
	}
	/* a thin scroll bar */
	if (page_h[page] > area.h) {
		int th = (int)((long long)area.h * area.h / page_h[page]), ty = (int)((long long)scroll_off[page] * area.h / page_h[page]);
		vk_rrect(c, (float)(area.x + area.w - S(&ui, 8)), (float)(area.y + ty + S(&ui, 2)), (float)S(&ui, 4), (float)(th - S(&ui, 4)), (float)S(&ui, 2), C_OFF);
	}
	vui_end(&ui);
}

/* ---- window callbacks ------------------------------------------------------------------------------------------------- */

static void on_pointer(struct vwin *w, int what, int x, int y, int button) {
	int over = vui_over(&ui,reveal_strip);
	vui_pointer(&ui, what, x, y, button);
	if (over != vui_over(&ui,reveal_strip)) vwin_redraw(w);
	if (what == VW_PTR_UP || what == VW_PTR_LEAVE) look_flush();
}
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; vui_scroll(&ui, dy); }
static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	if ((mods & VW_CTRL) && code == KEY_F) {
		vui_focus(&ui,search_id);
		ui.anchor = 0; ui.cursor = (int)strlen(search);
		return;
	}
	if (ui.focus == search_id && *search && (code == KEY_DOWN || code == KEY_UP)) {
		follow_result = 1;
		result_index += code == KEY_DOWN ? 1 : -1;
		if (result_index < 0) result_index = 0;
		vwin_redraw(win);
	}
	if (ui.focus < 0 && (mods & VW_CTRL) && code == KEY_W) { vwin_quit(win); return; }
	vui_key(&ui, code, ch, mods);
}
static void on_resized(struct vwin *w) { ui.s = w->scale; reveal = 1; }
static long long quit_at;
static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { look_flush(); vwin_quit(win); return; }
	if (look_dirty && now - look_written >= 150) look_flush();
	int power = power_fd >= 0, wifi = wifi_fd >= 0;
	if (!power && now >= power_retry) power_connect();
	if (!wifi && now >= wifi_retry) wifi_connect();
	if (power != (power_fd >= 0) || wifi != (wifi_fd >= 0) || page == PG_UPDATES) vwin_redraw(win);
	long long next = quit_at;
	if (power_fd < 0 && (!next || power_retry < next)) next = power_retry;
	if (wifi_fd < 0 && (!next || wifi_retry < next)) next = wifi_retry;
	if (look_dirty && (!next || look_written + 150 < next)) next = look_written + 150;
	if (next) vwin_wake_at(win, next);
}
static void on_focus(struct vwin *w, int has) { (void)w; if (has) { apps_known = 0; if (look_loaded && page == PG_LOOK && task[PG_LOOK] == 3) pics_scan(); ui.blink0 = vwin_now_ms(); } vwin_redraw(win); }

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (getenv("VSETTINGS_ROOT")) root = getenv("VSETTINGS_ROOT");
	int shot = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--page") && i + 1 < argc) page = (unsigned)atoi(argv[++i]) % PG_COUNT;
		else if (!strcmp(argv[i], "--secs") && i + 1 < argc) shot = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--pick") && i + 1 < argc) { pick = atoi(argv[++i]); task[PG_LOOK] = 3; }
	}
	win = vwin_create("Settings", "settings", LOOK_WIDTH(640), 640, 640, 420, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	vwin_page(win);
	ui.rows_ok = 1;                    /* a hover or a caret blink redraws only its rows (review 2026-12-06) */
	power_connect();
	wifi_connect();
	if (shot) { quit_at = vwin_now_ms() + shot * 1000L; vwin_wake_at(win, quit_at); }
	vwin_redraw(win);
	vwin_run(win);
	look_flush();
	free(bar_art.pix);
	vwin_destroy(win);
	return 0;
}
