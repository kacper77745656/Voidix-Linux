/* Installer: puts Voidix on a PC, from the live system on the USB stick (2026-12-25). It only asks and shows; the work is
   done by vinstall (/usr/lib/voidix/install/vinstall, another one with VINSTALL=PATH for tests):
     vinstall last       if the PC went off during the last installation: PERCENT STEP HEAT HOTTEST, with tabs between
     vinstall hardware   lines KIND NAME DRIVER STATE, with tabs between them (STATE: ok, nodriver)
     vinstall rescan     looks for the devices again
     vinstall disks      lines DEV SIZE_BYTES MODEL KIND CONTENT FLAG (FLAG: ok, stick, small, readonly)
     vinstall install    reads key=value lines (disk, size, model, password, timezone, wifi) from its input and prints
                         "step N TOTAL TEXT", "progress PERCENT" (of the whole), "log TEXT", then "done" or "failed TEXT"
   Pages: Welcome, Your PC, Disk, Your settings, Confirm, Installing, and Installed or Failed. No disk is chosen before the
   person chooses one, and nothing is written before ERASE was typed.

   The password is in `secret` (locked in memory, never on a command line) until vinstall has it, then it is wiped, and so are
   the keys it was typed with.

   Every control works with the mouse and with the keyboard. vui only gives keys to text fields, so this app has its own focus:
   each control has a number (K_...), `foc` is the one the keys go to, `order` the ones in the last picture. Keys wait in a queue
   and are handled in order by the picture: letters typed right before Tab still belong to the field they were typed in. */
#define _GNU_SOURCE
#include "vui.h"
#include "vk_grow.h"
#include "keyboard.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/pidfd.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define BACKEND "/usr/lib/voidix/install/vinstall"
#define PASSWORD_MIN 8
#define OUT_MAX (1 << 20)            /* more than this from a scan is not read */
#define LOG_LINES 4000               /* the newest lines of the installation that are kept */
#define COLUMN 720                   /* the widest the text gets */

enum { P_WELCOME, P_PC, P_DISK, P_SETUP, P_CONFIRM, P_RUN, P_DONE, P_FAILED };

/* The numbers of the controls; rows of lists have the numbers from K_DISK and K_ZONE on. */
enum { K_NONE = -1, K_NEXT = 1000, K_BACK = 1010, K_AGAIN = 1020, K_PW1 = 1030, K_SHOW = 1040, K_PW2 = 1050, K_ZONES = 1060,
       K_WIFI = 1070, K_ERASE = 1080, K_DETAILS = 1090, K_CLOSE = 1100, K_FIND = 1110, K_CANCEL = 1120, K_UK = 1130, K_US = 1140, K_DISK = 2000, K_ZONE = 4000 };

struct device { char kind[16], name[160], driver[64]; int missing; };
struct disk { char dev[64], raw_model[160], model[160], kind[32], content[200], flag[16]; long long size; };
struct zone { char name[64], label[64], country[64]; };

/* A run of vinstall. It has ended when its output is at its end and the process is gone. */
struct job {
	pid_t pid;                       /* 0: none */
	int out, pidfd, eof, gone, status;
	char *buf;
	size_t len;
	int cap;
	void (*got)(struct job *);       /* new output (buf, len), or NULL: only at the end */
	void (*end)(struct job *);
};

static struct vwin *win;
static struct vui ui;
static int page, body_h[P_FAILED + 1], off[P_FAILED + 1];

static struct job scan, work;
static struct device *devices;
static int ndevices, devices_cap, rescanning, pc_known;
static struct disk *disks;
static int ndisks, disks_cap, chosen = -1, disks_known;
static char scan_error[200];

static struct secret {               /* never swapped out, wiped by forget() */
	char pw[2][256];                 /* the password, twice */
	char msg[2048];                  /* what vinstall is told */
	struct { unsigned code; uint32_t ch; int mods; } queue[256];      /* keys that wait for the next picture */
} *secret;
static int nqueue;
static int pw_shown;
static struct zone *zones;
static int nzones, zones_cap, zone_i = -1;
static int picking, zone_sel, zone_off, *zone_list, zone_n, zone_list_cap;       /* the list of time zones is open */
static char zone_find[64];
static char wifi_name[100];
static int wifi_saved, wifi_keep = 1;
static int us;                       /* the keyboard: US, not UK */
static struct job before;            /* `vinstall last` */
static char went_off[300];           /* the last installation ended with the PC going off: what is known about it */
static int heat, heat_paused;        /* the processor, in degrees; 0: not known */
static char typed[16];               /* on the Confirm page */

static int step_n, step_total, percent, said_done, details, log_end = 1;
static char step_text[200], failed_text[400];
static char **lines;
static int nlines, log_off;
static char part[1024];              /* a line that is not complete yet */
static size_t part_n;
static long long redraw_at;

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* ---- the focus ------------------------------------------------------------------------------------------------------------------ */

static int foc = K_NONE, ring, to_primary, moved, act = K_NONE, primary = K_NONE;      /* act: the control Enter or Space pressed */
static struct { int k, field; } order[600];
static int norder, live = 1;         /* live 0: a page under an open list, only looked at */
static struct vui_rect area;         /* the scrolled part of the page, while it is drawn */
static int *area_off;

static int is_field(int k)
{
	for (int i = 0; i < norder; i++) if (order[i].k == k) return order[i].field;
	return 0;
}

static void go(int k) { foc = k; moved = 1; }

static void step_focus(int d)
{
	int at = -1;
	for (int i = 0; i < norder; i++) if (order[i].k == foc) at = i;
	if (norder) go(order[at < 0 ? (d > 0 ? 0 : norder - 1) : (at + d + norder) % norder].k);
}

/* A control of this picture; its number is also vui's. 1: the keyboard pressed it. */
static int note(int k, struct vui_rect r, int field)
{
	ui.nid = k;
	if (!live) return 0;
	if (norder < (int)(sizeof order / sizeof *order)) { order[norder].k = k; order[norder++].field = field; }
	if (foc == k && moved) {
		moved = 0;
		if (area_off) {                                       /* bring it into view */
			int top = r.y - *area_off, m = S(&ui, 12), was = *area_off;
			if (top < area.y + m) *area_off = r.y - area.y - m;
			else if (top + r.h > area.y + area.h - m) *area_off = r.y + r.h + m - area.y - area.h;
			if (*area_off < 0) *area_off = 0;
			if (*area_off != was) vwin_redraw(win);
		}
	}
	if (act != k) return 0;
	act = K_NONE;
	return 1;
}

static void show_focus(int k, struct vui_rect r, int radius)
{
	if (!live || foc != k || !ring) return;
	int g = S(&ui, 3);
	vk_rrect_border(ui.cv, (float)(VX(&ui, r.x) - g), (float)(VY(&ui, r.y) - g), (float)(r.w + 2 * g), (float)(r.h + 2 * g),
	                (float)(radius + g), (float)S(&ui, 2), 0, C_LIGHT);
}

static int clicked(int k, int mouse, int keys)
{
	if (mouse && live) { foc = k; ring = 0; }
	return (mouse || keys) && live;
}

/* kind as vui_button's; the accent and the red button are the page's main one: Enter presses it when nothing has the focus. */
static int button(int k, struct vui_rect r, const char *text, int kind, int enabled)
{
	int keys = 0;
	if (enabled) {
		if (kind && live) { primary = k; if (to_primary) { to_primary = 0; go(k); } }
		keys = note(k, r, 0);
	} else ui.nid = k;
	int c = clicked(k, vui_button(&ui, r, text, kind, enabled), keys);
	if (enabled) show_focus(k, r, S(&ui, 11));
	return c;
}

static int row(int k, struct vui_rect r, int selected, int radius)
{
	int keys = note(k, r, 0), c = clicked(k, vui_row(&ui, r, selected, (float)radius), keys);
	show_focus(k, r, radius);
	return c;
}

/* One of a few buttons of which one is chosen. */
static int choice(int k, struct vui_rect r, const char *text, int on)
{
	int c = row(k, r, on, S(&ui, 11)), w = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 14), text);
	vk_soft_border(ui.cv, (float)VX(&ui, r.x), (float)VY(&ui, r.y), (float)r.w, (float)r.h, (float)S(&ui, 11), S(&ui, 1), 0, on ? C_ACCENT : C_BORDER);
	vui_text(&ui, r.x + (r.w - w) / 2, r.y, r.h, text, S(&ui, 14), on ? C_TEXT : C_TEXT2, VK_SEMIBOLD, r.w);
	return c;
}

static int toggle(int k, int x, int y, int on)
{
	struct vui_rect r = R(x, y, S(&ui, 44), S(&ui, 24));
	int keys = note(k, r, 0), c = clicked(k, vui_toggle(&ui, x, y, on, 1), keys);
	show_focus(k, r, S(&ui, 12));
	return c;
}

static int field(int k, struct vui_rect r, char *buf, size_t cap, int password, const char *hint, int search)
{
	note(k, r, 1);
	if (live && foc == k && ui.focus != k) { vui_focus(&ui, k); ui.cursor = ui.anchor = (int)strlen(buf); }
	if (foc != k && ui.focus == k) ui.focus = -1;
	int e = search ? vui_search(&ui, r, buf, cap, hint, NULL) : vui_field(&ui, r, buf, cap, password, hint);
	if (ui.focus == k) foc = k;
	else if (live && foc == k) foc = K_NONE;                       /* a click somewhere else */
	return e;
}

static void open_page(int p)
{
	page = p;
	off[p] = 0;
	foc = K_NONE;
	ui.focus = -1;
	to_primary = 1;
	vwin_redraw(win);
}

/* ---- words ---------------------------------------------------------------------------------------------------------------------- */

/* Text from another program, made fit to draw: no control characters, no broken UTF-8. */
static void clean(char *s)
{
	char *o = s;
	for (unsigned char *p = (unsigned char *)s; *p; ) {
		int n = *p < 0x80 ? 1 : *p >= 0xc2 && *p < 0xe0 ? 2 : (*p & 0xf0) == 0xe0 ? 3 : *p >= 0xf0 && *p < 0xf5 ? 4 : 0;
		for (int i = 1; i < n; i++) if ((p[i] & 0xc0) != 0x80) n = 0;
		if (!n) { *o++ = '?'; p++; continue; }
		if (n == 1) *o++ = *p < 32 || *p == 127 ? ' ' : (char)*p;
		else { memmove(o, p, (size_t)n); o += n; }
		p += n;
	}
	*o = 0;
}

static const char *bytes(long long n, char *b, size_t cap)
{
	if (n >= 999500000000) snprintf(b, cap, "%.1f TB", (double)n / 1e12);
	else if (n >= 999500000) snprintf(b, cap, "%lld GB", (n + 500000000) / 1000000000);
	else snprintf(b, cap, "%lld MB", (n + 500000) / 1000000);
	return b;
}

static int para(int x, int y, int w, const char *t, int px, uint32_t col, int weight, int draw)      /* returns its height */
{
	int lh = px * 3 / 2, n = 0;
	char line[600];
	while (*t) {
		size_t fit = 0, i = 0;
		while (t[i]) {
			size_t e = i;
			while (t[e] == ' ') e++;
			while (t[e] && t[e] != ' ') e++;
			if (e >= sizeof line) { if (!fit) fit = sizeof line - 1; break; }
			memcpy(line, t, e);
			line[e] = 0;
			if (vk_text_width(ui.font, weight, px, line) > w && fit) break;
			fit = i = e;
		}
		memcpy(line, t, fit);
		line[fit] = 0;
		if (draw) vui_text(&ui, x, y + n * lh, lh, line, px, col, weight, w);
		n++;
		t += fit;
		while (*t == ' ') t++;
	}
	return n * lh;
}

static int words(int x, int y, int w, const char *t, uint32_t col) { return para(x, y, w, t, S(&ui, 14), col, VK_REGULAR, 1); }

/* An icon and a text on a card of their own. */
static int notice(int x, int y, int w, int icon, const char *t, uint32_t col)
{
	int p = S(&ui, 16), i = S(&ui, 20), tw = w - 2 * p - i - S(&ui, 12), h = para(0, 0, tw, t, S(&ui, 14), 0, VK_REGULAR, 0) + 2 * S(&ui, 13);
	vui_card(&ui, R(x, y, w, h));
	vk_icon(ui.cv, icon, VX(&ui, x + p), VY(&ui, y + S(&ui, 13)), i, col);
	words(x + p + i + S(&ui, 12), y + S(&ui, 13), tw, t, col);
	return h;
}

/* ---- vinstall ------------------------------------------------------------------------------------------------------------------- */

static void job_free(struct job *j)
{
	if (j->out >= 0) { vwin_unwatch_fd(win, j->out); close(j->out); }
	if (j->pidfd >= 0) { vwin_unwatch_fd(win, j->pidfd); close(j->pidfd); }
	j->out = j->pidfd = -1;
	free(j->buf);
	j->buf = NULL;
	j->len = 0;
	j->cap = 0;
	j->pid = 0;
}

static void job_step(struct job *j)
{
	if (!j->eof || !j->gone) return;
	void (*end)(struct job *) = j->end;
	end(j);                                                        /* (reads buf and status) */
}

static void job_read(struct vwin *w, int fd, void *ud)
{
	(void)w;
	struct job *j = ud;
	char b[8192];
	if (fd != j->out) return;
	for (int k = 0; k < 16; k++) {                                 /* (a flood of output must not keep the window from drawing) */
		ssize_t n = read(fd, b, sizeof b);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == EAGAIN && !j->gone) return;
		if (n <= 0) {                                              /* (gone: a helper it left behind may keep the pipe open) */
			j->eof = 1;
			vwin_unwatch_fd(win, fd);
			close(fd);
			j->out = -1;
			job_step(j);
			return;
		}
		if (j->got) {
			j->buf = b;
			j->len = (size_t)n;
			j->got(j);
			j->buf = NULL;
			j->len = 0;
		} else if (j->len + (size_t)n < OUT_MAX) {
			char *g = vk_grow(j->buf, &j->cap, (int)(j->len + (size_t)n + 1), 1);
			if (!g) continue;
			j->buf = g;
			memcpy(g + j->len, b, (size_t)n);
			j->len += (size_t)n;
			g[j->len] = 0;
		}
	}
}

static void job_gone(struct vwin *w, int fd, void *ud)
{
	struct job *j = ud;
	if (fd != j->pidfd || waitpid(j->pid, &j->status, WNOHANG) != j->pid) return;
	vwin_unwatch_fd(win, fd);
	close(fd);
	j->pidfd = -1;
	j->gone = 1;
	pid_t was = j->pid;
	if (j->eof) job_step(j);
	else while (j->pid == was && j->out >= 0) job_read(w, j->out, j);      /* what is left (the end may start another one) */
}

/* Starts FILE VERB. input: what it reads (NULL: nothing); its errors then come with its output. */
static int start(struct job *j, const char *file, const char *verb, const char *input, void (*got)(struct job *), void (*end)(struct job *))
{
	if (j->pid) {                                                  /* one that still runs: ended */
		kill(-j->pid, SIGKILL);
		if (!j->gone) waitpid(j->pid, NULL, 0);
		job_free(j);
	}
	*j = (struct job){ .out = -1, .pidfd = -1, .got = got, .end = end };
	int in[2] = { -1, -1 }, out[2];
	if (pipe2(out, O_CLOEXEC)) return -1;
	if (input && pipe2(in, O_CLOEXEC)) { close(out[0]); close(out[1]); return -1; }
	pid_t pid = fork();
	if (pid == 0) {
		setpgid(0, 0);
		signal(SIGPIPE, SIG_DFL);
		int null = open("/dev/null", O_RDONLY);
		dup2(input ? in[0] : null, 0);
		dup2(out[1], 1);
		if (input) dup2(out[1], 2);
		execlp(file, file, verb, NULL);
		_exit(127);
	}
	close(out[1]);
	if (input) {
		close(in[0]);
		if (pid > 0) (void)!write(in[1], input, strlen(input));    /* (far less than a pipe holds: this does not wait) */
		close(in[1]);
	}
	if (pid < 0) { close(out[0]); return -1; }
	setpgid(pid, pid);
	j->pid = pid;
	j->out = out[0];
	fcntl(j->out, F_SETFL, O_NONBLOCK);
	j->pidfd = pidfd_open(pid, 0);
	if (j->pidfd < 0 || vwin_watch_fd(win, j->out, job_read, j) || vwin_watch_fd(win, j->pidfd, job_gone, j)) {
		kill(-pid, SIGKILL);
		waitpid(pid, NULL, 0);
		job_free(j);
		return -1;
	}
	return 0;
}

static const char *backend(void) { const char *e = getenv("VINSTALL"); return e && *e ? e : BACKEND; }

/* The next line of a job's output cut at its tabs: the number of parts, -1 at the end. */
static int next_line(char **at, char **f, int max)
{
	char *l = strsep(at, "\n");
	int n = 0;
	if (!l) return -1;
	while (l && n < max) f[n++] = strsep(&l, "\t");
	return n;
}

static void put(char *to, size_t cap, const char *s)
{
	size_t n = strnlen(s, cap - 1);
	memcpy(to, s, n);
	to[n] = 0;
	clean(to);
}

static void scan_failed(const char *what, int status)
{
	if (WIFEXITED(status) && WEXITSTATUS(status) == 127) snprintf(scan_error, sizeof scan_error, "%s did not work: the installer's program could not be started.", what);
	else snprintf(scan_error, sizeof scan_error, "%s did not work (error %d). Try again.", what, WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status));
}

static void hardware_end(struct job *j)
{
	char *at = j->buf, *f[4];
	int n, ok = WIFEXITED(j->status) && !WEXITSTATUS(j->status);
	ndevices = 0;
	while ((n = next_line(&at, f, 4)) >= 0) {
		if (n < 4 || !f[1][0]) continue;
		struct device *d = vk_grow(devices, &devices_cap, ndevices + 1, sizeof *d);
		if (!d) break;
		devices = d;
		d += ndevices++;
		put(d->kind, sizeof d->kind, f[0]);
		put(d->name, sizeof d->name, f[1]);
		put(d->driver, sizeof d->driver, f[2]);
		d->missing = strcmp(f[3], "ok") != 0;
	}
	if (!ok) scan_failed("The scan", j->status);
	else if (!ndevices) snprintf(scan_error, sizeof scan_error, "The scan found nothing. Try again.");
	job_free(j);
	pc_known = 1;
	vwin_redraw(win);
}

static void read_hardware(void)
{
	rescanning = 0;
	if (start(&scan, backend(), "hardware", NULL, NULL, hardware_end)) { snprintf(scan_error, sizeof scan_error, "The scan could not be started."); pc_known = 1; }
	vwin_redraw(win);
}

static void rescan_end(struct job *j) { job_free(j); read_hardware(); }

static void look_at_pc(int again)
{
	pc_known = 0;
	scan_error[0] = 0;
	rescanning = again;
	if (!again || start(&scan, backend(), "rescan", NULL, NULL, rescan_end)) read_hardware();
	vwin_redraw(win);
}

static void disks_end(struct job *j)
{
	char *at = j->buf, *f[6];
	int n, ok = WIFEXITED(j->status) && !WEXITSTATUS(j->status);
	ndisks = 0;
	while ((n = next_line(&at, f, 6)) >= 0) {
		if (n < 6 || !f[0][0]) continue;
		struct disk *d = vk_grow(disks, &disks_cap, ndisks + 1, sizeof *d);
		if (!d) break;
		disks = d;
		d += ndisks++;
		snprintf(d->dev, sizeof d->dev, "%s", f[0]);
		snprintf(d->raw_model, sizeof d->raw_model, "%s", f[2]);
		put(d->model, sizeof d->model, f[2][0] ? f[2] : "Disk without a name");
		put(d->kind, sizeof d->kind, f[3]);
		put(d->content, sizeof d->content, f[4]);
		snprintf(d->flag, sizeof d->flag, "%s", f[5]);
		d->size = strtoll(f[1], NULL, 10);
	}
	if (!ok) { scan_failed("Looking for disks", j->status); ndisks = 0; }
	job_free(j);
	disks_known = 1;
	vwin_redraw(win);
}

static void look_for_disks(void)
{
	disks_known = 0;
	chosen = -1;                                                   /* never chosen for the person, also not again */
	scan_error[0] = 0;
	if (start(&scan, backend(), "disks", NULL, NULL, disks_end)) { snprintf(scan_error, sizeof scan_error, "Looking for disks could not be started."); disks_known = 1; ndisks = 0; }
	vwin_redraw(win);
}

/* ---- the installation ----------------------------------------------------------------------------------------------------------- */

static void forget(void)
{
	explicit_bzero(secret, sizeof *secret);
	nqueue = 0;
	if (ui.keys) explicit_bzero(ui.keys, (size_t)ui.keys_cap * sizeof *ui.keys);
	ui.nkeys = 0;
	pw_shown = 0;
}

static void add_line(const char *s)
{
	static int cap;
	if (nlines == LOG_LINES) {
		int drop = LOG_LINES / 4;
		for (int i = 0; i < drop; i++) free(lines[i]);
		memmove(lines, lines + drop, sizeof *lines * (size_t)(nlines -= drop));
	}
	char **l = vk_grow(lines, &cap, nlines + 1, sizeof *l), *t = strdup(s);
	if (l) lines = l;
	if (!l || !t) { free(t); return; }
	clean(t);
	lines[nlines++] = t;
}

/* One line vinstall printed. 1: something that is on the page changed. */
static int told(const char *l)
{
	int n, total, at = 0;
	if (sscanf(l, "step %d %d %n", &n, &total, &at) == 2 && at && n > 0 && n <= total) {
		step_n = n;
		step_total = total;
		put(step_text, sizeof step_text, l + at);
		if ((n - 1) * 100 / total > percent) percent = (n - 1) * 100 / total;
		add_line(l + at);
		return 1;
	}
	if (sscanf(l, "progress %d", &n) == 1) {
		if (n > 100) n = 100;
		if (n <= percent) return 0;
		percent = n;
		return 1;
	}
	if (sscanf(l, "heat %d", &n) == 1) {
		int was = heat_paused;
		heat = n;
		heat_paused = strstr(l, " paused") != NULL;
		if (heat_paused != was) add_line(heat_paused ? "The processor is too hot: waiting for it to cool down" : "The processor is cooler: going on");
		return 1;
	}
	if (!strcmp(l, "done")) { said_done = 1; return 0; }
	if (!strncmp(l, "failed ", 7)) { put(failed_text, sizeof failed_text, l + 7); return 0; }
	add_line(strncmp(l, "log ", 4) ? l : l + 4);
	return details;
}

static void end_line(int *seen)
{
	part[part_n] = 0;
	if (part_n) *seen |= told(part);
	part_n = 0;
}

static void work_got(struct job *j)
{
	int seen = 0;
	for (size_t i = 0; i < j->len; i++) {
		char c = j->buf[i];
		if (c == '\n' || c == '\r') end_line(&seen);
		else if (c && part_n < sizeof part - 1) part[part_n++] = c;      /* (the rest of a very long line is left out) */
	}
	if (seen && !redraw_at) {                                      /* at most seven pictures a second, however much it says */
		redraw_at = vwin_now_ms() + 150;
		vwin_wake_sooner(win, redraw_at);
	}
}

static void work_end(struct job *j)
{
	int seen = 0, st = j->status, ok = WIFEXITED(st) && !WEXITSTATUS(st);
	end_line(&seen);
	job_free(j);
	if (ok && said_done && !failed_text[0]) { open_page(P_DONE); return; }
	if (!failed_text[0]) {
		if (WIFEXITED(st) && WEXITSTATUS(st) == 127) snprintf(failed_text, sizeof failed_text, "The installer's program could not be started. Nothing was written to the disk.");
		else snprintf(failed_text, sizeof failed_text, "The installation stopped before it was finished (error %d).", WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st));
	}
	log_end = 1;
	open_page(P_FAILED);
}

static void install(void)
{
	const struct disk *d = &disks[chosen];
	for (int i = 0; i < nlines; i++) free(lines[i]);
	nlines = log_off = step_n = step_total = percent = said_done = details = heat = heat_paused = 0;
	part_n = 0;
	log_end = 1;
	step_text[0] = failed_text[0] = 0;
	int n = snprintf(secret->msg, sizeof secret->msg, "disk=%s\nsize=%lld\nmodel=%s\npassword=%s\ntimezone=%s\nwifi=%s\nkeyboard=%s\n", d->dev, d->size, d->raw_model,
	                 secret->pw[0], zone_i >= 0 ? zones[zone_i].name : "Europe/London", wifi_saved && wifi_keep ? "keep" : "no", us ? "us" : "gb");
	int bad = n < 0 || (size_t)n >= sizeof secret->msg || start(&work, backend(), "install", secret->msg, work_got, work_end);
	forget();
	typed[0] = 0;
	if (bad) snprintf(failed_text, sizeof failed_text, "The installer's program could not be started. Nothing was written to the disk.");
	open_page(bad ? P_FAILED : P_RUN);
	if (!bad) { go(K_DETAILS); to_primary = 0; }
}

/* PERCENT STEP HEAT HOTTEST, or nothing. */
static void before_end(struct job *j)
{
	char *at = j->buf, *f[4];
	if (WIFEXITED(j->status) && !WEXITSTATUS(j->status) && j->len && next_line(&at, f, 4) == 4) {
		int p = atoi(f[0]), h = atoi(f[2]), m = atoi(f[3]), n;
		n = snprintf(went_off, sizeof went_off, "The PC went off during the last installation, at %d%%", p);
		if (*f[1]) n += snprintf(went_off + n, sizeof went_off - (size_t)n, " (%.80s)", f[1]);
		if (h > 0) snprintf(went_off + n, sizeof went_off - (size_t)n, ". The processor was at %d °C, at most %d °C before.", h, m);
		else snprintf(went_off + n, sizeof went_off - (size_t)n, ". This PC does not say how hot its processor is.");
		clean(went_off);
	}
	job_free(j);
	vwin_redraw(win);
}

/* The layout is used at once: the desktop's programs and new apps read this file. What was typed as a password goes, as the
   same keys would type something else when the PC starts. */
static void set_keyboard(int to)
{
	if (us == to) return;
	us = to;
	explicit_bzero(secret->pw, sizeof secret->pw);
	const char *file = keyboard_file();
	if (access("/run/live/stick", F_OK) && !strcmp(file, KEYBOARD_FILE)) return;      /* tried out on an installed Voidix */
	int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return;
	if (write(fd, us ? "us\n" : "gb\n", 3) != 3) fprintf(stderr, "installer: the layout could not be saved\n");
	close(fd);
}

/* After a failure: the disk is looked at again (it has changed), and everything is asked once more but the settings. */
static void try_again(void)
{
	open_page(P_DISK);
	look_for_disks();
}

static int restart_failed;
static void restart_end(struct job *j) { restart_failed = !WIFEXITED(j->status) || WEXITSTATUS(j->status); job_free(j); vwin_redraw(win); }

/* ---- the settings asked for ----------------------------------------------------------------------------------------------------- */

static size_t letters(const char *s) { size_t n = 0; for (; *s; s++) n += (*s & 0xc0) != 0x80; return n; }

/* A character of the password (its start) that the unlock screen's keyboard cannot type, or NULL. Only pasting can bring one. */
static const char *untypable(const char *s)
{
	while (*s) {
		const unsigned char *p = (const unsigned char *)s;
		int n = *p < 0x80 ? 1 : *p < 0xe0 ? 2 : *p < 0xf0 ? 3 : 4, found = 0;
		uint32_t c = n == 1 ? *p : *p & (0x7fu >> n);
		for (int i = 1; i < n; i++) { if (!p[i]) return s; c = c << 6 | (p[i] & 0x3f); }
		if (c >= 'A' && c <= 'Z') c += 32;
		for (int k = 0; k <= KEY_MAX && !found; k++) for (int m = 0; m < 3; m++) if (keyboard_row((unsigned)k, us)[m] == c) found = 1;
		if (!found) return s;
		s += n;
	}
	return NULL;
}

/* Is the password good? What to say about it goes to `say`. */
static int password_ok(const char **say, uint32_t *col)
{
	static char t[80];
	const char *a = secret->pw[0], *b = secret->pw[1];
	size_t n = letters(a);
	*col = C_TEXT2;
	if (untypable(a)) { *col = VK_RGB(LOOK_ERROR); *say = us ? "A character in it cannot be typed when the PC starts. Use what is on a US keyboard." : "A character in it cannot be typed when the PC starts. Use what is on a UK keyboard."; return 0; }
	if (n < PASSWORD_MIN) {
		if (!n) snprintf(t, sizeof t, "At least %d characters.", PASSWORD_MIN);
		else snprintf(t, sizeof t, "%zu more character%s.", PASSWORD_MIN - n, n == PASSWORD_MIN - 1 ? "" : "s");
		*say = t;
		return 0;
	}
	if (!strcmp(a, b)) { *say = "Both are the same."; return 1; }
	if (!strncmp(a, b, strlen(b))) { *say = "Type it once more."; return 0; }
	*col = VK_RGB(LOOK_ERROR);
	*say = "The two are not the same.";
	return 0;
}

static int by_label(const void *a, const void *b)
{
	const struct zone *x = a, *y = b;
	int c = strcasecmp(x->label, y->label);
	return c ? c : strcmp(x->name, y->name);
}

/* zone.tab has a zone for every country (zone1970.tab leaves out those that equal a neighbour's: no Oslo, no Amsterdam). */
static void load_zones(void)
{
	const char *dir = "/usr/share/zoneinfo";
	static char countries[676][64];
	char p[200], l[512];
	snprintf(p, sizeof p, "%s/iso3166.tab", dir);
	FILE *f = fopen(p, "re");
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		if (isupper((unsigned char)l[0]) && isupper((unsigned char)l[1]) && l[2] == '\t') put(countries[(l[0] - 'A') * 26 + l[1] - 'A'], 64, l + 3);
	}
	if (f) fclose(f);
	snprintf(p, sizeof p, "%s/zone.tab", dir);
	f = fopen(p, "re");
	if (!f) { snprintf(p, sizeof p, "%s/zone1970.tab", dir); f = fopen(p, "re"); }
	while (f && fgets(l, sizeof l, f)) {
		l[strcspn(l, "\n")] = 0;
		char *rest = l, *code = strsep(&rest, "\t"), *place = strsep(&rest, "\t"), *name = strsep(&rest, "\t");
		if (l[0] == '#' || !place || !name || strlen(name) >= sizeof zones->name) continue;
		struct zone *z = vk_grow(zones, &zones_cap, nzones + 1, sizeof *z);
		if (!z) break;
		zones = z;
		z += nzones++;
		snprintf(z->name, sizeof z->name, "%s", name);
		put(z->label, sizeof z->label, strrchr(name, '/') ? strrchr(name, '/') + 1 : name);
		for (char *c = z->label; *c; c++) if (*c == '_') *c = ' ';
		snprintf(z->country, sizeof z->country, "%s", isupper((unsigned char)code[0]) && isupper((unsigned char)code[1]) ? countries[(code[0] - 'A') * 26 + code[1] - 'A'] : "");
	}
	if (f) fclose(f);
	if (nzones) qsort(zones, (size_t)nzones, sizeof *zones, by_label);
	for (int i = 0; i < nzones; i++) if (!strcmp(zones[i].name, "Europe/London")) zone_i = i;
	zone_list = vk_grow(NULL, &zone_list_cap, nzones ? nzones : 1, sizeof *zone_list);
}

/* The zones that fit what is typed: first those whose city or country starts with it, then the ones that have it elsewhere. */
static void filter_zones(void)
{
	size_t n = strlen(zone_find);
	zone_n = zone_sel = zone_off = 0;
	for (int pass = 0; pass < (n ? 2 : 1); pass++)
		for (int i = 0; zone_list && i < nzones; i++) {
			const struct zone *z = &zones[i];
			int starts = !strncasecmp(z->label, zone_find, n) || !strncasecmp(z->country, zone_find, n);
			if (pass ? starts || (!strcasestr(z->label, zone_find) && !strcasestr(z->country, zone_find) && !strcasestr(z->name, zone_find)) : !starts) continue;
			if (i == zone_i && !n) zone_sel = zone_n;
			zone_list[zone_n++] = i;
		}
}

static const char *wifi_dir(void) { const char *e = getenv("INSTALLER_WIFI"); return e && *e ? e : "/var/lib/voidix/wifi"; }

/* vwifi's list of saved networks: name and password in hex. Only the names are looked at. */
static void read_wifi(void)
{
	char p[300], l[300], a[80];
	int n = 0;
	wifi_name[0] = 0;
	snprintf(p, sizeof p, "%s/networks", wifi_dir());
	FILE *f = fopen(p, "re");
	while (f && fgets(l, sizeof l, f)) {
		if (l[0] == '#' || sscanf(l, "%79s %*s", a) != 1) continue;
		char name[40];
		size_t m = 0;
		unsigned v;
		for (char *h = a; m < sizeof name - 1 && sscanf(h, "%2x", &v) == 1 && h[1]; h += 2) name[m++] = (char)(v ? v : '?');
		name[m] = 0;
		clean(name);
		if (!n++) snprintf(wifi_name, sizeof wifi_name, "%s", name);
	}
	explicit_bzero(l, sizeof l);
	if (f) fclose(f);
	if (n > 1) { size_t m = strlen(wifi_name); snprintf(wifi_name + m, sizeof wifi_name - m, " and %d more", n - 1); }
	wifi_saved = n;
	vwin_redraw(win);
}

static void wifi_changed(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	char b[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	while (read(fd, b, sizeof b) > 0) ;
	read_wifi();
}

/* ---- the pages ------------------------------------------------------------------------------------------------------------------ */

static int X, W, bottom;                 /* the column the page is written in; where the row of buttons starts */

static void go_on(void)
{
	if (page == P_WELCOME) { open_page(P_PC); if (!pc_known && !scan.pid) look_at_pc(0); }
	else if (page == P_PC) { open_page(P_DISK); look_for_disks(); }
	else if (page == P_DISK) { open_page(P_SETUP); go(K_PW1); to_primary = 0; }
	else if (page == P_SETUP) { pw_shown = 0; typed[0] = 0; open_page(P_CONFIRM); go(K_ERASE); to_primary = 0; }
	else if (page == P_CONFIRM) install();
}

static void go_back(void)
{
	if (page < P_PC || page > P_CONFIRM) return;
	pw_shown = 0;
	open_page(page - 1);
	if (page == P_PC && !pc_known && !scan.pid) look_at_pc(0);
	if (page == P_SETUP) { go(K_PW1); to_primary = 0; }
}

static int width_of(const char *t) { int w = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 14), t) + S(&ui, 40); return w < S(&ui, 110) ? S(&ui, 110) : w; }

/* The row of buttons at the bottom: the main one at the right, Back beside it, another one at the left. Returns which. */
static int footer(const char *main_text, int kind, int enabled, int back, const char *other, int other_k, int other_on)
{
	int y = bottom + S(&ui, 16), h = S(&ui, 38), x = X + W, hit = 0, mw = main_text ? width_of(main_text) : 0;
	vui_divider(&ui, X, bottom, W);
	if (other && button(other_k, R(X, y, width_of(other), h), other, 0, other_on)) hit = other_k;
	if (back && button(K_BACK, R(x - mw - S(&ui, 8 + 110), y, S(&ui, 110), h), "Back", 0, 1)) hit = K_BACK;
	if (main_text && button(K_NEXT, R(x - mw, y, mw, h), main_text, kind, enabled)) hit = K_NEXT;
	if (hit == K_BACK) go_back();
	return hit;
}

static int heading(const char *title, const char *text)
{
	int y = S(&ui, 66);
	vui_text(&ui, X, y, S(&ui, 36), title, S(&ui, 26), C_TEXT, VK_SEMIBOLD, W);
	y += S(&ui, 42);
	if (text) y += words(X, y, W, text, C_TEXT2);
	return y + S(&ui, 16);
}

static void body_begin(int y)
{
	area = R(X - S(&ui, 8), y, W + S(&ui, 16), bottom - y > 0 ? bottom - y : 1);
	vui_scroll_begin(&ui, area, body_h[page], &off[page]);
	area_off = &off[page];
}

static void body_end(int y)
{
	vui_scroll_end(&ui);
	area_off = NULL;
	int h = y - area.y + S(&ui, 16);
	if (h != body_h[page]) { body_h[page] = h; vwin_redraw(win); }
	if (h <= area.h) return;
	int t = area.h * area.h / h, at = (int)((long long)off[page] * area.h / h);
	vk_rrect(ui.cv, (float)(area.x + area.w + S(&ui, 6)), (float)(area.y + at), (float)S(&ui, 4), (float)t, (float)S(&ui, 2), C_OFF);
}

static void page_welcome(void)
{
	int y = heading("Install Voidix", "Put Voidix on this PC, or look around first. Voidix runs from the stick now, and nothing on this PC has changed.") + S(&ui, 4);
	static const struct { int icon; const char *t; } what[] = {
		{ VK_ICON_CUBE, "The installer looks at the parts of this PC and builds a system for them, with only the drivers it needs." },
		{ VK_ICON_DISC, "You choose one disk. Everything on it is erased. The other disks are left alone." },
		{ VK_ICON_LOCK, "The new system is encrypted. Your password unlocks it when the PC starts." },
	};
	int p = S(&ui, 16), bw = S(&ui, 72), rh = S(&ui, 62), fh = S(&ui, 38);
	body_begin(y);
	if (went_off[0]) y += notice(X, y, W, VK_ICON_POWER, went_off, VK_RGB(LOOK_ERROR)) + S(&ui, 8);
	vui_card(&ui, R(X, y, W, rh));
	int tw = W - 2 * p - 2 * bw - S(&ui, 24);
	vui_text(&ui, X + p, y + S(&ui, 10), S(&ui, 22), "Your keyboard", S(&ui, 14), C_TEXT, VK_SEMIBOLD, tw);
	vui_text(&ui, X + p, y + S(&ui, 31), S(&ui, 20), us ? "Shift and 2 types @" : "Shift and 2 types \"", S(&ui, 13), C_TEXT2, VK_REGULAR, tw);
	if (choice(K_UK, R(X + W - p - 2 * bw - S(&ui, 8), y + (rh - fh) / 2, bw, fh), "UK", !us)) { set_keyboard(0); vwin_redraw(win); }
	if (choice(K_US, R(X + W - p - bw, y + (rh - fh) / 2, bw, fh), "US", us)) { set_keyboard(1); vwin_redraw(win); }
	y += rh + S(&ui, 8);
	for (size_t i = 0; i < sizeof what / sizeof *what; i++) y += notice(X, y, W, what[i].icon, what[i].t, C_TEXT) + S(&ui, 8);
	y += S(&ui, 8);
	y += words(X, y, W, "Before you start: copy what you want to keep from the disk to somewhere else, and plug a laptop into its charger.", C_TEXT2);
	body_end(y);
	int hit = footer("Install Voidix", 1, 1, 0, "Try Voidix first", K_CLOSE, 1);
	if (hit == K_CLOSE) vwin_quit(win);
	if (hit == K_NEXT) go_on();
}

static const struct { const char *kind, *name; } kinds[] = {
	{ "cpu", "Processor" }, { "memory", "Memory" }, { "graphics", "Graphics" }, { "network", "Network" }, { "storage", "Storage" },
	{ "sound", "Sound" }, { "input", "Keyboard, mouse and touchpad" }, { "other", "Other" },
};
#define KINDS (int)(sizeof kinds / sizeof *kinds)

static int kind_of(const char *k)
{
	for (int i = 0; i < KINDS; i++) if (!strcmp(kinds[i].kind, k)) return i;
	return KINDS - 1;
}

static void page_pc(void)
{
	int y = heading("Your PC", "What the installer found, and the driver Voidix uses for it. Only these drivers go onto the disk."), missing = 0, rh = S(&ui, 40), p = S(&ui, 16);
	body_begin(y);
	if (!pc_known) y += notice(X, y, W, VK_ICON_SEARCH, rescanning ? "Looking for new parts..." : "Looking at the parts of this PC...", C_TEXT2);
	else {
		int screens = 0, dark = 0;                     /* graphics cards, and those without a driver */
		for (int i = 0; i < ndevices; i++) {
			missing += devices[i].missing;
			if (!strcmp(devices[i].kind, "graphics")) { screens++; dark += devices[i].missing; }
		}
		char t[200];
		if (scan_error[0]) y += notice(X, y, W, VK_ICON_INFO, scan_error, VK_RGB(LOOK_ERROR)) + S(&ui, 13);
		else if (screens && dark == screens)
			y += notice(X, y, W, VK_ICON_INFO, "Voidix has no driver for the graphics card of this PC. The picture will be huge and very slow, too slow to use. It is better not to install it here.", VK_RGB(LOOK_ERROR)) + S(&ui, 13);
		else if (missing) {
			snprintf(t, sizeof t, "Voidix has no driver for %d of these. You can still install it, but %s will not work.", missing, missing == 1 ? "that part" : "those parts");
			y += notice(X, y, W, VK_ICON_INFO, t, VK_RGB(LOOK_ERROR)) + S(&ui, 13);
		}
		for (int k = 0; k < KINDS; k++) {
			int n = 0;
			for (int i = 0; i < ndevices; i++) n += kind_of(devices[i].kind) == k;
			if (!n) continue;
			vui_section(&ui, X, y, W, kinds[k].name);
			y += S(&ui, VUI_SECTION);
			vui_card(&ui, R(X, y, W, n * rh + S(&ui, 8)));
			y += S(&ui, 4);
			for (int i = 0, seen = 0; i < ndevices; i++) {
				const struct device *d = &devices[i];
				if (kind_of(d->kind) != k) continue;
				if (seen++) vui_divider(&ui, X + p, y, W - 2 * p);
				const char *st = d->missing ? "No driver" : d->driver[0] ? d->driver : "Works";
				uint32_t col = d->missing ? VK_RGB(LOOK_ERROR) : C_TEXT2;
				int px = S(&ui, 13), sw = vk_text_width(ui.font, d->missing ? VK_SEMIBOLD : VK_REGULAR, px, st), right = X + W - p, most = W / 3;
				if (sw > most) sw = most;
				vui_text(&ui, right - sw, y, rh, st, px, col, d->missing ? VK_SEMIBOLD : VK_REGULAR, sw + S(&ui, 2));
				right -= sw + S(&ui, 8);
				if (d->missing) { right -= S(&ui, 18); vk_icon(ui.cv, VK_ICON_INFO, VX(&ui, right), VY(&ui, y + (rh - S(&ui, 18)) / 2), S(&ui, 18), col); right -= S(&ui, 8); }
				vui_text(&ui, X + p, y, rh, d->name, S(&ui, 14), C_TEXT, VK_REGULAR, right - X - p);
				y += rh;
			}
			y += S(&ui, 4 + 13);
		}
	}
	body_end(y);
	int hit = footer("Looks right", 1, pc_known && ndevices, 1, "Scan again", K_AGAIN, 1);
	if (hit == K_AGAIN) look_at_pc(1);
	if (hit == K_NEXT) go_on();
}

static const char *disk_kind(const struct disk *d)
{
	static const struct { const char *k, *name; } known[] = { { "nvme", "NVMe SSD" }, { "ssd", "SSD" }, { "hdd", "Hard disk" }, { "usb", "USB drive" }, { "mmc", "Memory card" } };
	for (size_t i = 0; i < sizeof known / sizeof *known; i++) if (!strcasecmp(d->kind, known[i].k)) return known[i].name;
	return d->kind;
}

static const char *why_not(const struct disk *d)       /* NULL: it can be chosen */
{
	if (!strcmp(d->flag, "stick")) return "This is the stick Voidix runs from";
	if (!strcmp(d->flag, "small")) return "Too small for Voidix";
	if (!strcmp(d->flag, "readonly")) return "Read only: it cannot be written to";
	return !strcmp(d->flag, "ok") && d->size > 0 ? NULL : "Cannot be used";
}

static void size_and_kind(const struct disk *d, char *t, size_t cap)
{
	char b[32];
	snprintf(t, cap, "%s%s%s", d->size > 0 ? bytes(d->size, b, sizeof b) : "Size unknown", d->kind[0] ? ", " : "", disk_kind(d));
}

static void page_disk(void)
{
	int y = heading("Disk", "Choose the disk Voidix goes onto."), rh = S(&ui, 70), p = S(&ui, 16);
	body_begin(y);
	y += notice(X, y, W, VK_ICON_TRASH, "Everything on the disk you choose is erased, including Windows if it is there. Your other disks are left alone.", VK_RGB(LOOK_ERROR)) + S(&ui, 13);
	if (!disks_known) y += notice(X, y, W, VK_ICON_SEARCH, "Looking for disks...", C_TEXT2);
	else if (scan_error[0]) y += notice(X, y, W, VK_ICON_INFO, scan_error, VK_RGB(LOOK_ERROR));
	else if (!ndisks) y += notice(X, y, W, VK_ICON_INFO, "No disk was found. Check that it is connected, then look again.", C_TEXT2);
	for (int i = 0; disks_known && i < ndisks; i++) {
		const struct disk *d = &disks[i];
		const char *no = why_not(d);
		struct vui_rect r = R(X, y, W, rh);
		vui_card(&ui, r);
		if (!no && row(K_DISK + i, r, chosen == i, S(&ui, 19))) {
			chosen = i;
			if (ring) to_primary = 1;                              /* the next Enter goes on */
			vwin_redraw(win);
		}
		float cx = (float)VX(&ui, X + p + S(&ui, 9)), cy = (float)VY(&ui, y + rh / 2);
		vk_circle(ui.cv, cx, cy, (float)S(&ui, 9), no ? C_LINE : chosen == i ? C_LIGHT : C_OFF);
		vk_circle(ui.cv, cx, cy, (float)S(&ui, 9) - 1.5f * (float)S(&ui, 1), chosen == i ? C_HOVER : C_PANEL);
		if (chosen == i) vk_circle(ui.cv, cx, cy, (float)S(&ui, 5), C_LIGHT);
		char t[400];
		size_and_kind(d, t, sizeof t);
		int tx = X + p + S(&ui, 32), px = S(&ui, 13), sw = vk_text_width(ui.font, VK_REGULAR, px, t), room = W - p - S(&ui, 32) - p;
		if (sw > room / 2) sw = room / 2;
		vui_text(&ui, tx, y + S(&ui, 12), S(&ui, 24), d->model, S(&ui, 15), no ? C_OFF : C_TEXT, VK_SEMIBOLD, room - sw - S(&ui, 12));
		vui_text(&ui, X + W - p - sw, y + S(&ui, 12), S(&ui, 24), t, px, no ? C_OFF : C_TEXT2, VK_REGULAR, sw + S(&ui, 2));
		snprintf(t, sizeof t, "%s%s", no ? no : "On it now: ", no ? "" : d->content[0] ? d->content : "nothing known");
		vui_text(&ui, tx, y + S(&ui, 36), S(&ui, 22), t, px, no ? C_OFF : C_TEXT2, VK_REGULAR, room);
		y += rh + S(&ui, 8);
	}
	body_end(y);
	int hit = footer("Continue", 1, disks_known && chosen >= 0, 1, "Look again", K_AGAIN, 1);
	if (hit == K_AGAIN) look_for_disks();
	if (hit == K_NEXT) go_on();
}

static void page_setup(void)
{
	int y = heading("Your settings", NULL) - S(&ui, 8), p = S(&ui, 16), in = W - 2 * p, fh = S(&ui, 38), bw = S(&ui, 80), lh = S(&ui, 21);
	int fw = in - bw - S(&ui, 8) < S(&ui, 360) ? in - bw - S(&ui, 8) : S(&ui, 360), x = X + p;
	static const char *const about = "It unlocks the disk when the PC starts, and the screen when it is locked. Write it down somewhere safe: nobody can recover it, and without it everything on the disk is lost.";
	const char *keys = us ? "Your keyboard is set to US: Shift and 2 types @. You can change that on the first page."
	                      : "Your keyboard is set to UK: Shift and 2 types \", and Shift and ' types @. You can change that on the first page.";
	const char *say;
	uint32_t col;
	body_begin(y);
	vui_section(&ui, X, y, W, "Password");
	y += S(&ui, VUI_SECTION);
	int ah = para(0, 0, in, about, S(&ui, 14), 0, VK_REGULAR, 0), kh = para(0, 0, in, keys, S(&ui, 13), 0, VK_REGULAR, 0);
	vui_card(&ui, R(X, y, W, 2 * p + ah + S(&ui, 13) + fh + S(&ui, 8) + fh + S(&ui, 8) + lh + S(&ui, 4) + kh));
	y += p;
	y += words(x, y, in, about, C_TEXT2) + S(&ui, 13);
	if (field(K_PW1, R(x, y, fw, fh), secret->pw[0], sizeof secret->pw[0], !pw_shown, "Password", 0) == 1) { go(K_PW2); vwin_redraw(win); }
	if (button(K_SHOW, R(x + fw + S(&ui, 8), y, bw, fh), pw_shown ? "Hide" : "Show", 0, 1)) { pw_shown = !pw_shown; vwin_redraw(win); }
	y += fh + S(&ui, 8);
	int enter = field(K_PW2, R(x, y, fw, fh), secret->pw[1], sizeof secret->pw[1], !pw_shown, "The same password again", 0) == 1;
	y += fh + S(&ui, 8);
	int good = password_ok(&say, &col);
	if (win->mods & VW_CAPS) { say = good ? "Both are the same. Caps Lock is on." : "Caps Lock is on."; col = C_TEXT; }
	vui_text(&ui, x, y, lh, say, S(&ui, 13), col, VK_REGULAR, in);
	y += lh + S(&ui, 4);
	para(x, y, in, keys, S(&ui, 13), C_TEXT2, VK_REGULAR, 1);
	y += kh + p + S(&ui, 21);

	int rh = S(&ui, 62), cb = S(&ui, 100);
	const struct zone *z = zone_i >= 0 ? &zones[zone_i] : NULL;
	vui_section(&ui, X, y, W, "Time zone");
	y += S(&ui, VUI_SECTION);
	vui_card(&ui, R(X, y, W, rh));
	vui_text(&ui, x, y + S(&ui, 10), S(&ui, 22), z ? z->label : "London", S(&ui, 14), C_TEXT, VK_SEMIBOLD, in - cb);
	vui_text(&ui, x, y + S(&ui, 31), S(&ui, 20), z ? z->country : "", S(&ui, 13), C_TEXT2, VK_REGULAR, in - cb);
	if (button(K_ZONES, R(X + W - p - cb, y + (rh - fh) / 2, cb, fh), "Change", 0, nzones > 0)) {
		picking = 1;
		zone_find[0] = 0;
		filter_zones();
		zone_off = -1;                                            /* the list opens at the zone that is set */
		go(K_FIND);
		vwin_redraw(win);
	}
	y += rh + S(&ui, 21);

	vui_section(&ui, X, y, W, "Wi-Fi");
	y += S(&ui, VUI_SECTION);
	if (wifi_saved) {
		vui_card(&ui, R(X, y, W, rh));
		vui_text(&ui, x, y + S(&ui, 10), S(&ui, 22), "Keep this Wi-Fi", S(&ui, 14), C_TEXT, VK_SEMIBOLD, in - cb);
		vui_text(&ui, x, y + S(&ui, 31), S(&ui, 20), wifi_name, S(&ui, 13), C_TEXT2, VK_REGULAR, in - cb);
		if (toggle(K_WIFI, X + W - p - S(&ui, 44), y + (rh - S(&ui, 24)) / 2, wifi_keep)) { wifi_keep = !wifi_keep; vwin_redraw(win); }
		y += rh;
	} else y += notice(X, y, W, VK_ICON_WIFI, "No Wi-Fi is saved yet. You can connect now from Quick Settings at the bottom of the screen, or after installing.", C_TEXT2);
	body_end(y);
	int hit = footer("Continue", 1, good, 1, NULL, 0, 0);
	if (hit == K_NEXT || (enter && good)) go_on();
}

static void page_confirm(void)
{
	const struct disk *d = &disks[chosen];
	int y = heading("Confirm", "This is the last question. After it the disk is erased."), p = S(&ui, 16), in = W - 2 * p, x = X + p, fh = S(&ui, 38);
	char t[600], s[80];
	body_begin(y);
	size_and_kind(d, s, sizeof s);
	vui_section(&ui, X, y, W, "This disk is erased");
	y += S(&ui, VUI_SECTION);
	snprintf(t, sizeof t, "On it now: %s", d->content[0] ? d->content : "nothing known");
	int ch = para(0, 0, in, t, S(&ui, 14), 0, VK_REGULAR, 0);
	vui_card(&ui, R(X, y, W, 2 * p + S(&ui, 28 + 24) + ch));
	y += p;
	vui_text(&ui, x, y, S(&ui, 26), d->model, S(&ui, 18), C_TEXT, VK_SEMIBOLD, in);
	vui_text(&ui, x, y + S(&ui, 28), S(&ui, 22), s, S(&ui, 14), C_TEXT, VK_REGULAR, in);
	words(x, y + S(&ui, 52), in, t, C_TEXT2);
	y += S(&ui, 52) + ch + p + S(&ui, 8);
	y += notice(X, y, W, VK_ICON_TRASH, "Everything on this disk is deleted, Windows included if it is there, and cannot be brought back. Your other disks are left alone.", VK_RGB(LOOK_ERROR)) + S(&ui, 16);
	snprintf(t, sizeof t, "Keyboard: %s. Time zone: %s. Wi-Fi: %s.", us ? "US" : "UK", zone_i >= 0 ? zones[zone_i].label : "London", wifi_saved && wifi_keep ? wifi_name : "not set up yet");
	y += words(X, y, W, t, C_TEXT2) + S(&ui, 16);
	vui_text(&ui, X, y, S(&ui, 22), "Type ERASE to go on", S(&ui, 14), C_TEXT, VK_SEMIBOLD, W);
	y += S(&ui, 28);
	int enter = field(K_ERASE, R(X, y, S(&ui, 240) < W ? S(&ui, 240) : W, fh), typed, sizeof typed, 0, "ERASE", 0) == 1;
	int sure = !strcasecmp(typed, "ERASE");
	y += fh;
	body_end(y);
	int hit = footer("Erase and install", 2, sure, 1, NULL, 0, 0);
	if (hit == K_NEXT || (enter && sure)) go_on();
}

static void log_box(int y, int b)
{
	int lh = S(&ui, 18), p = S(&ui, 13), h = b - y;
	if (h < S(&ui, 50)) return;
	vui_card(&ui, R(X, y, W, h));
	struct vui_rect r = R(X + p, y + p / 2, W - 2 * p, h - p);
	int full = nlines * lh, max = full > r.h ? full - r.h : 0;
	if (log_end) log_off = max;
	vui_scroll_begin(&ui, r, full, &log_off);
	log_end = log_off >= max;
	for (int i = log_off / lh; i < nlines && i * lh < log_off + r.h; i++)
		vui_text(&ui, r.x, r.y + i * lh, lh, lines[i], S(&ui, 12), C_TEXT2, VK_REGULAR, r.w);
	vui_scroll_end(&ui);
	if (!nlines) vui_text(&ui, r.x, r.y, lh, "Nothing yet", S(&ui, 12), C_OFF, VK_REGULAR, r.w);
}

static int refused;                      /* the window was asked to close during the installation */

static void page_run(void)
{
	int y = heading("Installing Voidix", "Leave the PC on and the stick in. You can keep using Voidix meanwhile.") + S(&ui, 4), bh = S(&ui, 8);
	char t[300];
	if (step_total) snprintf(t, sizeof t, "Step %d of %d: %s", step_n, step_total, step_text);
	else snprintf(t, sizeof t, "Starting...");
	char pc[16];
	snprintf(pc, sizeof pc, "%d%%", percent);
	int pw_ = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 14), pc);
	vui_text(&ui, X, y, S(&ui, 24), t, S(&ui, 14), C_TEXT, VK_SEMIBOLD, W - pw_ - S(&ui, 16));
	vui_text(&ui, X + W - pw_, y, S(&ui, 24), pc, S(&ui, 14), C_TEXT, VK_SEMIBOLD, pw_ + S(&ui, 2));
	y += S(&ui, 32);
	vk_rrect(ui.cv, (float)VX(&ui, X), (float)VY(&ui, y), (float)W, (float)bh, (float)bh / 2, C_TILE);
	int at = W * percent / 100;
	if (at) vk_rrect(ui.cv, (float)VX(&ui, X), (float)VY(&ui, y), (float)(at < bh ? bh : at), (float)bh, (float)bh / 2, C_LIGHT);
	y += bh + S(&ui, 13);
	if (heat) {
		snprintf(t, sizeof t, heat_paused ? "Processor: %d °C. Waiting for it to cool down." : "Processor: %d °C", heat);
		y += words(X, y, W, t, heat_paused ? VK_RGB(LOOK_ERROR) : C_TEXT2) + S(&ui, 8);
	}
	if (step_n == 6 && !heat_paused) y += words(X, y, W, "This is the longest part. It uses only half of the processor, so that it stays cool.", C_TEXT2) + S(&ui, 8);
	if (refused) y += words(X, y, W, "This window stays open until the installation is finished.", C_TEXT) + S(&ui, 8);
	if (details) log_box(y, bottom - S(&ui, 16));
	if (footer(NULL, 0, 0, 0, details ? "Hide details" : "Details", K_DETAILS, 1)) { details = !details; log_end = 1; vwin_redraw(win); }
}

static void page_done(void)
{
	int y = heading("Voidix is installed", NULL);
	body_begin(y);
	y += notice(X, y, W, VK_ICON_RESTART, "Press Restart, and take the stick out as soon as the screen goes dark.", C_TEXT) + S(&ui, 8);
	y += notice(X, y, W, VK_ICON_LOCK, "Voidix then starts from this PC's disk and asks for your password.", C_TEXT) + S(&ui, 16);
	y += words(X, y, W, "If the installer opens again, the PC started from the stick once more: take it out and restart.", C_TEXT2) + S(&ui, 8);
	if (restart_failed) y += words(X, y, W, "The PC did not restart. Use Restart in the Home menu.", VK_RGB(LOOK_ERROR));
	body_end(y);
	if (footer(work.pid ? "Restarting..." : "Restart", 1, !work.pid, 0, NULL, 0, 0) == K_NEXT) {
		restart_failed = start(&work, "reboot", NULL, NULL, NULL, restart_end) != 0;
		vwin_redraw(win);
	}
}

static void page_failed(void)
{
	int y = heading("Voidix was not installed", failed_text);
	y += words(X, y - S(&ui, 8), W, "The logs are on the stick, in the folder voidix-logs.", C_TEXT2);
	log_box(y, bottom - S(&ui, 16));
	int hit = footer("Try again", 1, 1, 0, "Close", K_CLOSE, 1);
	if (hit == K_CLOSE) vwin_quit(win);
	if (hit == K_NEXT) try_again();
}

/* The list of time zones, over the page. The arrows choose, Enter takes the one chosen. */
static void draw_zones(struct vk_canvas *c)
{
	vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x000000, 150));
	int p = S(&ui, 20), w = S(&ui, 440), h = S(&ui, 520), rh = S(&ui, 36);
	if (w > c->w - S(&ui, 32)) w = c->w - S(&ui, 32);
	if (h > c->h - S(&ui, 32)) h = c->h - S(&ui, 32);
	struct vui_rect r = R((c->w - w) / 2, (c->h - h) / 2, w, h);
	int out = ui.press && !vui_over(&ui, r), take = -1, y = r.y + p, x = r.x + p, in = w - 2 * p;
	vui_popup(&ui, r);
	vui_text(&ui, x, y - S(&ui, 2), S(&ui, 26), "Time zone", S(&ui, 18), C_TEXT, VK_SEMIBOLD, in);
	y += S(&ui, 36);
	char before[sizeof zone_find];
	memcpy(before, zone_find, sizeof before);
	if (field(K_FIND, R(x, y, in, S(&ui, 36)), zone_find, sizeof zone_find, 0, "City or country", 1) == 1 && zone_n) take = zone_list[zone_sel];
	if (strcmp(before, zone_find)) { filter_zones(); vwin_redraw(win); }
	y += S(&ui, 36 + 8);
	struct vui_rect l = R(x, y, in, r.y + r.h - p - S(&ui, 38 + 12) - y);
	static int shown_sel;
	if (zone_off < 0) { zone_off = zone_sel * rh - l.h / 2; if (zone_off < 0) zone_off = 0; shown_sel = zone_sel; }
	else if (shown_sel != zone_sel) {                              /* the arrows moved it: bring it into view */
		shown_sel = zone_sel;
		if (zone_sel * rh < zone_off) zone_off = zone_sel * rh;
		if ((zone_sel + 1) * rh > zone_off + l.h) zone_off = (zone_sel + 1) * rh - l.h;
	}
	vui_scroll_begin(&ui, l, zone_n * rh, &zone_off);
	for (int i = zone_off / rh; i < zone_n && i * rh < zone_off + l.h; i++) {
		const struct zone *z = &zones[zone_list[i]];
		struct vui_rect rr = R(l.x, l.y + i * rh, l.w, rh);
		ui.nid = K_ZONE + i;
		if (vui_row(&ui, rr, i == zone_sel, (float)S(&ui, 11))) take = zone_list[i];
		int px = S(&ui, 13), cw = vk_text_width(ui.font, VK_REGULAR, px, z->country), most = l.w / 2 - S(&ui, 16);
		if (cw > most) cw = most;
		vui_text(&ui, rr.x + S(&ui, 12), rr.y, rh, z->label, S(&ui, 14), C_TEXT, VK_REGULAR, l.w - cw - S(&ui, 36));
		vui_text(&ui, rr.x + l.w - S(&ui, 12) - cw, rr.y, rh, z->country, px, C_TEXT2, VK_REGULAR, cw + S(&ui, 2));
	}
	vui_scroll_end(&ui);
	if (!zone_n) vui_text(&ui, x + S(&ui, 12), y, rh, "No city or country has that name", S(&ui, 14), C_TEXT2, VK_REGULAR, in);
	int cancel = button(K_CANCEL, R(r.x + r.w - p - S(&ui, 110), r.y + r.h - p - S(&ui, 38), S(&ui, 110), S(&ui, 38)), "Cancel", 0, 1);
	if (take >= 0) zone_i = take;
	if (take >= 0 || cancel || out) { picking = 0; go(K_ZONES); ui.focus = -1; vwin_redraw(win); }
}

/* ---- the window ----------------------------------------------------------------------------------------------------------------- */

static void sidebar(int bottom_)
{
	static const struct { const char *name; int icon; } steps[] = {
		{ "Welcome", VK_ICON_HOUSE }, { "Your PC", VK_ICON_CUBE }, { "Disk", VK_ICON_DISC }, { "Your settings", VK_ICON_SETTINGS },
		{ "Confirm", VK_ICON_LIST }, { "Install", VK_ICON_DOWNLOAD },
	};
	int at = page > P_RUN ? P_RUN : page, y = S(&ui, 70);
	vui_side(&ui, bottom_);
	for (int i = 0; i < 6; i++, y += S(&ui, VUI_SIDE_STEP)) {
		struct vui_rect r = vui_side_rect(&ui, y);
		if (i == at) vk_soft_rect(ui.cv, r.x, r.y, r.w, r.h, S(&ui, LOOK_INSET), C_HOVER);
		vui_side_label(&ui, y, steps[i].icon, steps[i].name, i < at || page == P_DONE ? "Done" : NULL, i == at);
	}
}

/* Does this key move about (1), or does it belong to the text field that has the focus? */
static int moves(unsigned code)
{
	switch (code) {
	case KEY_TAB: case KEY_ESC: case KEY_UP: case KEY_DOWN: case KEY_PAGEUP: case KEY_PAGEDOWN: return 1;
	case KEY_ENTER: case KEY_KPENTER: case KEY_SPACE: case KEY_LEFT: case KEY_RIGHT: return !is_field(foc);
	}
	return 0;
}

static void move_about(unsigned code, int mods)
{
	int d = code == KEY_DOWN || code == KEY_RIGHT || code == KEY_PAGEDOWN ? 1 : -1, far = code == KEY_PAGEUP || code == KEY_PAGEDOWN;
	int logs = page == P_RUN || page == P_FAILED, updown = code == KEY_UP || code == KEY_DOWN;
	if (code == KEY_ESC) {
		if (picking && zone_find[0]) { zone_find[0] = 0; ui.cursor = ui.anchor = 0; filter_zones(); }
		else if (picking) { picking = 0; go(K_ZONES); }
		else go_back();
		return;
	}
	ring = 1;
	if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_SPACE) { act = foc != K_NONE ? foc : primary; return; }
	if (code == KEY_TAB) { to_primary = 0; step_focus(mods & VW_SHIFT ? -1 : 1); return; }
	if (picking && (updown || far)) {
		zone_sel += d * (far ? 8 : 1);
		if (zone_sel >= zone_n) zone_sel = zone_n - 1;
		if (zone_sel < 0) zone_sel = 0;
	} else if (logs && (updown || far)) { log_end = 0; log_off += d * S(&ui, far ? 180 : 36); }
	else if (far) off[page] += d * (area.h * 4 / 5);
	else if (page == P_PC && updown) off[page] += d * S(&ui, 60);
	else { to_primary = 0; step_focus(d); }
}

/* The keys typed since the last picture, in order. One that moves about waits until the field before it has its letters. */
static void take_keys(void)
{
	int n = 0;
	while (n < nqueue) {
		int code = secret->queue[n].code;
		if (!moves(code)) {
			vui_key(&ui, code, secret->queue[n].ch, secret->queue[n].mods);
			n++;
			if (code == KEY_ENTER || code == KEY_KPENTER) break;        /* it goes to the next field: what follows is for that one */
			continue;
		}
		if (ui.nkeys) break;
		move_about(secret->queue[n].code, secret->queue[n].mods);
		n++;
		break;
	}
	nqueue -= n;
	memmove(secret->queue, secret->queue + n, (size_t)nqueue * sizeof *secret->queue);
	explicit_bzero(secret->queue + nqueue, (size_t)n * sizeof *secret->queue);
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	ui.s = win->scale;
	take_keys();
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	norder = 0;
	primary = K_NONE;
	int press = ui.press, click = ui.click, scroll = ui.scroll, mx = ui.mx, my = ui.my, m = picking;
	if (m) { ui.press = ui.click = ui.scroll = 0; ui.mx = ui.my = -1; live = 0; }
	vui_header(&ui, "Installer", S(&ui, 60));
	int left = 0, margin = S(&ui, c->w < S(&ui, 760) ? 20 : LOOK_MARGIN);
	if (c->w >= S(&ui, 760)) { left = S(&ui, LOOK_SIDEBAR) + 1; sidebar(c->h); }
	X = left + margin;
	W = c->w - left - 2 * margin;
	if (W > S(&ui, COLUMN)) { X += (W - S(&ui, COLUMN)) / 2; W = S(&ui, COLUMN); }
	bottom = c->h - S(&ui, 38 + 2 * 16);
	switch (page) {
	case P_WELCOME: page_welcome(); break;
	case P_PC: page_pc(); break;
	case P_DISK: page_disk(); break;
	case P_SETUP: page_setup(); break;
	case P_CONFIRM: page_confirm(); break;
	case P_RUN: page_run(); break;
	case P_DONE: page_done(); break;
	case P_FAILED: page_failed(); break;
	}
	if (m) {
		live = 1;
		ui.press = press; ui.click = click; ui.scroll = scroll; ui.mx = mx; ui.my = my;
		draw_zones(c);
	}
	act = K_NONE;
	vui_end(&ui);
	if (nqueue) vwin_redraw(win);
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button_) { (void)w; vui_pointer(&ui, what, x, y, button_); }
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; vui_scroll(&ui, dy); }
static void on_resized(struct vwin *w) { ui.s = w->scale; }
static void on_focus(struct vwin *w, int has) { (void)has; vwin_redraw(w); }
static void on_timer(struct vwin *w) { redraw_at = 0; vwin_redraw(w); }

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	if (nqueue < (int)(sizeof secret->queue / sizeof *secret->queue)) {
		secret->queue[nqueue].code = code;
		secret->queue[nqueue].ch = ch;
		secret->queue[nqueue++].mods = mods;
	}
	vwin_redraw(w);
}

static int on_close(struct vwin *w)
{
	if (page != P_RUN) return 1;
	refused = 1;
	vwin_redraw(w);
	return 0;
}

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	prctl(PR_SET_DUMPABLE, 0);                                     /* no core dump with the password in it */
	secret = mmap(NULL, sizeof *secret, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (secret == MAP_FAILED) return 1;
	mlock(secret, sizeof *secret);
	scan.out = scan.pidfd = work.out = work.pidfd = before.out = before.pidfd = -1;
	us = keyboard_us();
	win = vwin_create("Install Voidix", "installer", 960, 680, 620, 440, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	ui.rows_ok = 1;                                                /* a hover or a caret blink redraws only its rows */
	ui.keys = vk_grow(ui.keys, &ui.keys_cap, 512, sizeof *ui.keys);      /* room at once: growing would leave copies of typed keys */
	load_zones();
	read_wifi();
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd >= 0 && inotify_add_watch(fd, wifi_dir(), IN_MOVED_TO | IN_DELETE) >= 0) vwin_watch_fd(win, fd, wifi_changed, NULL);
	open_page(P_WELCOME);
	start(&before, backend(), "last", NULL, NULL, before_end);
	vwin_run(win);
	forget();
	/* The desktop went away during the installation: vinstall is still read from, or its next word would end it. */
	if (page == P_RUN && work.pid) {
		char b[4096];
		fcntl(work.out, F_SETFL, 0);
		while (read(work.out, b, sizeof b) > 0) ;
		waitpid(work.pid, NULL, 0);
	}
	vwin_destroy(win);
	return 0;
}
