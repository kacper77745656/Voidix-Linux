/* Apps (vstore): every app there is for Voidix, to install, update and remove. This is the window; what it knows about the apps
 * is store_core.c, and the work is done by store_job.c in a process of its own (`vstore install ID`), which goes on when the
 * window is closed. The window sleeps until something changes: it watches the folders the work writes to and never asks around.
 *
 *   vstore                        the window
 *   vstore --page ID|updates|...  the window at that page       (tests: --secs N, VSTORE_ROOT)
 *   vstore COMMAND ...            see store_job.c
 */
#define _GNU_SOURCE
#include "store_core.h"
#include "vui.h"
#include "vk_grow.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static struct vwin *win;
static struct vui ui;
static struct sc_app *apps;
static int napps, apps_cap;
static struct sc_app checking = { .id = ".check" };

enum { PG_ALL, PG_HAVE, PG_UPDATES, PG_GAMES, PG_CREATE, PG_INTERNET, PG_VOIDIX, PG_N };
static const struct { const char *name, *key, *group; int icon; } pages[PG_N] = {
	{ "All apps", "all", NULL, VK_ICON_STORE }, { "Installed", "installed", NULL, VK_ICON_LIST }, { "Updates", "updates", NULL, VK_ICON_DOWNLOAD },
	{ "Games", "games", "games", VK_ICON_GAMEPAD }, { "Create", "create", "create", VK_ICON_SHAPES }, { "Internet", "internet", "internet", VK_ICON_BROWSER },
	{ "Voidix", "voidix", "voidix", VK_ICON_HOME },
};
static int page, scroll_off[PG_N], find_off, detail_off, page_h, detail_h;
static char open_id[64];                /* the app whose page is open, "" none */
static char search[80];
static int search_id = -1;
static long long quit_at;

enum { M_NONE, M_REMOVE, M_UPDATE, M_MESSAGE };
static int modal, with_data;
static char modal_id[64], modal_text[300];

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* ---- the work ---------------------------------------------------------------------------------------------------------------- */

static void message(const char *text)
{
	modal = M_MESSAGE;
	snprintf(modal_text, sizeof modal_text, "%s", text);
	vwin_redraw(win);
}

/* `vstore A B C` as a process that is nobody's child: it goes on when this window is closed. */
static void work(const char *a, const char *b, const char *c)
{
	pid_t p = fork();
	if (!p) {
		setsid();
		if (fork()) _exit(0);
		int n = open("/dev/null", O_RDWR);
		dup2(n, 0); dup2(n, 1); dup2(n, 2);
		execl("/proc/self/exe", "vstore", a, b, c, (char *)NULL);
		_exit(127);
	}
	if (p < 0) { message("The computer cannot start another program now."); return; }
	waitpid(p, NULL, 0);
}

static void start_install(const struct sc_app *a, int close_it) { work("install", a->id, close_it ? "--close" : NULL); }

/* An app that is open is only replaced or removed after a question. */
static void ask_install(const struct sc_app *a)
{
	if (a->where != SC_ADDON || !a->running) { start_install(a, 0); return; }
	modal = M_UPDATE;
	snprintf(modal_id, sizeof modal_id, "%s", a->id);
	vwin_redraw(win);
}

static void ask_remove(const struct sc_app *a)
{
	modal = M_REMOVE;
	with_data = 0;
	snprintf(modal_id, sizeof modal_id, "%s", a->id);
	vwin_redraw(win);
}

static int launch_fd = -1;
static char launch_buf[256];
static size_t launch_len;

static void launch_cb(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	ssize_t n = read(fd, launch_buf + launch_len, sizeof launch_buf - 1 - launch_len);
	if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
	if (n > 0) launch_len += (size_t)n;
	launch_buf[launch_len] = 0;
	char *nl = strchr(launch_buf, '\n');
	if (!nl && n > 0 && launch_len < sizeof launch_buf - 1) return;
	if (nl) *nl = 0;
	vwin_unwatch_fd(win, fd);
	close(fd);
	launch_fd = -1;
	if (strncmp(launch_buf, "ok", 2)) message(!strncmp(launch_buf, "error ", 6) ? launch_buf + 6 : "The app did not start.");
}

static void launch(const char *id)
{
	if (launch_fd >= 0) { vwin_unwatch_fd(win, launch_fd); close(launch_fd); launch_fd = -1; }
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%.100s", sc_path("/run/vinit/apps"));
	char req[100];
	int n = snprintf(req, sizeof req, "launch %s\n", id);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) || write(fd, req, (size_t)n) != n) {
		if (fd >= 0) close(fd);
		message("The part of Voidix that starts apps does not answer.");
		return;
	}
	launch_fd = fd;
	launch_len = 0;
	vwin_watch_fd(win, fd, launch_cb, NULL);
}

/* ---- pictures ---------------------------------------------------------------------------------------------------------------- */

static struct pic { char path[300]; int px, seen; long long stamp; struct vk_image *im; } *pics;
static int npics, pics_cap;
static int loads = 1;                                 /* raised by reload(): a file is looked at once after each */

static struct vk_image *picture(const char *path, int px)
{
	struct pic *p = NULL;
	for (int i = 0; i < npics && !p; i++) if (pics[i].px == px && !strcmp(pics[i].path, path)) p = &pics[i];
	if (p && p->seen == loads) return p->im;
	struct stat st;
	long long stamp = stat(path, &st) ? -1 : (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
	if (!p) {
		struct pic *g = vk_grow(pics, &pics_cap, npics + 1, sizeof *pics);
		if (!g) return NULL;
		pics = g;
		p = &pics[npics++];
		*p = (struct pic){ .px = px, .stamp = -1 };
		snprintf(p->path, sizeof p->path, "%s", path);
	}
	p->seen = loads;
	if (p->stamp == stamp) return p->im;                  /* (also when it could not be read: it is not tried again) */
	p->stamp = stamp;
	vk_image_free(p->im);
	p->im = NULL;
	char err[100];
	struct vk_image *im = stamp < 0 ? NULL : vk_png_load(path, err, sizeof err);
	if (im) { p->im = vk_image_scaled(im, px, px); vk_image_free(im); }
	return p->im;
}

static void app_icon(const struct sc_app *a, int x, int y, int size)
{
	const char *ic = SC(a, ICON);
	struct vk_image *im = ic[0] == '/' ? picture(sc_path("%s", ic), size) : NULL;
	if (im) { vk_image_draw(ui.cv, im, VX(&ui, x), VY(&ui, y)); return; }
	vk_soft_rect(ui.cv, VX(&ui, x), VY(&ui, y), size, size, size * 3 / 10, C_TILE);
	int k = !strncmp(ic, "vk:", 3) ? vk_icon_by_name(ic + 3) : VK_ICON_NONE, in = size * 5 / 9;
	if (k == VK_ICON_NONE) k = VK_ICON_STORE;
	vk_icon(ui.cv, k, VX(&ui, x + (size - in) / 2), VY(&ui, y + (size - in) / 2), in, C_TEXT);
}

/* ---- words ------------------------------------------------------------------------------------------------------------------- */

static const char *bytes(long long n, char *b, size_t cap)
{
	if (n >= 999500000) snprintf(b, cap, "%.1f GB", (double)n / 1e9);
	else if (n >= 1000000) snprintf(b, cap, "%lld MB", (n + 500000) / 1000000);
	else snprintf(b, cap, "%lld KB", (n + 999) / 1000);
	return b;
}

/* Text in lines of at most w, at most `max` of them; returns its height. draw 0: only the height. */
static int para(int x, int y, int w, const char *t, int px, uint32_t col, int weight, int max, int draw)
{
	int lh = px * 3 / 2, n = 0;
	double wide = px * .5;
	char line[600];
	while (*t && n < max) {
		size_t fit = 0, end[sizeof line / 2 + 1];
		int k = 0, lo = 0, hi;
		for (size_t e = 0; t[e] && t[e] != '\n';) {        /* where its words end */
			while (t[e] == ' ') e++;
			while (t[e] && t[e] != ' ' && t[e] != '\n') e++;
			if (e >= sizeof line) break;
			end[k++] = e;
		}
		/* As many as fit, and at least one. Tried first: where the line ends if its letters are as wide as those before. */
		for (hi = k; hi - lo > 1;) {
			int mid = lo + 1;
			while (mid < hi - 1 && (double)end[mid + 1] * wide <= w) mid++;
			memcpy(line, t, end[mid]);
			line[end[mid]] = 0;
			int is = vk_text_width(ui.font, weight, px, line);
			wide = (double)is / (double)end[mid];
			if (is > w) hi = mid;
			else lo = mid;
		}
		if (k) fit = end[lo];
		if (n == max - 1 && t[fit] && t[fit] != '\n') {    /* the last line there is room for: cut off by vk_text */
			fit = strcspn(t, "\n");
			if (fit >= sizeof line) fit = sizeof line - 1;
		}
		memcpy(line, t, fit);
		line[fit] = 0;
		if (draw) vui_text(&ui, x, y + n * lh, lh, line, px, col, weight, w);
		n++;
		t += fit;
		while (*t == ' ') t++;
		if (*t == '\n') t++;
	}
	return n * lh;
}

static void state_words(const struct sc_app *a, char *b, size_t cap)
{
	char x[40], y[40];
	if (a->doing[0]) {
		if (a->total > 0 && a->done > 0) snprintf(b, cap, "%s, %s of %s", a->doing, bytes(a->done, x, sizeof x), bytes(a->total, y, sizeof y));
		else snprintf(b, cap, "%s", a->doing);
	} else if (a->error[0]) snprintf(b, cap, "%s", a->error);
	else if (a->gone) snprintf(b, cap, "Removed, gone after the next restart");
	else if (a->fit) snprintf(b, cap, "Drivers for your graphics card");
	else if (a->update && a->itself) snprintf(b, cap, "New parts for Voidix");
	else if (a->update) snprintf(b, cap, "Update to %s", a->newest);
	else if (a->system) snprintf(b, cap, "Part of Voidix");
	else if (a->where != SC_NONE) snprintf(b, cap, "Installed");
	else if (a->download > 0) snprintf(b, cap, "%s to download", bytes(a->download, x, sizeof x));
	else b[0] = 0;
}

/* ---- the list ---------------------------------------------------------------------------------------------------------------- */

static int in_group(const struct sc_app *a, const char *g)
{
	const char *p = SC(a, GROUP);
	size_t n = strlen(g);
	for (; *p; p += strcspn(p, " "), p += strspn(p, " ")) if (!strncmp(p, g, n) && (!p[n] || p[n] == ' ')) return 1;
	return 0;
}

static int shown(const struct sc_app *a)
{
	if (search[0]) return strcasestr(SC(a, NAME), search) || strcasestr(SC(a, ABOUT), search) || strcasestr(SC(a, FROM), search) || strcasestr(a->id, search);
	switch (page) {
	case PG_ALL: return 1;
	case PG_HAVE: return a->where != SC_NONE;
	case PG_UPDATES: return a->update || (a->where == SC_ADDON && a->doing[0]);
	default: return in_group(a, pages[page].group);
	}
}

static int updates(void)
{
	int n = 0;
	for (int i = 0; i < napps; i++) n += apps[i].update && !apps[i].doing[0];
	return n;
}

static void open_app(const char *id)
{
	snprintf(open_id, sizeof open_id, "%s", id);
	detail_off = 0;
	vwin_redraw(win);
}

static int stoppable(const struct sc_app *a) { return a->doing[0] && strcmp(a->doing, "Installing") && strcmp(a->doing, "Removing"); }

/* The app's one main button. Returns 0 when it has none. */
static int main_button(const struct sc_app *a, struct vui_rect r)
{
	if (a->doing[0]) {
		if (!stoppable(a)) return 0;
		if (vui_button(&ui, r, "Cancel", 0, 1)) work("cancel", a->id, NULL);
		return 1;
	}
	if (a->gone || !strcmp(a->id, "apps")) return 0;
	if (a->update) { if (vui_button(&ui, r, "Update", 1, 1)) ask_install(a); }
	else if (a->where != SC_NONE) { if (vui_button(&ui, r, "Open", 0, 1)) launch(a->id); }
	else if (SC(a, SOURCE)[0]) { if (vui_button(&ui, r, a->error[0] ? "Try again" : "Install", 1, 1)) ask_install(a); }
	else return 0;
	return 1;
}

static void progress(const struct sc_app *a, int x, int y, int w)
{
	int h = S(&ui, 4);
	vk_rrect(ui.cv, (float)VX(&ui, x), (float)VY(&ui, y), (float)w, (float)h, (float)h / 2, C_LINE);
	if (a->total <= 0 || a->done <= 0) return;
	int d = (int)((double)w * (double)a->done / (double)a->total);
	if (d < h) d = h;
	vk_rrect(ui.cv, (float)VX(&ui, x), (float)VY(&ui, y), (float)(d > w ? w : d), (float)h, (float)h / 2, C_LIGHT);
}

static int removable(const struct sc_app *a) { return a->where != SC_NONE && !a->system && !a->gone && !a->doing[0]; }

#define CARD_H 136
/* A card: a click on it opens the app's page, except on its button and on the bin beside it, which asks before it deletes. */
static void card(const struct sc_app *a, struct vui_rect r)
{
	int p = S(&ui, 16), ic = S(&ui, 48), bw = S(&ui, 92), bh = S(&ui, 34);
	struct vui_rect b = R(r.x + r.w - p - bw, r.y + r.h - p - bh, bw, bh);
	struct vui_rect d = R(b.x - S(&ui, 6) - bh, b.y, bh, bh);
	int has = a->doing[0] ? stoppable(a) : !a->gone && strcmp(a->id, "apps") && (a->where != SC_NONE || SC(a, SOURCE)[0]);
	int bin = removable(a), on_bin = bin && vui_over(&ui, d), on_button = (has && vui_over(&ui, b)) || on_bin, was = ui.click, pr = ui.press;
	if (on_button) ui.click = ui.press = 0;
	int hit = vui_tile(&ui, r, S(&ui, 19));
	ui.click = was;
	ui.press = pr;
	app_icon(a, r.x + p, r.y + p, ic);
	int tx = r.x + p + ic + S(&ui, 14), tw = r.x + r.w - p - tx;
	vui_text(&ui, tx, r.y + p - S(&ui, 1), S(&ui, 22), SC(a, NAME), S(&ui, 16), C_TEXT, VK_SEMIBOLD, tw);
	para(tx, r.y + p + S(&ui, 22), tw, SC(a, ABOUT)[0] ? SC(a, ABOUT) : a->local ? "Made for this computer" : "", S(&ui, 13), C_TEXT2, VK_REGULAR, 2, 1);
	char t[300];
	state_words(a, t, sizeof t);
	int sw = (bin ? d.x : has ? b.x : r.x + r.w - p + S(&ui, 10)) - r.x - p - S(&ui, 10);
	uint32_t col = a->doing[0] ? C_TEXT : a->error[0] ? VK_RGB(LOOK_ERROR) : a->update ? C_LIGHT : C_OFF;
	if (a->doing[0] && a->total > 0) {
		vui_text(&ui, r.x + p, b.y, S(&ui, 22), t, S(&ui, 12), col, VK_REGULAR, sw);
		progress(a, r.x + p, b.y + S(&ui, 25), sw);
	} else vui_text(&ui, r.x + p, b.y, bh, t, S(&ui, 12), col, VK_REGULAR, sw);
	int id = ui.nid;                                      /* (a card has as many widgets with its buttons as without) */
	main_button(a, b);
	ui.nid = id + 1;
	if (bin) {
		int size = S(&ui, 18);
		if (vui_row(&ui, d, 0, (float)S(&ui, 11))) ask_remove(a);
		vk_icon(ui.cv, VK_ICON_TRASH, VX(&ui, d.x + (bh - size) / 2), VY(&ui, d.y + (bh - size) / 2), size, on_bin ? VK_RGB(LOOK_ERROR) : C_TEXT2);
	}
	ui.nid = id + 2;
	if (hit && !on_button) open_app(a->id);
}

static int cards(int x, int y, int w)
{
	int gap = S(&ui, LOOK_INSET), cols = (w + gap) / (S(&ui, 300) + gap), n = 0;
	if (cols < 1) cols = 1;
	int cw = (w - gap * (cols - 1)) / cols, ch = S(&ui, CARD_H);
	for (int i = 0; i < napps; i++) {
		if (!shown(&apps[i])) continue;
		card(&apps[i], R(x + (n % cols) * (cw + gap), y + (n / cols) * (ch + gap), cw, ch));
		n++;
	}
	return n ? (n + cols - 1) / cols * (ch + gap) : 0;
}

/* ---- an app's page ------------------------------------------------------------------------------------------------------------- */

static int fact(int x, int y, int w, const char *what, const char *is, int line)
{
	int lw = S(&ui, 150), px = S(&ui, 14), h = para(0, 0, w - lw, is, px, C_TEXT, VK_REGULAR, 6, 0), top = S(&ui, 10);
	if (line) vui_divider(&ui, x, y, w);
	vui_text(&ui, x, y + top, px * 3 / 2, what, px, C_TEXT2, VK_REGULAR, lw - S(&ui, 10));
	para(x + lw, y + top, w - lw, is, px, C_TEXT, VK_REGULAR, 6, 1);
	return h + 2 * top;
}

static int facts(const struct sc_app *a, int x, int y, int w)
{
	int y0 = y, n = 0;
	char t[600], b[40], c[40];
#define FACT(what, is) (y += fact(x, y, w, what, is, n++))
	if (!a->itself) {                                     /* (what updates itself has a number of its own that is not known here) */
		if (a->have[0]) FACT("Version", a->have);
		if (a->newest[0] && (a->where == SC_NONE || a->update)) FACT(a->where == SC_NONE ? "Version" : "Newest version", a->newest);
	}
	if (a->where == SC_NONE && a->download > 0) {
		snprintf(t, sizeof t, a->size > 0 ? "%s to download, %s on the disk" : "%s to download", bytes(a->download, b, sizeof b), bytes(a->size, c, sizeof c));
		FACT("Size", t);
	} else if (a->size > 0) FACT("Size", bytes(a->size, b, sizeof b));
	if (SC(a, FROM)[0]) FACT("Made by", SC(a, FROM));
	FACT("Internet", a->internet ? "Yes. Settings, Apps can take it away" : a->system ? "Yes, as a part of the system" : "No");
	if (SC(a, USES)[0]) {
		struct sc_app *u = sc_find(apps, napps, SC(a, USES));
		snprintf(t, sizeof t, u && u->where == SC_NONE ? "%s, which is installed with it" : "%s", u ? SC(u, NAME) : SC(a, USES));
		FACT("Needs", t);
	}
	if (SC(a, PLACE)[0]) { snprintf(t, sizeof t, "~/%s", SC(a, PLACE)); FACT("Its folder", t); }
	if (a->itself) FACT("Updates", "It updates itself when it starts");
#undef FACT
	return y - y0;
}

static void detail(const struct sc_app *a, struct vui_rect area, int x, int w)
{
	int y = area.y, p = S(&ui, LOOK_GROUP), ic = S(&ui, 72), bh = S(&ui, 38);
	vui_scroll_begin(&ui, area, detail_h, &detail_off);
	app_icon(a, x, y, ic);
	int tx = x + ic + S(&ui, 18), tw = x + w - tx;
	vui_text(&ui, tx, y + S(&ui, 6), S(&ui, 34), SC(a, NAME), S(&ui, 26), C_TEXT, VK_SEMIBOLD, tw);
	vui_text(&ui, tx, y + S(&ui, 40), S(&ui, 22), SC(a, ABOUT)[0] ? SC(a, ABOUT) : a->local ? "Made for this computer" : "", S(&ui, 14), C_TEXT2, VK_REGULAR, tw);
	y += ic + S(&ui, 20);
	/* buttons, and how it stands */
	int id = ui.nid, bx = x;
	if (main_button(a, R(bx, y, S(&ui, 130), bh))) bx += S(&ui, 138);
	ui.nid = id + 1;
	if (removable(a)) {
		if (a->update) { if (vui_button(&ui, R(bx, y, S(&ui, 110), bh), "Open", 0, 1)) launch(a->id); bx += S(&ui, 118); }
		if (vui_button(&ui, R(bx, y, S(&ui, 110), bh), "Remove", 0, 1)) ask_remove(a);
		bx += S(&ui, 118);
	}
	ui.nid = id + 3;
	char t[300];
	state_words(a, t, sizeof t);
	bx += bx > x ? S(&ui, 6) : 0;
	if (a->doing[0] && a->total > 0) {
		vui_text(&ui, bx, y, S(&ui, 24), t, S(&ui, 13), C_TEXT, VK_REGULAR, x + w - bx);
		progress(a, bx, y + S(&ui, 28), x + w - bx > S(&ui, 320) ? S(&ui, 320) : x + w - bx);
	} else if (!a->error[0]) vui_text(&ui, bx, y, bh, t, S(&ui, 13), a->doing[0] ? C_TEXT : C_TEXT2, VK_REGULAR, x + w - bx);
	y += bh + S(&ui, LOOK_GROUP);
	if (a->error[0] && !a->doing[0]) {
		int h = para(0, 0, w - 2 * p, a->error, S(&ui, 14), 0, VK_REGULAR, 6, 0);
		vui_card(&ui, R(x, y, w, h + S(&ui, 28)));
		para(x + p, y + S(&ui, 14), w - 2 * p, a->error, S(&ui, 14), VK_RGB(LOOK_ERROR), VK_REGULAR, 6, 1);
		y += h + S(&ui, 28 + LOOK_INSET);
	}
	const char *about = SC(a, TEXT);
	if (a->local) about = "This app is not in Voidix's list. It was made for this computer, so it cannot be installed again from here once it is removed.";
	if (about[0]) {                                       /* paragraphs, a little apart */
		int hh = 0;
		for (int draw = 0; draw < 2; draw++) {
			int py = y + S(&ui, 16);
			for (const char *l = about; *l; l += strcspn(l, "\n"), l += *l == '\n') {
				char one[900];
				snprintf(one, sizeof one, "%.*s", (int)strcspn(l, "\n"), l);
				py += para(x + p, py, w - 2 * p, one, S(&ui, 14), C_TEXT, VK_REGULAR, 12, draw) + S(&ui, 8);
			}
			hh = py - y + S(&ui, 8);
			if (!draw) vui_card(&ui, R(x, y, w, hh));
		}
		y += hh + S(&ui, LOOK_INSET);
	}
	if (SC(a, NOTE)[0]) {
		vui_section(&ui, x, y, w, "Good to know");
		y += S(&ui, VUI_SECTION);
		int hh = 0;
		for (int draw = 0; draw < 2; draw++) {
			int py = y + S(&ui, 14);
			for (const char *l = SC(a, NOTE); *l; l += strcspn(l, "\n"), l += *l == '\n') {
				char one[900];
				snprintf(one, sizeof one, "%.*s", (int)strcspn(l, "\n"), l);
				if (draw) vk_circle(ui.cv, (float)VX(&ui, x + p + S(&ui, 3)), (float)VY(&ui, py + S(&ui, 10)), (float)S(&ui, 2), C_TEXT2);
				py += para(x + p + S(&ui, 16), py, w - 2 * p - S(&ui, 16), one, S(&ui, 14), C_TEXT, VK_REGULAR, 12, draw) + S(&ui, 8);
			}
			hh = py - y + S(&ui, 6);
			if (!draw) vui_card(&ui, R(x, y, w, hh));
		}
		y += hh + S(&ui, LOOK_INSET);
	}
	vui_section(&ui, x, y, w, "Details");
	y += S(&ui, VUI_SECTION);
	struct vk_canvas *cv = ui.cv, none = { 1, 1, (uint32_t[1]){ 0 } };
	ui.cv = &none;                                        /* the height first: the card lies under the lines */
	int h = facts(a, x + p, y, w - 2 * p);
	ui.cv = cv;
	vui_card(&ui, R(x, y, w, h + S(&ui, 8)));
	facts(a, x + p, y + S(&ui, 4), w - 2 * p);
	y += h + S(&ui, 8 + LOOK_MARGIN);
	vui_scroll_end(&ui);
	detail_h = y - area.y;
}

/* ---- questions ----------------------------------------------------------------------------------------------------------------- */

static void draw_modal(struct vk_canvas *c)
{
	struct sc_app *a = modal == M_MESSAGE ? NULL : sc_find(apps, napps, modal_id);
	if (modal != M_MESSAGE && !a) { modal = M_NONE; return; }
	char title[120], text[700], b[40], data[300] = "";
	const char *yes = "OK", *name = a ? SC(a, NAME) : "";
	if (modal == M_MESSAGE) { snprintf(title, sizeof title, "Apps"); snprintf(text, sizeof text, "%s", modal_text); }
	else if (modal == M_UPDATE) {
		snprintf(title, sizeof title, "Close %.60s and update it?", name);
		snprintf(text, sizeof text, "%s is open. It is closed when the update is ready. Save what you are doing in it first.", name);
		yes = "Update";
	} else {
		snprintf(title, sizeof title, "Remove %.60s?", name);
		int n = snprintf(text, sizeof text, "This deletes the app%s%s%s.", a->size > 0 ? " (" : "", a->size > 0 ? bytes(a->size, b, sizeof b) : "", a->size > 0 ? ")" : "");
		if (a->running) n += snprintf(text + n, sizeof text - (size_t)n, " It is open and will be closed.");
		if (a->where == SC_SYSTEM) n += snprintf(text + n, sizeof text - (size_t)n, " It came with the system, so it is gone after the next restart.");
		if (a->local) snprintf(text + n, sizeof text - (size_t)n, " It is not in Voidix's list and cannot be installed again from here.");
		else snprintf(text + n, sizeof text - (size_t)n, " You can install it again at any time.");
		if (!SC(a, DATA)[0] && !a->local) { size_t l = strlen(text); snprintf(text + l, sizeof text - l, " Your files stay."); }
		if (SC(a, DATA)[0]) snprintf(data, sizeof data, "%s", SC(a, DATA));
		yes = "Remove";
	}
	vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x000000, 150));
	int p = S(&ui, 24), w = S(&ui, 440), tw = w - 2 * p, px = S(&ui, 14), bh = S(&ui, 38), bw = S(&ui, 110);
	if (w > c->w - S(&ui, 32)) { w = c->w - S(&ui, 32); tw = w - 2 * p; }
	int th = para(0, 0, tw, text, px, 0, VK_REGULAR, 12, 0), dh = 0, dw = tw - S(&ui, 60);
	if (data[0]) dh = S(&ui, 20) + para(0, 0, dw, data, S(&ui, 13), 0, VK_REGULAR, 4, 0) + S(&ui, 24);
	int h = p + S(&ui, 34) + th + dh + S(&ui, 22) + bh + p;
	struct vui_rect r = R((c->w - w) / 2, (c->h - h) / 2, w, h);
	vui_popup(&ui, r);
	int x = r.x + p, y = r.y + p;
	vui_text(&ui, x, y - S(&ui, 2), S(&ui, 26), title, S(&ui, 18), C_TEXT, VK_SEMIBOLD, tw);
	y += S(&ui, 34);
	para(x, y, tw, text, px, C_TEXT2, VK_REGULAR, 12, 1);
	y += th;
	ui.nid = 9000;                                        /* (numbers of its own: the page under it can change meanwhile) */
	if (dh) {
		y += S(&ui, 16);
		vui_text(&ui, x, y, S(&ui, 20), "Also delete", px, C_TEXT, VK_SEMIBOLD, dw);
		para(x, y + S(&ui, 20), dw, data, S(&ui, 13), C_TEXT2, VK_REGULAR, 4, 1);
		if (vui_toggle(&ui, r.x + r.w - p - S(&ui, 44), y + S(&ui, 6), with_data, 1)) { with_data = !with_data; vwin_redraw(win); }
	}
	int by = r.y + r.h - p - bh, right = r.x + r.w - p - bw;
	ui.nid = 9010;
	int ok = vui_button(&ui, R(right, by, bw, bh), yes, modal == M_REMOVE ? 2 : 1, 1);
	int no = modal != M_MESSAGE && vui_button(&ui, R(right - bw - S(&ui, 8), by, bw, bh), "Cancel", 0, 1);
	if (ok && modal == M_UPDATE) start_install(a, 1);
	if (ok && modal == M_REMOVE) work("remove", a->id, with_data ? "--data" : NULL);
	if (ok || no) { modal = M_NONE; vwin_redraw(win); }
}

/* ---- the window ---------------------------------------------------------------------------------------------------------------- */

#define PAGE_TOP 106
#define PAGE_Y 57

static void sidebar(void)
{
	int y = S(&ui, VUI_SIDE_TOP + 46), up = updates();
	char n[12];
	snprintf(n, sizeof n, "%d", up);
	for (int i = 0; i < PG_N; i++) {
		if (i == PG_GAMES) y += S(&ui, 13);
		if (vui_side_row(&ui, y, pages[i].icon, pages[i].name, i == PG_UPDATES && up ? n : NULL, page == i && !search[0])) {
			if (page == i) scroll_off[i] = 0;
			page = i;
			open_id[0] = search[0] = 0;
			vui_focus(&ui, -1);
			vwin_redraw(win);
		}
		y += S(&ui, VUI_SIDE_STEP);
	}
}

static void empty(int x, int y, int w, const char *title, const char *text)
{
	int s = S(&ui, 40);
	vk_icon(ui.cv, VK_ICON_STORE, VX(&ui, x + (w - s) / 2), VY(&ui, y), s, C_OFF);
	int tw = vk_text_width(ui.font, VK_SEMIBOLD, S(&ui, 16), title), dw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 14), text);
	vui_text(&ui, x + (w - tw) / 2, y + s + S(&ui, 12), S(&ui, 24), title, S(&ui, 16), C_TEXT, VK_SEMIBOLD, w);
	if (dw > w) dw = w;
	vui_text(&ui, x + (w - dw) / 2, y + s + S(&ui, 38), S(&ui, 22), text, S(&ui, 14), C_TEXT2, VK_REGULAR, w);
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	/* While a question is open the page under it is only looked at. */
	int press = ui.press, click = ui.click, scroll = ui.scroll, mx = ui.mx, my = ui.my, m = modal;
	if (m) { ui.press = ui.click = ui.scroll = 0; ui.mx = ui.my = -1; ui.focus = -1; }
	int sw = S(&ui, LOOK_SIDEBAR);
	vui_header(&ui, "Apps", S(&ui, PAGE_TOP));
	vui_side(&ui, c->h);
	search_id = ui.nid;
	char before[sizeof search];
	memcpy(before, search, sizeof search);
	vui_search(&ui, R(S(&ui, 10), S(&ui, VUI_SIDE_TOP + 2), sw - S(&ui, 20), S(&ui, 36)), search, sizeof search, "Search", "Ctrl+F");
	if (strcmp(before, search)) { find_off = 0; open_id[0] = 0; vwin_redraw(win); }
	sidebar();

	int left = sw + S(&ui, 1), margin = S(&ui, c->w < S(&ui, 760) ? 16 : LOOK_MARGIN);
	struct vui_rect area = R(left, S(&ui, PAGE_TOP), c->w - left, c->h - S(&ui, PAGE_TOP));
	int x = left + margin, cw = c->w - left - 2 * margin;
	const struct sc_app *a = open_id[0] ? sc_find(apps, napps, open_id) : NULL;
	int up = updates(), bh = S(&ui, 36);
	if (a) {
		ui.nid = 100;
		if (cw > S(&ui, 760)) { x += (cw - S(&ui, 760)) / 2; cw = S(&ui, 760); }
		int bx = x - S(&ui, 8);
		if (vui_tool(&ui, &bx, S(&ui, PAGE_Y), VK_ICON_BACK, search[0] ? "Search" : pages[page].name, 1, 0)) { open_id[0] = 0; vwin_redraw(win); }
		detail(a, area, x, cw);
	} else {
		open_id[0] = 0;
		ui.nid = 200;
		vui_text(&ui, x, S(&ui, PAGE_Y), S(&ui, 36), search[0] ? "Search" : pages[page].name, S(&ui, 26), C_TEXT, VK_SEMIBOLD, cw);
		if (page == PG_UPDATES && !search[0]) {
			int bx = x + cw - S(&ui, 160);
			if (vui_button(&ui, R(bx, S(&ui, PAGE_Y), S(&ui, 160), bh), checking.doing[0] ? "Checking..." : "Check for updates", 0, !checking.doing[0])) work("check", NULL, NULL);
			if (up > 1 && vui_button(&ui, R(bx - S(&ui, 118), S(&ui, PAGE_Y), S(&ui, 110), bh), "Update all", 1, 1))
				for (int i = 0; i < napps; i++) if (apps[i].update && !apps[i].doing[0] && !apps[i].running) start_install(&apps[i], 0);
		}
		ui.nid = 210;
		int *off = search[0] ? &find_off : &scroll_off[page], y = area.y + S(&ui, 6);
		vui_scroll_begin(&ui, area, page_h, off);
		if (checking.error[0] && page == PG_UPDATES && !search[0]) y += para(x, y, cw, checking.error, S(&ui, 14), VK_RGB(LOOK_ERROR), VK_REGULAR, 4, 1) + S(&ui, 12);
		int h = cards(x, y, cw), known = 0;
		for (int i = 0; i < napps; i++) known += !apps[i].local;
		if (!h && page == PG_UPDATES && !search[0]) empty(x, area.y + S(&ui, 110), cw, "Everything is up to date", "Check for updates asks Voidix's page and the makers of your apps.");
		else if (!h && search[0]) empty(x, area.y + S(&ui, 110), cw, "Nothing found", "No app has that in its name or description.");
		else if (!h && !known) empty(x, area.y + S(&ui, 110), cw, "The list of apps is not here yet", "Updates, Check for updates fetches it.");
		vui_scroll_end(&ui);
		page_h = y + h - area.y + S(&ui, LOOK_MARGIN - LOOK_INSET);
	}
	/* a thin scroll bar */
	int full = a ? detail_h : page_h, at = a ? detail_off : search[0] ? find_off : scroll_off[page];
	if (full > area.h) {
		int th = (int)((long long)area.h * area.h / full), ty = (int)((long long)at * area.h / full);
		vk_rrect(c, (float)(c->w - S(&ui, 8)), (float)(area.y + ty + S(&ui, 2)), (float)S(&ui, 4), (float)(th - S(&ui, 4)), (float)S(&ui, 2), C_OFF);
	}
	if (m) {
		ui.press = press; ui.click = click; ui.scroll = scroll; ui.mx = mx; ui.my = my;
		draw_modal(c);
	}
	vui_end(&ui);
}

/* ---- what changed -------------------------------------------------------------------------------------------------------------- */

static void reload(void)
{
	napps = sc_load(&apps, &apps_cap, napps);
	loads++;
	sc_state(&checking);
	vwin_redraw(win);
}

/* A file in one of the watched folders: only how far some work is, or something that means reading everything again. */
static void changed(struct vwin *w, int fd, void *ud)
{
	(void)w;
	int states = *(int *)ud, all = 0, some = 0;
	char buf[8192] __attribute__((aligned(__alignof__(struct inotify_event))));
	ssize_t n;
	while ((n = read(fd, buf, sizeof buf)) > 0)
		for (char *p = buf; p < buf + n; p += sizeof(struct inotify_event) + ((struct inotify_event *)p)->len) {
			struct inotify_event *e = (struct inotify_event *)p;
			if (e->mask & IN_Q_OVERFLOW) all = 1;
			if (!e->len) continue;
			size_t l = strlen(e->name);
			if (l > 4 && !strcmp(e->name + l - 4, ".new")) continue;                            /* sc_write's own */
			if (e->wd != states) { all = 1; continue; }
			if (!strncmp(e->name, ".lock", 5) || (l > 4 && !strcmp(e->name + l - 4, ".log"))) continue;
			if (e->mask & IN_DELETE) { all = 1; continue; }
			struct sc_app *a = !strcmp(e->name, ".check") ? &checking : sc_find(apps, napps, e->name);
			if (a) { sc_state(a); some = 1; }
		}
	if (all) reload();
	else if (some) vwin_redraw(win);
}

static void watch(void)
{
	static int states;
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd < 0) return;
	const unsigned what = IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE | IN_CREATE;
	mkdir(sc_path(SC_RUN), 0755);
	mkdir(sc_path(SC_APPS), 0755);
	mkdir(sc_path(SC_STORE), 0755);
	states = inotify_add_watch(fd, sc_path(SC_RUN), IN_MOVED_TO | IN_DELETE);
	inotify_add_watch(fd, sc_path(SC_APPS), what);
	inotify_add_watch(fd, sc_path(SC_STORE), what);
	inotify_add_watch(fd, sc_path("/var/lib/vx"), IN_MOVED_TO | IN_CLOSE_WRITE);
	vwin_watch_fd(win, fd, changed, &states);
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button) { (void)w; vui_pointer(&ui, what, x, y, button); }
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; vui_scroll(&ui, dy); }
static void on_resized(struct vwin *w) { ui.s = w->scale; }
/* (An app may have been opened or closed: nothing tells us. All other changes come through changed().) */
static void on_focus(struct vwin *w, int has) { if (has) sc_look_running(apps, napps); vwin_redraw(w); }
static void on_timer(struct vwin *w) { if (quit_at && vwin_now_ms() >= quit_at) vwin_quit(w); }

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	if ((mods & VW_CTRL) && code == KEY_W) { vwin_quit(w); return; }
	if (modal) {
		if (code == KEY_ESC) { modal = M_NONE; vwin_redraw(w); }
		return;
	}
	if ((mods & VW_CTRL) && code == KEY_F) { vui_focus(&ui, search_id); vwin_redraw(w); return; }
	if (code == KEY_ESC && open_id[0] && ui.focus < 0) { open_id[0] = 0; vwin_redraw(w); return; }
	vui_key(&ui, code, ch, mods);
}

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus };

int main(int argc, char **argv)
{
	const char *at = NULL;
	int secs = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--page") && i + 1 < argc) at = argv[++i];
		else if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
		else return store_command(argc, argv);
	}
	signal(SIGPIPE, SIG_IGN);
	win = vwin_create("Apps", "apps", LOOK_WIDTH(640), 640, 620, 440, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	vwin_page(win);
	watch();
	reload();
	for (int i = 0; at && i < PG_N; i++) if (!strcmp(at, pages[i].key)) { page = i; at = NULL; }
	if (at) open_app(at);
	if (secs) { quit_at = vwin_now_ms() + secs * 1000L; vwin_wake_at(win, quit_at); }
	vwin_run(win);
	vwin_destroy(win);
	return 0;
}
