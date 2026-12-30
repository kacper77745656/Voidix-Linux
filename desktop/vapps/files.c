/* vfiles: the Files app. Runs as root and is one of our own (trusted) apps, so it sees the whole
 * home folder, including the hidden folders.
 *
 *   Places    Home, Documents, Downloads, Gallery and the Trash (the Trash folder itself is hidden in the home folder's list)
 *   Folder    browse and open, copy / cut / paste, rename, new folder, move to the Trash, and search by name (this folder and
 *             everything below it)
 *   Trash     restore, delete for good, empty
 *   Opening   a built-in table decides the app by the file's ending (.txt, .vxd: word processor; pictures, PDF, web files:
 *             Chromium); anything else asks which app. A trusted app opens the file where it is. A sandboxed app cannot see the
 *             home folder, so the file is copied into ~/Downloads first and the app opens that copy; the apps asked for through
 *             /run/vinit/apps ("launch ID FILE"). An app that needs a file only while it reads it (`keeps-file = no` in its
 *             description: V-Media) gets a hidden copy, VWIN_HANDED and the name, and removes it itself.
 *
 * The file work itself is in fops.c. Copying, moving and deleting run in a child process that reports over a pipe, so the
 * window stays alive and the work can be cancelled. For tests, VFILES_HOME names the home folder and VFILES_ROOT puts the app
 * list, the trusted lists and the launch socket under another folder.
 */
#define _GNU_SOURCE
#include "fops.h"
#include "media.h"
#include "vui.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define APPS_GID 20000
#define ROWH 38
#define SIDEBAR LOOK_SIDEBAR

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
static void rearm(void);
static void scan_drives(void);
static int media_fd = -1, sidebar_scroll;
static int search_fid = -1, modal_fid = -1;      /* the widget numbers of the text fields drawn in this picture */
static char *home = vk_nothing;           /* (vk_set texts: the memory they need, 2026-12-06) */
static int dbg;                           /* VFILES_DEBUG: say what happens on stderr (for the tests) */
static long long quit_at;
/* Opened by Writer's Open:
   the file to open given to Files is Writer's socket (writer.c, cmd_open). Then only folders and the documents Writer opens
   (.vxd, .txt) are listed, the Trash is not offered, and opening a document sends "open PATH" to that Writer, which opens it
   (in its own window if that is still blank), and Files closes. */
static char *pick_sock = vk_nothing;
static int pick_quit_after_launch;
/* Which app asked (2026-11-24: the Spreadsheet and the Database have the same Open): known by the folder of its socket. */
static const struct { const char *dir, *app, *ext1, *ext2; } pickers[] = {
	{ "/run/vwriter/", "writer", ".vxd", ".txt" }, { "/run/vwriter/picture-", "writer", ".png", ".jpg" }, { "/run/vsheet/", "spreadsheet", ".vxs", NULL }, { "/run/vbase/", "database", ".vxb", NULL },
};
static int pick_kind;                     /* index in pickers[] */
static int pick_shows(const char *name, int type);

/* ---- small helpers ------------------------------------------------------------------------------------------------------ */

static int pj(char *out, size_t cap, const char *dir, const char *name)
{
	size_t a = strlen(dir), b = strlen(name);
	if (a + 1 + b + 1 > cap) return -1;
	memcpy(out, dir, a);
	out[a] = '/';
	memcpy(out + a + 1, name, b + 1);
	return 0;
}

/* Copy a string, cut off if it does not fit. */
static void cp(char *d, size_t n, const char *s)
{
	size_t l = strlen(s);
	if (l >= n) l = n - 1;
	memmove(d, s, l);
	d[l] = 0;
}

static const char *base_of(const char *p)
{
	const char *s = strrchr(p, '/');
	return s ? s + 1 : p;
}

static int has_ctrl(const char *s)
{
	for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127) return 1;
	return 0;
}

static void fmt_size(uint64_t b, char *o, size_t n)
{
	if (b < 1000) snprintf(o, n, "%llu B", (unsigned long long)b);
	else if (b < 1000000) snprintf(o, n, "%.1f kB", (double)b / 1e3);
	else if (b < 1000000000) snprintf(o, n, "%.1f MB", (double)b / 1e6);
	else snprintf(o, n, "%.2f GB", (double)b / 1e9);
}

static void fmt_time(time_t t, char *o, size_t n)
{
	struct tm tm;
	if (!localtime_r(&t, &tm)) { snprintf(o, n, "-"); return; }
	strftime(o, n, "%d %b %Y %H:%M", &tm);
}

/* The folder part of a path as the user knows it: relative to the home folder ("Documents/Letters"), "Home" for the home itself. */
static void rel_parent(const char *p, char *o, size_t n)
{
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s", p);
	char *sl = strrchr(t, '/');
	if (sl) *sl = 0;
	size_t hl = strlen(home);
	if (!strcmp(t, home)) snprintf(o, n, "Home");
	else if (!strncmp(t, home, hl) && t[hl] == '/') snprintf(o, n, "%s", t + hl + 1);
	else cp(o, n, t);
}

/* ---- the apps (for "open with") ---------------------------------------------------------------------------------------- */

struct app { char id[64], name[64]; int pkg, utrusted, root, reads_once; };
static struct app *apps;                  /* by name (grows as needed; before 2026-12-06 64, the rest could not be chosen) */
static int napps, apps_cap;

static void trim(char *s)
{
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
	char *p = s;
	while (*p && isspace((unsigned char)*p)) p++;
	if (p != s) memmove(s, p, strlen(p) + 1);
}

static int listed_in(const char *p, const char *id)
{
	FILE *f = fopen(p, "re");
	if (!f) return 0;
	char line[256];
	int yes = 0;
	while (!yes && fgets(line, sizeof line, f)) {
		char *h = strchr(line, '#');
		if (h) *h = 0;
		for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n"))
			if (!strcmp(t, id)) { yes = 1; break; }
	}
	fclose(f);
	return yes;
}

static int pkg_trusted(const char *id)
{
	DIR *d = opendir(path("/usr/share/voidix/trusted.d"));
	int yes = 0;
	if (!d) return 0;
	struct dirent *e;
	while (!yes && (e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		if (listed_in(path("/usr/share/voidix/trusted.d/%s", e->d_name), id)) yes = 1;
	}
	closedir(d);
	return yes;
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
		if (n < 5 || strcmp(e->d_name + n - 4, ".app") || n - 4 >= sizeof apps[0].id) continue;
		struct app *g = vk_grow(apps, &apps_cap, napps + 1, sizeof *apps);
		if (!g) break;
		apps = g;
		FILE *f = fopen(path("%s/%s", dir, e->d_name), "re");
		if (!f) continue;
		struct app *a = &apps[napps];
		memset(a, 0, sizeof *a);
		snprintf(a->id, sizeof a->id, "%.*s", (int)n - 4, e->d_name);
		int have = 0;
		for (int i = 0; i < before && !have; i++) have = !strcmp(apps[i].id, a->id);
		if (have) { fclose(f); continue; }
		char line[600];
		int lines = 0, have_cmd = 0;
		while (fgets(line, sizeof line, f) && lines++ < 64) {
			char *hash = strchr(line, '#');
			if (hash && (hash == line || isspace((unsigned char)hash[-1]))) *hash = 0;
			char *eq = strchr(line, '=');
			if (!eq) continue;
			*eq = 0;
			trim(line);
			trim(eq + 1);
			if (!strcmp(line, "name")) snprintf(a->name, sizeof a->name, "%s", eq + 1);
			else if (!strcmp(line, "command")) have_cmd = 1;
			else if (!strcmp(line, "user")) a->root = !strcmp(eq + 1, "root");
			else if (!strcmp(line, "keeps-file")) a->reads_once = !strcmp(eq + 1, "no");
		}
		fclose(f);
		if (!have_cmd || !strcmp(a->id, "files")) continue;
		if (!a->name[0]) cp(a->name, sizeof a->name, a->id);
		a->pkg = pkg_trusted(a->id);
		a->utrusted = a->pkg || listed_in(path("/etc/voidix/trusted"), a->id);
		napps++;
	}
	closedir(d);
}

static void load_apps(void)
{
	napps = 0;
	load_apps_in("/usr/share/apps");
	load_apps_in("/var/apps");                         /* what the Apps app installed (2026-12-24) */
	if (napps > 1) qsort(apps, (size_t)napps, sizeof apps[0], by_name);
}

static int find_app(const char *id)
{
	for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, id)) return i;
	return -1;
}

/* Default readers, then a compatibility reader while the native package is absent. */
static const struct { const char *ext, *app, *fallback; } openers[] = {
	{ "wav", "vmedia" },
	{ "vmedia", "vmedia" }, { "mid", "vmedia" }, { "midi", "vmedia" },
	{ "mp3", "vmusic" }, { "flac", "vmusic" }, { "opus", "vmusic" }, { "ogg", "vmusic" },
	{ "aac", "vmusic" }, { "m4a", "vmusic" }, { "alac", "vmusic" },
	{ "txt", "writer" }, { "vxd", "writer" }, { "vxs", "spreadsheet" }, { "vxb", "database" },
	{ "png", "image", "chromium" }, { "jpg", "image", "chromium" }, { "jpeg", "image", "chromium" },
	{ "webp", "image", "chromium" }, { "gif", "chromium" },
	{ "bmp", "chromium" }, { "svg", "chromium" }, { "avif", "chromium" }, { "ico", "chromium" },
	{ "pdf", "pdf", "chromium" }, { "html", "chromium" }, { "htm", "chromium" }, { "xhtml", "chromium" },
};

static const char *opener_for(const char *name)
{
	const char *dot = strrchr(name, '.');
	if (!dot || dot == name || strlen(dot + 1) > 8) return NULL;
	char ext[16];
	size_t i = 0;
	for (const char *p = dot + 1; *p; p++) ext[i++] = (char)tolower((unsigned char)*p);
	ext[i] = 0;
	for (size_t k = 0; k < sizeof openers / sizeof openers[0]; k++)
		if (!strcmp(openers[k].ext, ext))
			return openers[k].fallback && find_app(openers[k].app) < 0 ? openers[k].fallback : openers[k].app;
	return NULL;
}


/* ---- what is shown --------------------------------------------------------------------------------------------------- */

/* A row: a file of the folder, a search result or a file in the Trash. Its path, and the line under its name (search results
   and the Trash), are in rpool one after the other ("path\0line\0"); the name is the path's last part. Before 2026-12-06 each
   row kept 1.8 KB of fixed text for them. */
struct row { int at, name_at, sub_at; uint64_t size; time_t mtime; int type; int sel; };
static struct row *rows;
static int nrows, cap_rows;
static char *rpool;
static int rpool_len, rpool_cap;
static const char *row_path(const struct row *r) { return rpool + r->at; }
static const char *row_name(const struct row *r) { return rpool + r->at + r->name_at; }
static const char *row_sub(const struct row *r) { return r->sub_at ? rpool + r->at + r->sub_at : ""; }
static int cursor = -1, anchor_row = -1;
static int nclicks;                     /* quick left clicks in a row (counted by on_pointer) */

enum { V_FOLDER, V_TRASH, V_SEARCH };
static int view = V_FOLDER;
static char *cwd = vk_nothing;
static int show_hidden;
static int scroll_off, list_h, content_h;
static char pending_select[256];

static void rows_clear(void) { nrows = 0; rpool_len = 0; }

/* A new row for `path` (sub: its line, or NULL). Neither may point into rpool. */
static struct row *row_add(const char *path, const char *sub)
{
	int pl = (int)strlen(path), sl = sub && sub[0] ? (int)strlen(sub) : 0;
	int need = rpool_len + pl + 1 + (sl ? sl + 1 : 0);
	char *g = vk_grow(rpool, &rpool_cap, need, 1);
	if (!g) return NULL;
	rpool = g;
	struct row *nr = vk_grow(rows, &cap_rows, nrows + 1, sizeof *rows);
	if (!nr) return NULL;
	rows = nr;
	struct row *r = &rows[nrows++];
	memset(r, 0, sizeof *r);
	r->at = rpool_len;
	memcpy(rpool + rpool_len, path, (size_t)pl + 1);
	const char *slash = strrchr(path, '/');
	r->name_at = slash ? (int)(slash - path) + 1 : 0;
	if (sl) { r->sub_at = pl + 1; memcpy(rpool + rpool_len + pl + 1, sub, (size_t)sl + 1); }
	rpool_len = need;
	return r;
}

static int count_sel(void) { int n = 0; for (int i = 0; i < nrows; i++) n += rows[i].sel; return n; }
static int first_sel(void) { for (int i = 0; i < nrows; i++) if (rows[i].sel) return i; return -1; }
static void select_only(int i) { for (int k = 0; k < nrows; k++) rows[k].sel = k == i; }
static void select_range(int a, int b)
{
	if (a > b) { int t = a; a = b; b = t; }
	for (int k = 0; k < nrows; k++) rows[k].sel = k >= a && k <= b;
}

static char status[320];
static long long status_until;
static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(status, sizeof status, fmt, ap);
	va_end(ap);
	status_until = vwin_now_ms() + 6000;
	vwin_redraw(win);
}

/* After the rows were rebuilt: select the wanted name (a new folder, a renamed file, the folder we came from) and show it. */
static void apply_pending_select(void)
{
	if (!pending_select[0]) return;
	for (int i = 0; i < nrows; i++)
		if (!strcmp(row_name(&rows[i]), pending_select)) {
			select_only(i);
			cursor = anchor_row = i;
			int y0 = i * S(&ui, ROWH);
			if (list_h > 0) {
				if (y0 < scroll_off) scroll_off = y0;
				else if (y0 + S(&ui, ROWH) > scroll_off + list_h) scroll_off = y0 + S(&ui, ROWH) - list_h;
			}
			break;
		}
	pending_select[0] = 0;
}

static int load_folder(void)
{
	struct fentry *e = NULL;
	int n = fops_list(cwd, show_hidden, &e);
	if (n < 0) return -1;
	rows_clear();
	int in_home = !strcmp(cwd, home);
	for (int i = 0; i < n; i++) {
		if (in_home && !strcmp(e[i].name, "Trash")) continue;     /* the Trash is shown as a place of its own */
		if (media_for(cwd) && (e[i].link || e[i].type == FT_OTHER)) continue;
		if (!pick_shows(e[i].name, e[i].type)) continue;
		char p[PATH_MAX];
		if (pj(p, sizeof p, cwd, e[i].name)) continue;
		struct row *r = row_add(p, NULL);
		if (!r) break;
		r->size = e[i].size;
		r->mtime = e[i].mtime;
		r->type = e[i].type;
		if (dbg) fprintf(stderr, "listed %s\n", row_name(r));
	}
	free(e);
	return 0;
}

static int load_trash(void)
{
	struct ftrash *t = NULL;
	int n = fops_trash_list(home, &t);
	if (n < 0) return -1;
	rows_clear();
	for (int i = 0; i < n; i++) {
		char tdir[PATH_MAX], p[PATH_MAX], sub[512];
		pj(tdir, sizeof tdir, home, "Trash");
		if (pj(p, sizeof p, tdir, t[i].name)) continue;
		rel_parent(t[i].from[0] ? t[i].from : home, sub, sizeof sub);
		struct row *r = row_add(p, sub);
		if (!r) break;
		r->size = t[i].size;
		r->mtime = t[i].when;
		r->type = t[i].type;
	}
	free(t);
	return 0;
}

/* ---- searching ----------------------------------------------------------------------------------------------------------- */

static struct fsearch *srch;
static int search_done, search_nrows_seen;
static char *search_root = vk_nothing;
static char search_buf[200], search_last[200];
static long long search_due;

static void search_stop(void)
{
	if (srch) { fsearch_free(srch); srch = NULL; }
	search_done = 1;
}

static void search_sync(void)
{
	if (!srch) return;
	int n = 0;
	const struct fhit *h = fsearch_hits(srch, &n);
	size_t rl = strlen(search_root);
	int in_home = !strcmp(search_root, home);
	for (; search_nrows_seen < n; search_nrows_seen++) {
		const struct fhit *x = &h[search_nrows_seen];
		const char *xp = fsearch_path(srch, x);
		if (in_home && !strncmp(xp, "Trash/", 6)) continue;
		if (media_for(search_root) && x->type == FT_OTHER) continue;
		if (!pick_shows(base_of(xp), x->type)) continue;
		char p[PATH_MAX], sub[512];
		size_t xl = strlen(xp);
		if (rl + 1 + xl >= sizeof p) continue;
		memcpy(p, search_root, rl);
		p[rl] = '/';
		memcpy(p + rl + 1, xp, xl + 1);
		rel_parent(p, sub, sizeof sub);
		struct row *r = row_add(p, sub);
		if (!r) return;
		r->size = x->size;
		r->mtime = x->mtime;
		r->type = x->type;
	}
}

static void search_start(void)
{
	search_stop();
	snprintf(search_last, sizeof search_last, "%s", search_buf);
	if (view != V_SEARCH) vk_set(&search_root, "%s", cwd);
	srch = fsearch_start(search_root, search_buf, show_hidden);
	view = V_SEARCH;
	rows_clear();
	cursor = anchor_row = -1;
	scroll_off = 0;
	search_nrows_seen = 0;
	search_done = srch == NULL;
	if (!srch) say("Cannot search here: %s", strerror(errno));
}

static void refresh(void);
/* The text in the search field changed (or Enter/Escape): start the search, or leave it when the field is empty. */
static void apply_search(void)
{
	search_due = 0;
	if (!strcmp(search_buf, search_last)) return;
	if (!search_buf[0]) {
		search_stop();
		search_last[0] = 0;
		if (view == V_SEARCH) { view = V_FOLDER; scroll_off = 0; refresh(); }
		return;
	}
	search_start();
}

static void refresh(void)
{
	if (view == V_TRASH) load_trash();
	else if (view == V_SEARCH) search_start();
	else if (load_folder()) say("Cannot read this folder: %s", strerror(errno));
	cursor = anchor_row = -1;
	apply_pending_select();
	vwin_redraw(win);
}

/* ---- going places ------------------------------------------------------------------------------------------------------- */

#define HIST 32
static char *hist[HIST];                /* "\1" is the Trash; each as long as its path (review 2026-12-06: was 32 x 4 KB) */
static int nhist;

static void hist_push(void)
{
	const char *cur = view == V_TRASH ? "\1" : cwd;
	if (nhist && !strcmp(hist[nhist - 1], cur)) return;
	char *p = strdup(cur);
	if (!p) return;
	if (nhist == HIST) { free(hist[0]); memmove(hist, hist + 1, sizeof hist[0] * (HIST - 1)); nhist--; }
	hist[nhist++] = p;
}

static void reset_view(void)
{
	search_stop();
	search_buf[0] = search_last[0] = 0;
	search_due = 0;
	scroll_off = 0;
	cursor = anchor_row = -1;
	vui_focus(&ui, -1);
}

static int enter_folder(const char *p, int push)
{
	char rp[PATH_MAX];
	if (!realpath(p, rp)) { say("Cannot open that folder: %s", strerror(errno)); return -1; }
	struct media *m = media_for(rp);
	if (!fops_inside(home, rp) && (!m || !m->mounted)) { say("That folder is outside your files and connected drives."); return -1; }
	struct stat st;
	if (stat(rp, &st) || !S_ISDIR(st.st_mode)) { say("That is not a folder."); return -1; }
	if (push) hist_push();
	char old[PATH_MAX];
	snprintf(old, sizeof old, "%s", cwd);
	reset_view();
	if (vk_set(&cwd, "%s", rp)) { say("Out of memory."); return -1; }
	view = V_FOLDER;
	pending_select[0] = 0;
	if (fops_inside(cwd, old) && strcmp(cwd, old)) {       /* came up from below: select the folder we left */
		const char *rest = old + strlen(cwd);
		if (*rest == '/') rest++;
		const char *slash = strchr(rest, '/');
		snprintf(pending_select, sizeof pending_select, "%.*s", slash ? (int)(slash - rest) : (int)strlen(rest), rest);
	}
	if (load_folder()) { say("Cannot read this folder: %s", strerror(errno)); rows_clear(); }
	apply_pending_select();
	if (dbg) fprintf(stderr, "entered %s: %d rows\n", cwd, nrows);
	vwin_redraw(win);
	return 0;
}

static void enter_trash(int push)
{
	if (push) hist_push();
	reset_view();
	view = V_TRASH;
	if (load_trash()) { say("Cannot read the Trash: %s", strerror(errno)); rows_clear(); }
	vwin_redraw(win);
}

static void go_back(void)
{
	if (view == V_SEARCH) { reset_view(); view = V_FOLDER; refresh(); return; }
	if (!nhist) return;
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s", hist[--nhist]);
	free(hist[nhist]);
	if (t[0] == '\1') enter_trash(0);
	else if (enter_folder(t, 0)) { /* gone: stay */ }
}

static void go_up(void)
{
	if (view == V_SEARCH) { reset_view(); view = V_FOLDER; refresh(); return; }
	if (view == V_TRASH) { enter_folder(home, 1); return; }
	if (!strcmp(cwd, home)) return;
	struct media *m = media_for(cwd);
	if (m && !strcmp(cwd, m->mountpoint)) { enter_folder(home, 1); return; }
	char t[PATH_MAX];
	snprintf(t, sizeof t, "%s", cwd);
	char *sl = strrchr(t, '/');
	if (sl && sl != t) *sl = 0;
	enter_folder(t, 1);
}

/* ---- modal dialogs and the context menu -------------------------------------------------------------------------------- */

enum { M_NONE, M_NAME, M_CONFIRM, M_OPENWITH, M_MESSAGE };
enum {
	A_NONE, A_OPEN, A_OPENWITH, A_CUT, A_COPY, A_PASTE, A_RENAME, A_TRASH, A_NEWFOLDER, A_SELECTALL, A_RESTORE, A_DELFOREVER,
	A_EMPTYTRASH, A_REFRESH, A_HIDDEN
};
static int modal, modal_act, modal_fresh;
static char modal_title[96], modal_text[600], modal_field[256], *modal_target = vk_nothing;

static void show_message(const char *title, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void show_message(const char *title, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(modal_text, sizeof modal_text, fmt, ap);
	va_end(ap);
	snprintf(modal_title, sizeof modal_title, "%s", title);
	modal = M_MESSAGE;
	vwin_redraw(win);
}

struct mitem { const char *label; int act; int enabled; int line_before; };
static int menu_open, menu_x, menu_y, menu_n;
static struct mitem menu[10];

/* ---- the clipboard (files) ---------------------------------------------------------------------------------------------- */

static char **clip;
static int nclip, clip_cut;

static void clip_clear(void)
{
	for (int i = 0; i < nclip; i++) free(clip[i]);
	free(clip);
	clip = NULL;
	nclip = 0;
}

static int in_clip_cut(const char *p)
{
	if (!clip_cut) return 0;
	for (int i = 0; i < nclip; i++) if (!strcmp(clip[i], p)) return 1;
	return 0;
}

/* ---- jobs: copy, move, trash, delete ... in a child process ------------------------------------------------------------ */

enum { J_COPY, J_MOVE, J_TRASH, J_REMOVE, J_RESTORE, J_EMPTY, J_OPENCOPY };

struct jobspec { int kind, n, share, handed; char **p; char dst[PATH_MAX]; };

static struct {
	int active;
	pid_t pid;
	int fd, kind, cancelled, failed, nerr, ok_items;
	long long start;
	uint64_t total, done;
	char err[3][320];
	char result[1024];
	char launch_id[64];
	int launch_cls;
	uint32_t drop_token;  /* keep the chosen viewer across a sandbox copy */
	char buf[2048];
	size_t blen;
} job;

static volatile sig_atomic_t stop_flag;
static void on_term(int s) { (void)s; stop_flag = 1; }

static int out_fd;
static uint64_t child_base;
static long long child_last_ms;

static long long mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void say_parent(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say_parent(const char *fmt, ...)
{
	char b[1024];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n > 0) (void)!write(out_fd, b, (size_t)(n < (int)sizeof b ? n : (int)sizeof b - 1));
}

static int child_progress(uint64_t done, void *ud)
{
	(void)ud;
	long long t = mono_ms();
	if (t - child_last_ms >= 80) { child_last_ms = t; say_parent("P %llu\n", (unsigned long long)(child_base + done)); }
	return stop_flag;
}

static void clean_text(char *s) { for (; *s; s++) if ((unsigned char)*s < 32) *s = '?'; }

static void child_error(const char *name, int err)
{
	char n[256];
	snprintf(n, sizeof n, "%s", name);
	clean_text(n);
	say_parent("E %s: %s\n", n, err == ECANCELED ? "cancelled" : fops_why(err));
}

/* Copies for one opening that no app has read (it did not start, or ended first). An app reads its copy within seconds. */
static void drop_handed(const char *dir)
{
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	DIR *d = fd < 0 ? NULL : fdopendir(fd);
	if (!d) { if (fd >= 0) close(fd); return; }
	struct dirent *e;
	struct stat st;
	time_t now = time(NULL);
	while ((e = readdir(d)))
		if (!strncmp(e->d_name, VWIN_HANDED, sizeof VWIN_HANDED - 1) && !fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) &&
		    S_ISREG(st.st_mode) && now - st.st_ctime > 600) unlinkat(fd, e->d_name, 0);
	closedir(d);
}

static void child_run(const struct jobspec *js, int out)
{
	signal(SIGTERM, on_term);
	signal(SIGINT, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	out_fd = out;
	/* Hold the volumes for the lifetime of this child, including measurement.
	   Eject in any Files window must wait for the transfer to finish. */
	for (int i = 0; i < media_count; i++) {
		int uses = fops_inside(media[i].mountpoint, js->dst);
		for (int j = 0; !uses && j < js->n; j++) uses = fops_inside(media[i].mountpoint, js->p[j]);
		if (uses && media_pin(media[i].mountpoint) < 0) {
			child_error(media[i].label, errno);
			say_parent("D 1\n");
			return;
		}
	}
	uint64_t total = 0;
	int bytes_kind = js->kind == J_COPY || js->kind == J_MOVE || js->kind == J_OPENCOPY;
	/* A same-filesystem move is a rename. Avoid walking directory trees just
	 * to calculate byte progress for an operation that normally has none. */
	int rename_only = js->kind == J_MOVE;
	struct stat destination;
	if (rename_only && stat(js->dst, &destination)) rename_only = 0;
	for (int i = 0; rename_only && i < js->n; i++) {
		struct stat source;
		if (lstat(js->p[i], &source) || source.st_dev != destination.st_dev) rename_only = 0;
	}
	uint64_t *item_sizes = bytes_kind && !rename_only ? calloc((size_t)js->n, sizeof *item_sizes) : NULL;
	if (bytes_kind && !rename_only) for (int i = 0; i < js->n; i++) {
		uint64_t bytes = 0, items = 0;
		if (!fops_measure(js->p[i], &bytes, &items)) {
			total += bytes;
			if (item_sizes) item_sizes[i] = bytes;
		}
	}
	else if (js->kind == J_TRASH || js->kind == J_RESTORE) total = (uint64_t)js->n;
	say_parent("T %llu\n", (unsigned long long)total);
	int failed = 0;
	for (int i = 0; i < js->n && !stop_flag; i++) {
		const char *src = js->p[i];
		const char *nm = base_of(src);
		int r = 0, e = 0;
		uint64_t item_bytes = 0, items = 0;
		switch (js->kind) {
		case J_COPY: case J_MOVE: case J_OPENCOPY: {
			char u[300], dst[PATH_MAX], hidden[300];
			const char *as = nm;                                    /* its name there */
			if (item_sizes) item_bytes = item_sizes[i];
			else if (!rename_only) fops_measure(src, &item_bytes, &items);
			struct stat st;
			if (js->kind == J_MOVE) {
				char sp[PATH_MAX];
				snprintf(sp, sizeof sp, "%s", src);
				char *sl = strrchr(sp, '/');
				if (sl) *sl = 0;
				if (!strcmp(sp, js->dst)) continue;                 /* moved into the folder it is in: nothing to do */
			}
			if (!lstat(src, &st) && S_ISDIR(st.st_mode) && fops_inside(src, js->dst)) { r = -1; e = EINVAL; break; }
			if (js->handed) {
				drop_handed(js->dst);
				if (strlen(nm) < 230) { snprintf(hidden, sizeof hidden, VWIN_HANDED "%s", nm); as = hidden; }     /* (255 is the most) */
			}
			if (fops_unique(js->dst, as, u, sizeof u) || pj(dst, sizeof dst, js->dst, u)) { r = -1; e = ENAMETOOLONG; break; }
			struct media *from = media_for(src), *to = media_for(dst);
			if ((from || to) && !(js->kind == J_MOVE && from == to)) {
				r = fops_import(src, dst, child_progress, NULL);
				if (!r && js->kind == J_MOVE) {
					int target = open(js->dst, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
					if (target < 0) r = -1;
					else {
						r = syncfs(target);
						int saved = errno;
						close(target);
						errno = saved;
					}
					if (!r) r = fops_remove(src, NULL, NULL);
				}
			} else r = js->kind == J_MOVE ? fops_move(src, dst, child_progress, NULL) : fops_copy(src, dst, child_progress, NULL);
			e = errno;
			if (!r && js->share) fops_share(dst, APPS_GID);
			if (!r && js->kind == J_OPENCOPY) say_parent("R %s\n", dst);
			break;
		}
		case J_TRASH:
			r = fops_trash(home, src);
			e = errno;
			break;
		case J_REMOVE: {
			r = fops_remove(src, child_progress, NULL);
			e = errno;
			if (!r) {
				char tdir[PATH_MAX], info[PATH_MAX + 32];
				pj(tdir, sizeof tdir, home, "Trash");
				if (fops_inside(tdir, src) && strcmp(tdir, src)) {
					snprintf(info, sizeof info, "%s/.info/%s.info", tdir, nm);
					unlink(info);
				}
			}
			break;
		}
		case J_RESTORE: {
			char where[PATH_MAX];
			r = fops_restore(home, nm, where, sizeof where);
			e = errno;
			break;
		}
		case J_EMPTY:
			r = fops_empty_trash(home, child_progress, NULL);
			e = errno;
			i = js->n;                                              /* one call does it all */
			break;
		}
		if (r) { failed++; child_error(nm, e); }
		child_base += item_bytes;
		if (js->kind == J_TRASH || js->kind == J_RESTORE) say_parent("P %d\n", i + 1);
	}
	free(item_sizes);
	say_parent("D %d\n", failed);
}

static void job_finish(void);
static void job_cb(struct vwin *w, int fd, void *ud);
static void launch_request(const char *id, const char *file);

static int job_visible(void) { return job.active && vwin_picture_ms() - job.start >= 400; }

static int job_start(struct jobspec *js, const char *launch_id, int launch_cls)
{
	if (job.active) { say("Wait until the current job has finished."); return -1; }
	for (int i = -1; i < js->n; i++) {
		const char *p = i < 0 ? js->dst : js->p[i];
		if (fops_inside(MEDIA_DIR, p)) {
			struct media *m = media_for(p);
			if (!m || !m->mounted) { say("The drive is no longer mounted."); return -1; }
		}
	}
	int pp[2];
	if (pipe2(pp, O_CLOEXEC)) { say("Cannot start: %s", strerror(errno)); return -1; }
	pid_t pid = fork();
	if (pid < 0) { close(pp[0]); close(pp[1]); say("Cannot start: %s", strerror(errno)); return -1; }
	if (pid == 0) {
		for (int fd = 3; fd < 1024; fd++) if (fd != pp[1]) close(fd);
		child_run(js, pp[1]);
		_exit(0);
	}
	close(pp[1]);
	memset(&job, 0, sizeof job);
	job.active = 1;
	job.pid = pid;
	job.fd = pp[0];
	job.kind = js->kind;
	job.start = vwin_now_ms();
	if (launch_id) { snprintf(job.launch_id, sizeof job.launch_id, "%s", launch_id); job.launch_cls = launch_cls; }
	vwin_watch_fd(win, job.fd, job_cb, NULL);
	for (int i = 0; i < js->n; i++) free(js->p[i]);
	free(js->p);
	js->p = NULL;
	js->n = 0;
	vwin_redraw(win);
	return 0;
}

static void job_line(char *line)
{
	if (line[0] == 'T') job.total = strtoull(line + 2, NULL, 10);
	else if (line[0] == 'P') job.done = strtoull(line + 2, NULL, 10);
	else if (line[0] == 'E') {
		if (job.nerr < 3) cp(job.err[job.nerr], sizeof job.err[0], line + 2);
		job.nerr++;
	} else if (line[0] == 'R') cp(job.result, sizeof job.result, line + 2);
	else if (line[0] == 'D') job.failed = atoi(line + 2);
}

static void job_cb(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	char tmp[512];
	ssize_t n = read(fd, tmp, sizeof tmp);
	if (n > 0) {
		for (ssize_t i = 0; i < n; i++) {
			if (tmp[i] == '\n') { job.buf[job.blen] = 0; job_line(job.buf); job.blen = 0; }
			else if (job.blen < sizeof job.buf - 1) job.buf[job.blen++] = tmp[i];
		}
		vwin_redraw(win);
		return;
	}
	if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
	job_finish();
}

static void job_finish(void)
{
	vwin_unwatch_fd(win, job.fd);
	close(job.fd);
	int stt = 0;
	waitpid(job.pid, &stt, 0);
	job.active = 0;
	scan_drives();
	int bad = job.failed || job.nerr || (WIFSIGNALED(stt) || (WIFEXITED(stt) && WEXITSTATUS(stt)));
	refresh();
	if (job.cancelled) say("Cancelled.");
	else if (bad && job.nerr) {
		char t[600] = "";
		for (int i = 0; i < job.nerr && i < 3; i++) { strncat(t, job.err[i], sizeof t - strlen(t) - 2); strncat(t, "\n", sizeof t - strlen(t) - 1); }
		if (job.nerr > 3) { char m[64]; snprintf(m, sizeof m, "... and %d more", job.nerr - 3); strncat(t, m, sizeof t - strlen(t) - 1); }
		show_message(job.failed > 1 || job.nerr > 1 ? "Some things could not be done" : "That could not be done", "%s", t);
	} else if (bad) show_message("That could not be done", "The work stopped unexpectedly.");
	else if (job.launch_id[0]) {
		if (!job.result[0]) show_message("Cannot open", "The file could not be copied for the app.");
		else {
			char target[1100];
			if (job.launch_cls == 0) snprintf(target, sizeof target, "/home/app/Downloads/%s", base_of(job.result));
			else snprintf(target, sizeof target, "%s", job.result);
			vwin_drag_deliver(win, job.drop_token, job.launch_id, target);
		}
	}
	vwin_redraw(win);
}

static void job_cancel(void)
{
	if (!job.active || job.cancelled) return;
	job.cancelled = 1;
	kill(job.pid, SIGTERM);
}

/* ---- asking vinit to start an app with a file ---------------------------------------------------------------------------- */

static int launch_fd = -1;
static char launch_buf[300];
static size_t launch_len;

static void launch_done(const char *answer)
{
	if (!strncmp(answer, "ok", 2)) { say("Opened."); if (pick_quit_after_launch) vwin_quit(win); return; }
	pick_quit_after_launch = 0;
	const char *why = !strncmp(answer, "error ", 6) ? answer + 6 : answer;
	show_message("Cannot open the file", "%s", why[0] ? why : "The app did not start.");
}

static void launch_cb(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	char tmp[200];
	ssize_t n = read(fd, tmp, sizeof tmp);
	if (n > 0) {
		for (ssize_t i = 0; i < n && launch_len < sizeof launch_buf - 1; i++) launch_buf[launch_len++] = tmp[i];
		char *nl = memchr(launch_buf, '\n', launch_len);
		if (!nl) return;
		*nl = 0;
	} else if (n < 0 && (errno == EINTR || errno == EAGAIN)) return;
	else launch_buf[launch_len] = 0;
	vwin_unwatch_fd(win, fd);
	close(fd);
	launch_fd = -1;
	launch_done(launch_buf);
}

static void launch_request(const char *id, const char *file)
{
	if (launch_fd >= 0) { vwin_unwatch_fd(win, launch_fd); close(launch_fd); launch_fd = -1; }
	if (strlen(file) > 400 || has_ctrl(file)) { show_message("Cannot open the file", "The name is too long or has odd characters in it."); return; }
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) { show_message("Cannot open the file", "%s", strerror(errno)); return; }
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path("/run/vinit/apps"));
	char req[600];
	int rl = snprintf(req, sizeof req, "launch %s %s\n", id, file);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || write(fd, req, (size_t)rl) != rl) {
		show_message("Cannot open the file", "The app launcher does not answer (%s).", strerror(errno));
		close(fd);
		return;
	}
	launch_fd = fd;
	launch_len = 0;
	vwin_watch_fd(win, fd, launch_cb, NULL);
	say("Starting the app...");
}

/* ---- opening files ----------------------------------------------------------------------------------------------------- */

/* 2: a trusted app (Voidix's own apps, which run as root, and, since 2026-11-09, the apps the user trusts: vapp shows them the
   home folder as their own): it opens the file where it is. 0: sandboxed (it gets a copy in ~/Downloads). (1 is not used any more.) */
static int app_class(int ai) { return apps[ai].utrusted ? 2 : 0; }

static void open_target(const char *file, const char *id, uint32_t token)
{
	int ai = find_app(id);
	if (ai < 0) { show_message("Cannot open the file", "The app \"%s\" is not installed.", id); return; }
	if (has_ctrl(file)) { show_message("Cannot open the file", "The file's name has odd characters in it."); return; }
	int cls = app_class(ai);
	if (cls == 2 && (!media_for(file) || apps[ai].root)) { vwin_drag_deliver(win, token, id, file); return; }
	char dl[PATH_MAX];
	pj(dl, sizeof dl, home, "Downloads");
	if (fops_inside(dl, file)) {                                    /* already where the app can reach it */
		char t[1100];
		if (cls == 0) {
			fops_share(file, APPS_GID);             /* (an app may have kept it for itself, as V-Media did with its songs until 0.135) */
			snprintf(t, sizeof t, "/home/app/Downloads%s", file + strlen(dl));
		}
		else snprintf(t, sizeof t, "%s", file);
		vwin_drag_deliver(win, token, id, t);
		return;
	}
	struct jobspec js = { .kind = J_OPENCOPY, .n = 1, .share = 1, .handed = apps[ai].reads_once };
	js.p = calloc(1, sizeof *js.p);
	if (!js.p) return;
	js.p[0] = strdup(file);
	snprintf(js.dst, sizeof js.dst, "%s", dl);
	if (job_start(&js, id, cls)) { free(js.p[0]); free(js.p); }
	else {
		job.drop_token = token;
		say(js.handed ? "Getting the file ready for the app..." : "Copying the file to Downloads for the app...");
	}
}

static int pick_shows(const char *name, int type)
{
	if (!pick_sock[0] || type == FT_DIR) return 1;
	size_t n = strlen(name);
	const char *e1 = pickers[pick_kind].ext1, *e2 = pickers[pick_kind].ext2;
	if (!strcmp(e1,".png") && type == FT_FILE && n > 5 && !strcasecmp(name+n-5,".jpeg")) return 1;
	return type == FT_FILE && n > 4 && (!strcasecmp(name + n - 4, e1) || (e2 && !strcasecmp(name + n - 4, e2)));
}

/* Hand the document to the Writer that asked, then close. If it does not answer (it was closed meanwhile), a new Writer
   opens the document, and Files closes once that has started. */
static void pick_send(const char *file)
{
	int ok = 0;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	char line[PATH_MAX + 16];
	int n = snprintf(line, sizeof line, "open %s\n", file);
	if (fd >= 0 && strlen(pick_sock) < sizeof a.sun_path && n > 0 && (size_t)n < sizeof line && !has_ctrl(file)) {
		memcpy(a.sun_path, pick_sock, strlen(pick_sock) + 1);
		if (!connect(fd, (struct sockaddr *)&a, sizeof a) && write(fd, line, (size_t)n) == n) {
			char ans[8] = "";
			struct pollfd p = { fd, POLLIN, 0 };
			if (poll(&p, 1, 3000) > 0 && read(fd, ans, sizeof ans - 1) >= 2 && !strncmp(ans, "ok", 2)) ok = 1;
		}
	}
	if (fd >= 0) close(fd);
	if (dbg) fprintf(stderr, "pick %s: %s\n", file, ok ? "sent to Writer" : "Writer did not answer");
	if (ok) { vwin_quit(win); return; }
	if (!strcmp(pickers[pick_kind].ext1,".png")) { say("Writer is no longer available."); return; }
	pick_quit_after_launch = 1;
	launch_request(pickers[pick_kind].app, file);      /* (one of our own apps: it opens the file where it is) */
}

static int ask_which_app;
static void open_row(int i)
{
	if (dbg) fprintf(stderr, "open_row %d\n", i);
	if (i < 0 || i >= nrows) return;
	struct row *r = &rows[i];
	if (r->type == FT_DIR) {
		if (view == V_TRASH) { say("Restore a folder from the Trash to open it."); return; }
		enter_folder(row_path(r), 1);
		return;
	}
	if (view == V_TRASH) { say("Restore the file from the Trash to open it."); return; }
	if (r->type != FT_FILE) { say("This kind of file cannot be opened."); return; }
	if (pick_sock[0]) { pick_send(row_path(r)); return; }
	const char *id = opener_for(row_name(r));
	if (id && find_app(id) >= 0) { open_target(row_path(r), id, 0); return; }
	vk_set(&modal_target, "%s", row_path(r));
	snprintf(modal_title, sizeof modal_title, "Open with");
	snprintf(modal_text, sizeof modal_text, "Which app should open \"%s\"?", row_name(r));
	ask_which_app = 0;
	modal = M_OPENWITH;
	load_apps();
	vwin_redraw(win);
}

/* ---- actions ---------------------------------------------------------------------------------------------------------- */

static char **collect_selected(int *n)
{
	int c = count_sel(), k = 0;
	char **a = calloc((size_t)(c ? c : 1), sizeof *a);
	if (!a) { *n = 0; return NULL; }
	for (int i = 0; i < nrows; i++) if (rows[i].sel && (a[k] = strdup(row_path(&rows[i])))) k++;
	*n = k;
	return a;
}

static void free_list(char **a, int n) { for (int i = 0; i < n; i++) free(a[i]); free(a); }

static int valid_name(const char *n)
{
	size_t l = strlen(n);
	return l && l < 256 && !strchr(n, '/') && strcmp(n, ".") && strcmp(n, "..") && !has_ctrl(n);
}

static int inside_downloads(const char *p)
{
	char dl[PATH_MAX];
	pj(dl, sizeof dl, home, "Downloads");
	return fops_inside(dl, p);
}

static void start_simple_job(int kind, char **list, int n, const char *dst, int share)
{
	struct jobspec js = { .kind = kind, .n = n, .p = list, .share = share };
	if (dst) snprintf(js.dst, sizeof js.dst, "%s", dst);
	if (job_start(&js, NULL, 0)) free_list(list, n);
}

static int protected_item(const char *p)
{
	struct media *m = media_for(p);
	if (m && m->mounted) return !strcmp(p, m->mountpoint);
	return fops_protected(home, p);
}

static int can_edit(void) { return (view == V_FOLDER || view == V_SEARCH) && !job.active; }

static void do_action(int act)
{
	if (dbg) fprintf(stderr, "action %d\n", act);
	int ns = count_sel();
	switch (act) {
	case A_OPEN: if (ns == 1) open_row(first_sel()); break;
	case A_OPENWITH: {
		int i = first_sel();
		if (ns != 1 || rows[i].type != FT_FILE || view == V_TRASH) break;
		vk_set(&modal_target, "%s", row_path(&rows[i]));
		snprintf(modal_title, sizeof modal_title, "Open with");
		snprintf(modal_text, sizeof modal_text, "Which app should open \"%s\"?", row_name(&rows[i]));
		modal = M_OPENWITH;
		load_apps();
		break;
	}
	case A_CUT: case A_COPY: {
		if (!ns || !can_edit()) break;
		int n;
		char **l = collect_selected(&n);
		if (act == A_CUT)
			for (int i = 0; i < n; i++)
				if (protected_item(l[i])) { say("\"%s\" is a standard folder and cannot be moved.", base_of(l[i])); free_list(l, n); return; }
		clip_clear();
		clip = l;
		nclip = n;
		clip_cut = act == A_CUT;
		say("%d item%s %s.", n, n == 1 ? "" : "s", act == A_CUT ? "cut" : "copied");
		break;
	}
	case A_PASTE: {
		if (view != V_FOLDER || !nclip || job.active) break;
		struct stat st;
		for (int i = 0; i < nclip; i++) {
			if (lstat(clip[i], &st)) { say("\"%s\" is not there any more.", base_of(clip[i])); return; }
			if (S_ISDIR(st.st_mode) && fops_inside(clip[i], cwd)) { say("A folder cannot be put inside itself."); return; }
		}
		char **l = nclip > 0 ? calloc((size_t)nclip, sizeof *l) : NULL;
		if (!l) break;
		int n = 0;
		for (int i = 0; i < nclip; i++) if ((l[n] = strdup(clip[i]))) n++;
		int move = clip_cut;
		if (move) clip_clear();
		start_simple_job(move ? J_MOVE : J_COPY, l, n, cwd, inside_downloads(cwd));
		break;
	}
	case A_RENAME: {
		int i = first_sel();
		if (ns != 1 || !can_edit()) break;
		if (protected_item(row_path(&rows[i]))) { say("\"%s\" is a standard folder and cannot be renamed.", row_name(&rows[i])); break; }
		vk_set(&modal_target, "%s", row_path(&rows[i]));
		snprintf(modal_field, sizeof modal_field, "%s", row_name(&rows[i]));
		snprintf(modal_title, sizeof modal_title, "Rename");
		modal_text[0] = 0;
		modal_act = A_RENAME;
		modal = M_NAME;
		modal_fresh = 1;
		vui_focus_next(&ui);
		break;
	}
	case A_NEWFOLDER: {
		if (view != V_FOLDER || job.active) break;
		fops_unique(cwd, "New folder", modal_field, sizeof modal_field);
		snprintf(modal_title, sizeof modal_title, "New folder");
		modal_text[0] = 0;
		modal_act = A_NEWFOLDER;
		modal = M_NAME;
		modal_fresh = 1;
		vui_focus_next(&ui);
		break;
	}
	case A_TRASH: {
		if (!ns || !can_edit()) break;
		if (media_for(cwd)) { say("Use Delete permanently to remove files from this drive."); break; }
		int n;
		char **l = collect_selected(&n);
		for (int i = 0; i < n; i++)
			if (protected_item(l[i])) { say("\"%s\" is a standard folder and cannot be deleted.", base_of(l[i])); free_list(l, n); return; }
		start_simple_job(J_TRASH, l, n, NULL, 0);
		break;
	}
	case A_SELECTALL: for (int i = 0; i < nrows; i++) rows[i].sel = 1; break;
	case A_RESTORE: {
		if (view != V_TRASH || !ns || job.active) break;
		int n;
		char **l = collect_selected(&n);
		start_simple_job(J_RESTORE, l, n, NULL, 0);
		break;
	}
	case A_DELFOREVER: {
		if ((view != V_TRASH && !media_for(cwd)) || !ns || job.active) break;
		snprintf(modal_title, sizeof modal_title, "Delete for good");
		if (ns == 1) snprintf(modal_text, sizeof modal_text, "Delete \"%s\" for good?\nThis cannot be undone.", row_name(&rows[first_sel()]));
		else snprintf(modal_text, sizeof modal_text, "Delete these %d items for good?\nThis cannot be undone.", ns);
		modal_act = A_DELFOREVER;
		modal = M_CONFIRM;
		break;
	}
	case A_EMPTYTRASH:
		if (view != V_TRASH || !nrows || job.active) break;
		snprintf(modal_title, sizeof modal_title, "Empty the Trash");
		snprintf(modal_text, sizeof modal_text, "Delete everything in the Trash for good?\nThis cannot be undone.");
		modal_act = A_EMPTYTRASH;
		modal = M_CONFIRM;
		break;
	case A_REFRESH: refresh(); break;
	case A_HIDDEN: show_hidden = !show_hidden; refresh(); break;
	}
	vwin_redraw(win);
}

/* ---- dragging things onto folders, the sidebar and the path ----------------------
   The left button goes down on a row and the pointer moves 8 px: that row is dragged (or the whole selection, when the
   row is part of it). Dropped on a folder row, a sidebar place or a piece of the path, it is moved there (Ctrl held at
   the drop: copied); dropped on the Trash it goes to the Trash. Every picture lists where things can be dropped (window
   coordinates), and the release is looked up in that list. */
static int drag_row = -1;                       /* the row the left button went down on */
static int drag_on, drag_swallow, drag_scroll;  /* dragging; eat the next release; the list scrolls by itself (-1/+1) */
static char **drag_list;
static int drag_n;
static struct drop { struct vui_rect r; int trash; size_t at; } *drops;   /* at: its folder in dpool */
static int ndrops, drops_cap, drop_hot = -1;
static char *dpool;                             /* the drop folders' paths, one after another (review 2026-12-06: was */
static size_t dpool_n, dpool_cap;               /* 96 x 4 KB); kept only while dragging */
#define DROP_PATH(i) (dpool + drops[i].at)

static int drag_allowed(void) { return can_edit() && !pick_sock[0] && modal == M_NONE && !menu_open; }

static void drag_end(void)
{
	if (drag_on) vwin_drag_cancel(win);
	if (drag_list) free_list(drag_list, drag_n);
	drag_list = NULL;
	drag_n = drag_on = drag_scroll = ndrops = 0;
	drag_row = drop_hot = -1;
	free(dpool);
	dpool = NULL;
	dpool_n = dpool_cap = 0;
	free(drops);
	drops = NULL;
	drops_cap = 0;
}

static void drag_begin(void)
{
	if (drag_row < 0 || drag_row >= nrows) { drag_row = -1; return; }
	if (!rows[drag_row].sel) { select_only(drag_row); cursor = anchor_row = drag_row; }
	drag_list = collect_selected(&drag_n);
	if (!drag_list || !drag_n) { drag_end(); return; }
	drag_on = 1;
	/* Keep in-window moves and copies local. Only regular files have readers. */
	const char *id = drag_n == 1 && rows[drag_row].type == FT_FILE ? opener_for(base_of(drag_list[0])) : NULL;
	const char *alt = id && (!strcmp(id, "image") || !strcmp(id, "pdf")) ? "chromium" : id && !strcmp(id, "vmedia") && strncasecmp(strrchr(base_of(drag_list[0]), '.'),".mid",4) ? "vmusic" : id && !strcmp(id,"vmusic") ? "vmedia" : "";
	vwin_drag_begin(win, id ? id : "", alt);
	if (dbg) fprintf(stderr, "drag %d\n", drag_n);
}

/* Can the dragged things go into dir? Not into themselves or their own folders, and a move to where they all are
   already would do nothing. */
static int drop_copy(const char *dir, int ctrl)
{
	if (ctrl) return 1;
	struct media *dest = media_for(dir);
	for (int i = 0; i < drag_n; i++)
		if (media_for(drag_list[i]) != dest) return 1;
	return 0;
}

static int drop_ok(const char *dir, int trash, int copy)
{
	if (trash) {
		for (int i = 0; i < drag_n; i++) if (media_for(drag_list[i])) return 0;
		return 1;
	}
	copy = drop_copy(dir, copy);
	/* Do not follow a folder symlink out of the displayed volume. */
	struct media *m = media_for(dir);
	if (m && m->readonly) return 0;
	if (m && m->mounted) {
		char real[PATH_MAX];
		if (!realpath(dir, real) || !fops_inside(m->mountpoint, real)) return 0;
	}
	int all_there = 1;
	for (int i = 0; i < drag_n; i++) {
		if (fops_inside(drag_list[i], dir)) return 0;
		char par[PATH_MAX];
		snprintf(par, sizeof par, "%s", drag_list[i]);
		char *sl = strrchr(par, '/');
		if (sl) *sl = 0;
		if (strcmp(par, dir)) all_there = 0;
	}
	return copy || !all_there;
}

/* A place to drop on (r as given to the widget calls). Draws the mark when the pointer is over it. */
static void drop_zone(struct vui_rect r, const char *dir, int trash, float radius)
{
	if (!drag_on || !drop_ok(dir ? dir : "", trash, (win->mods & VW_CTRL) != 0)) return;
	struct drop *dg = vk_grow(drops, &drops_cap, ndrops + 1, sizeof *drops);
	if (!dg) return;
	drops = dg;
	struct vui_rect w = { r.x + ui.shx, r.y + ui.shy, r.w, r.h };            /* in the window */
	if (ui.clip_on) {
		int x0 = w.x > ui.clip.x ? w.x : ui.clip.x, y0 = w.y > ui.clip.y ? w.y : ui.clip.y;
		int x1 = w.x + w.w < ui.clip.x + ui.clip.w ? w.x + w.w : ui.clip.x + ui.clip.w;
		int y1 = w.y + w.h < ui.clip.y + ui.clip.h ? w.y + w.h : ui.clip.y + ui.clip.h;
		if (x1 <= x0 || y1 <= y0) return;
		w = (struct vui_rect){ x0, y0, x1 - x0, y1 - y0 };
	}
	size_t l = strlen(dir ? dir : "") + 1;
	if (dpool_n + l > dpool_cap) {
		size_t cap = 2 * (dpool_n + l) > 4096 ? 2 * (dpool_n + l) : 4096;
		char *p = realloc(dpool, cap);
		if (!p) return;
		dpool = p;
		dpool_cap = cap;
	}
	memcpy(dpool + dpool_n, dir ? dir : "", l);
	drops[ndrops].at = dpool_n;
	dpool_n += l;
	drops[ndrops].r = w;
	drops[ndrops].trash = trash;
	if (ui.mx >= w.x && ui.mx < w.x + w.w && ui.my >= w.y && ui.my < w.y + w.h) {
		drop_hot = ndrops;
		vk_soft_border(ui.cv, (float)VX(&ui, r.x), (float)VY(&ui, r.y), (float)r.w, (float)r.h, radius, (float)S(&ui, 2), C_HOVER, C_ACCENT);
	}
	ndrops++;
}

static int drop_at(int x, int y)
{
	for (int i = ndrops - 1; i >= 0; i--) {
		struct vui_rect r = drops[i].r;
		if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return i;
	}
	return -1;
}

static void drop_on(int z, int copy)
{
	int trash = drops[z].trash;
	const char *dir = DROP_PATH(z);
	if (!drop_ok(dir, trash, copy)) return;
	if (!trash) {
		copy = drop_copy(dir, copy);
		struct media *m = media_for(dir);
		if (m && !m->mounted && media_mount(m)) {
			show_message("Cannot open drive", "%s: %s", m->label, strerror(errno));
			return;
		}
		if (m && m->readonly) { say("This drive is read-only."); return; }
	}
	if (trash || !copy)
		for (int i = 0; i < drag_n; i++)
			if (protected_item(drag_list[i])) { say("\"%s\" is a standard folder and cannot be %s.", base_of(drag_list[i]), trash ? "deleted" : "moved"); return; }
	char **l = drag_list;
	int n = drag_n;
	drag_list = NULL;
	drag_n = 0;
	if (dbg) fprintf(stderr, "drop %d on %s (%s)\n", n, trash ? "Trash" : dir, copy ? "copy" : "move");
	if (trash) start_simple_job(J_TRASH, l, n, NULL, 0);
	else start_simple_job(copy ? J_COPY : J_MOVE, l, n, dir, inside_downloads(dir));
}

/* The label that follows the pointer: what is dragged and, over a place, what a drop would do. */
static void draw_drag_label(struct vk_canvas *c, int x, int y)
{
	char what[300], t[700];
	if (drag_n == 1) snprintf(what, sizeof what, "\"%s\"", base_of(drag_list[0]));
	else snprintf(what, sizeof what, "%d items", drag_n);
	if (drop_hot >= 0) {
		int trash = drops[drop_hot].trash;
		const char *p = DROP_PATH(drop_hot);
		int copy = !trash && drop_copy(p, (win->mods & VW_CTRL) != 0);
		struct media *m = media_for(p);
		snprintf(t, sizeof t, "%s %s to %s", copy ? "Copy" : "Move", what, trash ? "the Trash" : !strcmp(p, home) ? "Home" : m && !strcmp(p, m->mountpoint) ? m->label : base_of(p));
	} else snprintf(t, sizeof t, "%s", what);
	int px = S(&ui, 13), pad = S(&ui, 10), h = S(&ui, 28);
	int tw = vk_text_width(ui.font, VK_REGULAR, px, t), maxw = S(&ui, 420);
	if (tw > maxw) tw = maxw;
	int w = tw + 2 * pad;
	x += S(&ui, 16);
	y += S(&ui, 12);
	if (x + w > c->w - S(&ui, 4)) x = c->w - S(&ui, 4) - w;
	if (y + h > c->h - S(&ui, 4)) y = c->h - S(&ui, 4) - h;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	vk_soft_border(c, (float)x, (float)y, (float)w, (float)h, (float)S(&ui, 8), (float)S(&ui, 1), C_TILE, drop_hot >= 0 ? C_ACCENT : C_BORDER);
	vui_text(&ui, x + pad, y, h, t, px, C_TEXT, VK_REGULAR, tw + S(&ui, 2));
}

/* ---- box select ----------------
   The left button goes down on the blank part of a row (past its icon and name: the Size and Modified columns, the space
   after the name) or on empty list space, and the pointer moves 8 px: a see-through box is drawn from there to the
   pointer, and every row it touches is selected. Ctrl held at the press: the rows in the box flip (added or taken out of
   what was selected); Shift: added to it; neither: the box is the selection. The list scrolls when the pointer is held
   near or past its top/bottom edge; the box's start stays on its place in the list (content coordinates). Esc puts back
   the selection from before the box. Pressing on a row's icon or name still drags the file (see above). */
static int box_arm, box_on;                     /* pressed where a box may start; a box is being drawn */
static int box_x0, box_cy0, box_mode;           /* start: window x, list content y; 0 the box is the selection, 1 Ctrl, 2 Shift */
static unsigned char *box_base;                 /* the selection when the box started (box_base_n rows) */
static int box_base_n;

static int box_allowed(void) { return modal == M_NONE && !menu_open && !job_visible(); }

static void box_end(void)
{
	free(box_base);
	box_base = NULL;
	box_base_n = box_arm = box_on = 0;
}

static void box_begin(void)
{
	box_arm = 0;
	box_base = malloc(nrows ? (size_t)nrows : 1);
	if (!box_base) return;
	for (int i = 0; i < nrows; i++) box_base[i] = (unsigned char)rows[i].sel;
	box_base_n = nrows;
	box_on = 1;
	ui.active = -1;                             /* the row the press went down on is not held any more */
	if (dbg) fprintf(stderr, "box start\n");
}

/* Esc: the selection from before the box comes back. */
static void box_cancel(void)
{
	for (int i = 0; i < nrows; i++) rows[i].sel = i < box_base_n ? box_base[i] : 0;
	if (dbg) fprintf(stderr, "box cancelled\n");
	box_end();
}

/* Select the rows the box from its start to the pointer (window px, py) touches. area: the list in the window. */
static void box_update(struct vui_rect area, int px, int py)
{
	int rh = S(&ui, ROWH);
	int cy = py - area.y + scroll_off;
	if (cy < 0) cy = 0;
	if (cy > nrows * rh) cy = nrows * rh;
	int y0 = box_cy0 < cy ? box_cy0 : cy, y1 = box_cy0 < cy ? cy : box_cy0;
	int x0 = box_x0 < px ? box_x0 : px, x1 = box_x0 < px ? px : box_x0;
	int rx0 = area.x + S(&ui, 6), rx1 = area.x + area.w - S(&ui, 6);
	int across = x1 >= rx0 && x0 < rx1, n = 0, end_row = -1;
	for (int i = 0; i < nrows; i++) {
		int in = across && i * rh <= y1 && (i + 1) * rh > y0;
		int base = i < box_base_n ? box_base[i] : 0;
		rows[i].sel = box_mode == 1 ? base ^ in : box_mode == 2 ? base | in : in;
		if (in) { n++; if (cy >= i * rh && cy < (i + 1) * rh) end_row = i; }
	}
	if (n && end_row < 0) end_row = cy >= box_cy0 ? (y1 / rh < nrows ? y1 / rh : nrows - 1) : y0 / rh;
	if (end_row >= 0) cursor = anchor_row = end_row;
	if (dbg) fprintf(stderr, "box %d\n", n);
}

/* The box, cut to the list. */
static void draw_box(struct vk_canvas *c, struct vui_rect area, int px, int py)
{
	int sy = box_cy0 - scroll_off + area.y;
	int x0 = box_x0 < px ? box_x0 : px, x1 = box_x0 < px ? px : box_x0;
	int y0 = sy < py ? sy : py, y1 = sy < py ? py : sy;
	int cx0 = x0 > area.x ? x0 : area.x, cx1 = x1 < area.x + area.w ? x1 : area.x + area.w;
	int cy0 = y0 > area.y ? y0 : area.y, cy1 = y1 < area.y + area.h ? y1 : area.y + area.h;
	if (cx1 <= cx0 || cy1 <= cy0) return;
	uint32_t a = C_ACCENT & 0xffffffu;
	int b = S(&ui, 1);
	vk_rrect(c, (float)cx0, (float)cy0, (float)(cx1 - cx0), (float)(cy1 - cy0), 0, VK_RGBA(a, 56));
	if (y0 >= area.y) vk_rrect(c, (float)cx0, (float)y0, (float)(cx1 - cx0), (float)b, 0, VK_RGBA(a, 230));
	if (y1 <= area.y + area.h) vk_rrect(c, (float)cx0, (float)(y1 - b), (float)(cx1 - cx0), (float)b, 0, VK_RGBA(a, 230));
	if (x0 >= area.x) vk_rrect(c, (float)x0, (float)cy0, (float)b, (float)(cy1 - cy0), 0, VK_RGBA(a, 230));
	if (x1 <= area.x + area.w) vk_rrect(c, (float)(x1 - b), (float)cy0, (float)b, (float)(cy1 - cy0), 0, VK_RGBA(a, 230));
}

/* The OK of a confirm or name dialog. */
static void modal_ok(void)
{
	if (modal == M_CONFIRM) {
		int act = modal_act;
		modal = M_NONE;
		if (act == A_DELFOREVER) {
			int n;
			char **l = collect_selected(&n);
			start_simple_job(J_REMOVE, l, n, NULL, 0);
		} else if (act == A_EMPTYTRASH) {
			char **l = calloc(1, sizeof *l);
			if (l) { l[0] = strdup("Trash"); start_simple_job(J_EMPTY, l, 1, NULL, 0); }
		}
		return;
	}
	if (modal != M_NAME) return;
	if (media_for(cwd) && !media_for(cwd)->mounted) { modal = M_NONE; return; }
	if (!valid_name(modal_field)) {
		snprintf(modal_text, sizeof modal_text, "That name cannot be used: it is empty or has a slash or odd characters in it.");
		return;
	}
	char dst[PATH_MAX];
	if (modal_act == A_NEWFOLDER) {
		if (pj(dst, sizeof dst, cwd, modal_field)) { snprintf(modal_text, sizeof modal_text, "That name is too long."); return; }
		if (fops_mkdir(dst)) {
			snprintf(modal_text, sizeof modal_text, "%s", errno == EEXIST ? "Something with that name is already here." : fops_why(errno));
			return;
		}
		if (inside_downloads(dst)) fops_share(dst, APPS_GID);
	} else {
		char dir[PATH_MAX];
		snprintf(dir, sizeof dir, "%s", modal_target);
		char *sl = strrchr(dir, '/');
		if (sl) *sl = 0;
		if (!strcmp(base_of(modal_target), modal_field)) { modal = M_NONE; return; }
		if (pj(dst, sizeof dst, dir, modal_field)) { snprintf(modal_text, sizeof modal_text, "That name is too long."); return; }
		struct stat st;
		if (!lstat(dst, &st)) { snprintf(modal_text, sizeof modal_text, "Something with that name is already here."); return; }
		if (fops_move(modal_target, dst, NULL, NULL)) { snprintf(modal_text, sizeof modal_text, "%s", fops_why(errno)); return; }
	}
	snprintf(pending_select, sizeof pending_select, "%s", modal_field);
	modal = M_NONE;
	refresh();
}

/* ---- context menu ------------------------------------------------------------------------------------------------------ */

static void menu_add(const char *label, int act, int enabled, int line_before)
{
	if (menu_n < (int)(sizeof menu / sizeof menu[0])) menu[menu_n++] = (struct mitem){ label, act, enabled, line_before };
}

static int menu_icon(int act)
{
	switch (act) {
	case A_OPEN: return VK_ICON_FILES;
	case A_OPENWITH: return VK_ICON_APP;
	case A_CUT: return VK_ICON_CUT;
	case A_COPY: return VK_ICON_COPY;
	case A_PASTE: return VK_ICON_PASTE;
	case A_RENAME: return VK_ICON_RENAME;
	case A_RESTORE: return VK_ICON_BACK;
	case A_NEWFOLDER: return VK_ICON_PLUS;
	case A_SELECTALL: return VK_ICON_LIST;
	case A_HIDDEN: return VK_ICON_EYE;
	default: return VK_ICON_TRASH;
	}
}

static void menu_show(int x, int y, int on_item)
{
	menu_n = 0;
	int ns = count_sel(), one = ns == 1, busy = job.active;
	if (view == V_TRASH) {
		if (on_item) {
			menu_add("Restore", A_RESTORE, !busy, 0);
			menu_add("Delete for good", A_DELFOREVER, !busy, 0);
		} else {
			menu_add("Empty the Trash", A_EMPTYTRASH, nrows > 0 && !busy, 0);
			menu_add("Select all", A_SELECTALL, nrows > 0, 0);
		}
	} else if (on_item) {
		int isfile = one && rows[first_sel()].type == FT_FILE;
		menu_add("Open", A_OPEN, one, 0);
		menu_add("Open with...", A_OPENWITH, isfile, 0);
		menu_add("Cut", A_CUT, !busy, 1);
		menu_add("Copy", A_COPY, !busy, 0);
		menu_add("Rename", A_RENAME, one && !busy, 0);
		if (media_for(cwd)) menu_add("Delete permanently", A_DELFOREVER, !busy, 1);
		else menu_add("Move to the Trash", A_TRASH, !busy, 1);
	} else {
		menu_add("New folder", A_NEWFOLDER, view == V_FOLDER && !busy, 0);
		menu_add("Paste", A_PASTE, view == V_FOLDER && nclip > 0 && !busy, 0);
		menu_add("Select all", A_SELECTALL, nrows > 0, 1);
		menu_add(show_hidden ? "Hide hidden files" : "Show hidden files", A_HIDDEN, 1, 0);
	}
	menu_x = x;
	menu_y = y;
	menu_open = 1;
	vwin_redraw(win);
}

/* ---- drawing ------------------------------------------------------------------------------------------------------------- */

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

static int tbtn(int *left, int top, const char *label, int icon, int enabled)
{
	return vui_tool(&ui, left, top, icon, label, enabled, ui.cv->w - S(&ui, SIDEBAR) < S(&ui, 680));
}

static const struct { const char *name; int icon; const char *dir; } places[] = {
	{ "Home", VK_ICON_HOUSE, "" }, { "Documents", VK_ICON_TEXT, "Documents" }, { "Downloads", VK_ICON_DOWNLOAD, "Downloads" },
	{ "Gallery", VK_ICON_IMAGE, "Gallery" }, { "Trash", VK_ICON_TRASH, NULL },
};

static void draw_sidebar(struct vk_canvas *c, int sw)
{
	vui_side(&ui, c->h);
	int y = S(&ui, VUI_SIDE_TOP);
	int places_count = (int)(sizeof places / sizeof places[0]) - !!pick_sock[0];
	int scrolling = media_count > 0;
	if (scrolling) {
		vui_scroll_begin(&ui, R(0, y, sw, c->h - y), S(&ui, VUI_SIDE_STEP) * places_count + S(&ui, 46) * media_count + S(&ui, VUI_SIDE_TITLE), &sidebar_scroll);
	}
	for (size_t i = 0; i < sizeof places / sizeof places[0]; i++) {
		if (pick_sock[0] && !places[i].dir) continue;                 /* (no Trash when picking a document) */
		char p[PATH_MAX];
		int cur;
		if (!places[i].dir) cur = view == V_TRASH;
		else { if (places[i].dir[0]) pj(p, sizeof p, home, places[i].dir); else snprintf(p, sizeof p, "%s", home); cur = view != V_TRASH && !strcmp(cwd, p); }
		struct vui_rect r = vui_side_rect(&ui, y);
		int sclick = vui_row(&ui, r, cur, (float)S(&ui, LOOK_INSET));
		if (drag_on) {
			char dp[PATH_MAX] = "";
			if (places[i].dir) { if (places[i].dir[0]) pj(dp, sizeof dp, home, places[i].dir); else snprintf(dp, sizeof dp, "%s", home); }
			drop_zone(r, dp, !places[i].dir, (float)S(&ui, LOOK_INSET));
		}
		vui_side_label(&ui, y, places[i].icon, places[i].name, NULL, cur);
		if (sclick) {
			if (!places[i].dir) { if (view != V_TRASH) enter_trash(1); }
			else {
				if (places[i].dir[0]) pj(p, sizeof p, home, places[i].dir); else snprintf(p, sizeof p, "%s", home);
				if (!cur || view == V_SEARCH) enter_folder(p, 1);
			}
		}
		y += S(&ui, VUI_SIDE_STEP);
	}
	if (scrolling) {
		vui_side_title(&ui, y, "Drives");
		y += S(&ui, VUI_SIDE_TITLE);
		for (int i = 0; i < media_count; i++) {
			struct media *m = &media[i];
			struct vui_rect r = R(S(&ui, 10), y, sw - S(&ui, 20), S(&ui, 44));
			int cur = view != V_TRASH && media_for(cwd) == m;
			int ew = m->mounted ? S(&ui, 58) : 0;
			struct vui_rect name = R(r.x, r.y, r.w - ew, r.h);
			if (vui_row(&ui, name, cur, S(&ui, LOOK_INSET)) && !job.active) {
				if (media_mount(m)) show_message("Cannot open drive", "%s: %s", m->label, strerror(errno));
				else {
					enter_folder(m->mountpoint, 1);
					if (m->readonly) say("This drive is read-only.");
				}
			}
			drop_zone(name, m->mountpoint, 0, S(&ui, LOOK_INSET));
			vk_icon(ui.cv, VK_ICON_FOLDER, VX(&ui, r.x + S(&ui, 13)), VY(&ui, r.y + S(&ui, 12)), S(&ui, 20), cur ? C_LIGHT : C_TEXT2);
			vui_text(&ui, r.x + S(&ui, 44), r.y + S(&ui, 1), S(&ui, 26), m->label, S(&ui, 14), C_TEXT, cur ? VK_SEMIBOLD : VK_REGULAR, name.w - S(&ui, 48));
			vui_text(&ui, r.x + S(&ui, 44), r.y + S(&ui, 22), S(&ui, 17),
			         m->readonly ? "Read-only" : m->mounted ? "Connected" : "Open drive",
			         S(&ui, 12), C_TEXT2, VK_REGULAR, name.w - S(&ui, 48));
			if (m->mounted && vui_button(&ui, R(r.x + r.w - ew, r.y + S(&ui, 6), ew, S(&ui, 32)),
			                            "Eject", 0, !job.active && !drag_on)) {
				if (cur) { search_stop(); }
				if (media_eject(m)) show_message("Cannot eject drive", "%s: %s", m->label, strerror(errno));
				else {
					if (cur) enter_folder(home, 0);
					say("Volume ejected. Eject any other volumes on this drive before unplugging.");
				}
			}
			y += S(&ui, 48);
		}
		vui_scroll_end(&ui);
	}
}

/* The path as clickable pieces: Home > Documents > Letters. */
static void draw_crumbs(int x0, int y, int h, int maxw)
{
	if (view == V_TRASH) { vui_text(&ui, x0 + S(&ui, 8), y, h, "Trash", S(&ui, 15), C_TEXT, VK_SEMIBOLD, maxw); return; }
	const char *base = view == V_SEARCH ? search_root : cwd;
	struct media *m = media_for(base);
	const char *folder_root = m ? m->mountpoint : home;
	const char *rel = base + strlen(folder_root);
	if (*rel == '/') rel++;
	char seg[16][256], full[16][PATH_MAX];
	int n = 0;
	snprintf(seg[0], sizeof seg[0], "%s", m ? m->label : "Home");
	snprintf(full[0], sizeof full[0], "%s", folder_root);
	n = 1;
	for (const char *p = rel; *p && n < 16;) {
		const char *e = strchr(p, '/');
		size_t l = e ? (size_t)(e - p) : strlen(p);
		snprintf(seg[n], sizeof seg[0], "%.*s", (int)l, p);
		/* the folder up to and including this piece */
		size_t fl = (size_t)(p + l - base);
		if (fl >= sizeof full[0]) fl = sizeof full[0] - 1;
		memcpy(full[n], base, fl);
		full[n][fl] = 0;
		n++;
		p += l;
		if (*p == '/') p++;
	}
	int px = S(&ui, 15), pad = S(&ui, 8), sep = S(&ui, 18), wd[16], total = 0;
	for (int i = 0; i < n; i++) { wd[i] = vk_text_width(ui.font, i == n - 1 && view != V_SEARCH ? VK_SEMIBOLD : VK_REGULAR, px, seg[i]) + 2 * pad; total += wd[i] + (i ? sep : 0); }
	int first = 0;
	while (first < n - 1 && total > maxw) { total -= wd[first] + (first ? sep : 0); first++; }
	int x = x0;
	if (first) { vui_text(&ui, x, y, h, "...", px, C_OFF, VK_REGULAR, S(&ui, 24)); x += S(&ui, 26); }
	for (int i = first; i < n; i++) {
		if (i > first) { vui_text(&ui, x + S(&ui, 4), y, h, "\xe2\x80\xba", px, C_OFF, VK_REGULAR, sep); x += sep; }
		int last = i == n - 1 && view != V_SEARCH;
		struct vui_rect r = R(x, y + S(&ui, 3), wd[i], h - S(&ui, 6));
		if (!last && vui_row(&ui, r, 0, (float)S(&ui, 6))) { enter_folder(full[i], 1); return; }
		if (!last) drop_zone(r, full[i], 0, (float)S(&ui, 6));
		vui_text(&ui, x + pad, y, h, seg[i], px, last ? C_TEXT : C_TEXT2, last ? VK_SEMIBOLD : VK_REGULAR, wd[i] - pad);
		x += wd[i];
	}
	if (view == V_SEARCH) {
		vui_text(&ui, x + S(&ui, 4), y, h, "\xe2\x80\xba", px, C_OFF, VK_REGULAR, sep);
		vui_text(&ui, x + sep + pad, y, h, "Search results", px, C_TEXT, VK_SEMIBOLD, S(&ui, 200));
	}
}

static int icon_for(const struct row *r)
{
	if (r->type == FT_DIR) return VK_ICON_FOLDER;
	const char *o = opener_for(row_name(r));
	if (o && !strcmp(o, "image")) return VK_ICON_IMAGE;
	if (o && !strcmp(o, "spreadsheet")) return VK_ICON_SHEET;
	if (o && !strcmp(o, "database")) return VK_ICON_DATABASE;
	if (o && !strcmp(o, "vmusic")) return VK_ICON_NOTE;
	if (o && !strcmp(o, "vmedia")) return VK_ICON_WAVE;
	if (o && !strcmp(o, "chromium")) {
		const char *dot = strrchr(row_name(r), '.');
		if (dot && strcasecmp(dot, ".pdf") && strcasecmp(dot, ".html") && strcasecmp(dot, ".htm") && strcasecmp(dot, ".xhtml")) return VK_ICON_IMAGE;
	}
	return VK_ICON_TEXT;
}

/* ---- word wrap for the dialogs' text ---------------------------------------------------------------------------------------- */

struct wline { int off, len; };

static int text_w(const char *s, size_t n, int px)
{
	char b[600];
	if (n > sizeof b - 1) n = sizeof b - 1;
	memcpy(b, s, n);
	b[n] = 0;
	return vk_text_width(ui.font, VK_REGULAR, px, b);
}

/* Break text into lines that fit maxw (at spaces; a word that is too long is cut); '\n' starts a new line. Returns the line count. */
static int wrap_text(const char *t, int maxw, int px, struct wline *out, int max)
{
	int n = 0;
	size_t pos = 0, len = strlen(t);
	for (;;) {
		const char *eol = memchr(t + pos, '\n', len - pos);
		size_t pend = eol ? (size_t)(eol - t) : len, start = pos;
		if (pend == start && n < max) out[n++] = (struct wline){ (int)start, 0 };
		while (start < pend && n < max) {
			size_t end = pend;
			if (text_w(t + start, pend - start, px) > maxw) {
				size_t lastsp = 0, fit = start;
				for (size_t i = start + 1; i <= pend; i++) {
					if (text_w(t + start, i - start, px) > maxw) break;
					fit = i;
					if (i == pend || t[i] == ' ') lastsp = i;
				}
				end = lastsp ? lastsp : fit > start ? fit : start + 1;
				while (end > start + 1 && end < pend && ((unsigned char)t[end] & 0xc0) == 0x80) end--;    /* not inside a character */
			}
			out[n++] = (struct wline){ (int)start, (int)(end - start) };
			start = end;
			while (start < pend && t[start] == ' ') start++;
		}
		if (!eol) break;
		pos = pend + 1;
	}
	return n;
}

static void ensure_visible(int i)
{
	int y0 = i * S(&ui, ROWH);
	if (y0 < scroll_off) scroll_off = y0;
	else if (y0 + S(&ui, ROWH) > scroll_off + list_h) scroll_off = y0 + S(&ui, ROWH) - list_h;
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	vui_begin(&ui, c);
	search_fid = modal_fid = -1;
	vk_fill(c, C_BG);
	int smx = ui.mx, smy = ui.my;
	int blocked = modal != M_NONE || menu_open || job_visible();
	/* dragging: starts once the held button has moved 8 px from where it went down; ends when it is let go */
	if (drag_on && (!ui.down || !drag_allowed())) { drag_end(); if (ui.down) drag_swallow = 1; }
	if (drag_row >= 0 && !drag_on) {
		if (!ui.down || !drag_allowed()) drag_row = -1;
		else if (abs(smx - ui.click_x) > S(&ui, 8) || abs(smy - ui.click_y) > S(&ui, 8)) drag_begin();
	}
	/* a box: starts the same way, from the blank part of a row or empty list space */
	if (box_on && !box_allowed()) { box_end(); if (ui.down) drag_swallow = 1; }   /* (let go: the list's last update ends it) */
	if (box_arm && !box_on) {
		if (!ui.down || !box_allowed()) box_arm = 0;
		else if (abs(smx - ui.click_x) > S(&ui, 8) || abs(smy - ui.click_y) > S(&ui, 8)) box_begin();
	}
	ndrops = 0;
	dpool_n = 0;
	drop_hot = -1;
	if (blocked) ui.mx = ui.my = -1;

	int sw = S(&ui, SIDEBAR), x0 = sw + S(&ui, 1);
	/* the window buttons at the top of the sidebar, as near the corner as Terminal's; the free part of the whole head (both rows above the column heads) moves the window */
	vui_header(&ui, pick_sock[0] && !strcmp(pickers[pick_kind].ext1, ".png") ? "Insert picture" : "Files", S(&ui, 92));
	draw_sidebar(c, sw);
	/* top row: back, up, where we are, search */
	int ty = S(&ui, 8), th = S(&ui, 32);
	int bx = x0 + S(&ui, 10);
	if (vui_icon(&ui, R(bx, ty, th, th), VK_ICON_BACK, nhist > 0 || view == V_SEARCH)) go_back();
	if (vui_icon(&ui, R(bx + th + S(&ui, 4), ty, th, th), VK_ICON_UP, view != V_FOLDER || strcmp(cwd, home))) go_up();
	int fw = view == V_TRASH ? 0 : S(&ui, 240);
	if (fw > (c->w - x0) / 3) fw = (c->w - x0) / 3;
	int fx = c->w - S(&ui, 12) - fw;
	if (view != V_TRASH) {
		int saved_focus = ui.focus;
		if (blocked && saved_focus == -2) ui.focus = -3;           /* a dialog's field is to get the focus, not this one */
		search_fid = ui.nid;
		int r = vui_search(&ui, R(fx, ty, fw, th), search_buf, sizeof search_buf, "Search", "Ctrl+F");
		if (ui.focus == -3) ui.focus = saved_focus;
		if (r == -1) { search_buf[0] = 0; vui_focus(&ui, -1); search_due = vwin_now_ms(); }
		else if (r == 1) search_due = vwin_now_ms();
		else if (strcmp(search_buf, search_last)) { if (!search_due) search_due = vwin_now_ms() + 350; }
		else search_due = 0;
	}
	int crumb_x = bx + 2 * th + S(&ui, 16);
	draw_crumbs(crumb_x, ty, th, (view == V_TRASH ? c->w : fx) - crumb_x - S(&ui, 12));

	/* second row: the things to do */
	int ay = S(&ui, 52), ax = x0 + S(&ui, 12);
	int ns = count_sel(), busy = job.active;
	if (view == V_TRASH) {
		if (tbtn(&ax, ay, "Restore", VK_ICON_BACK, ns > 0 && !busy)) do_action(A_RESTORE);
		if (tbtn(&ax, ay, "Delete for good", VK_ICON_TRASH, ns > 0 && !busy)) do_action(A_DELFOREVER);
		if (tbtn(&ax, ay, "Empty the Trash", VK_ICON_TRASH, nrows > 0 && !busy)) do_action(A_EMPTYTRASH);
	} else {
		if (tbtn(&ax, ay, "New folder", VK_ICON_PLUS, view == V_FOLDER && !busy)) do_action(A_NEWFOLDER);
		vui_tool_gap(&ui, &ax, ay);
		if (tbtn(&ax, ay, "Cut", VK_ICON_CUT, ns > 0 && !busy)) do_action(A_CUT);
		if (tbtn(&ax, ay, "Copy", VK_ICON_COPY, ns > 0 && !busy)) do_action(A_COPY);
		if (tbtn(&ax, ay, "Paste", VK_ICON_PASTE, view == V_FOLDER && nclip > 0 && !busy)) do_action(A_PASTE);
		vui_tool_gap(&ui, &ax, ay);
		if (tbtn(&ax, ay, "Rename", VK_ICON_RENAME, ns == 1 && !busy)) do_action(A_RENAME);
		if (tbtn(&ax, ay, media_for(cwd) ? "Delete" : "Trash", VK_ICON_TRASH, ns > 0 && !busy)) do_action(media_for(cwd) ? A_DELFOREVER : A_TRASH);
	}
	int head_y = S(&ui, 96);
	vui_divider(&ui, x0, head_y - S(&ui, 2), c->w - x0);

	/* column heads */
	int right = c->w - S(&ui, 18), mod_x = right - S(&ui, 150), size_x = mod_x - S(&ui, 90);
	int detail = view == V_FOLDER ? 0 : (size_x - x0) / 2;
	if (detail > S(&ui, 200)) detail = S(&ui, 200);
	int det_x = size_x - detail;
	int name_x = x0 + S(&ui, 50), name_w = det_x - name_x - S(&ui, 10);
	int hpx = S(&ui, 12);
	vui_text(&ui, name_x, head_y, S(&ui, 28), "Name", hpx, C_TEXT2, VK_SEMIBOLD, name_w);
	if (view != V_FOLDER) vui_text(&ui, det_x, head_y, S(&ui, 28), view == V_TRASH ? "Was in" : "Folder", hpx, C_TEXT2, VK_SEMIBOLD, detail - S(&ui, 10));
	vui_text(&ui, size_x, head_y, S(&ui, 28), "Size", hpx, C_TEXT2, VK_SEMIBOLD, S(&ui, 80));
	vui_text(&ui, mod_x, head_y, S(&ui, 28), view == V_TRASH ? "Deleted" : "Modified", hpx, C_TEXT2, VK_SEMIBOLD, S(&ui, 140));
	vui_divider(&ui, x0, head_y + S(&ui, 28), c->w - x0);

	/* the list */
	int stat_h = S(&ui, 44);
	struct vui_rect area = R(x0 + S(&ui, 1), head_y + S(&ui, 30), c->w - x0 - S(&ui, 1), c->h - head_y - S(&ui, 30) - stat_h);
	list_h = area.h;
	int rh = S(&ui, ROWH);
	content_h = nrows * rh + S(&ui, 8);
	drag_scroll = 0;                                /* held near the list's top or bottom edge: it scrolls */
	if (drag_on && smx >= area.x && smx < area.x + area.w) {
		int edge = S(&ui, 28);
		if (smy < area.y + edge && smy >= area.y - S(&ui, 40)) drag_scroll = -1;
		else if (smy >= area.y + area.h - edge && smy < area.y + area.h + stat_h) drag_scroll = 1;
	} else if (box_on) {                            /* a box: held near or past the top/bottom edge */
		int edge = S(&ui, 28);
		if (smy < area.y + edge) drag_scroll = -1;
		else if (smy >= area.y + area.h - edge) drag_scroll = 1;
	}
	static long long moved_in;                      /* (one step for a picture, however often this runs for it: vwin_page) */
	if (drag_scroll && moved_in != vwin_picture_ms()) { moved_in = vwin_picture_ms(); scroll_off += drag_scroll * S(&ui, 10); }
	vui_scroll_begin(&ui, area, content_h, &scroll_off);
	if (box_on) {
		if (smx != -1 || smy != -1) box_update(area, smx, smy);   /* (-1, -1: the pointer left) */
		if (!ui.down) box_end();                    /* let go: this was the last update */
		if (drag_scroll < 0 && scroll_off <= 0) drag_scroll = 0;            /* at the end: no more timer */
		if (drag_scroll > 0 && scroll_off >= content_h - area.h) drag_scroll = 0;
	}
	int box_press = 0;                              /* this press went down on a row (its icon and name or the rest) */
	int dbl = -1, rclick_row = -2;
	int first = scroll_off / rh - 1, last = (scroll_off + area.h) / rh + 1;
	if (first < 0) first = 0;
	if (last >= nrows) last = nrows - 1;
	for (int i = first; i <= last; i++) {
		struct row *r = &rows[i];
		struct vui_rect rr = R(area.x + S(&ui, 6), area.y + i * rh, area.w - S(&ui, 12), rh);
		int clicked = vui_row(&ui, rr, r->sel, S(&ui, 10));
		if (ui.rclick && vui_over(&ui, rr)) rclick_row = i;
		if (ui.press && !drag_on && !box_on && vui_over(&ui, rr)) {
			/* on the icon or the name: the file is dragged; on the rest of the row: a box (like Windows Explorer) */
			int tw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 14), row_name(r));
			int name_end = name_x + (tw < name_w ? tw : name_w) + S(&ui, 10);
			box_press = 1;
			if (ui.click_x < name_end) { if (drag_allowed()) drag_row = i; }
			else if (box_allowed()) { box_arm = 1; box_x0 = ui.click_x; box_cy0 = ui.click_y - area.y + scroll_off; box_mode = (win->mods & VW_CTRL) ? 1 : (win->mods & VW_SHIFT) ? 2 : 0; }
		}
		if (r->type == FT_DIR) drop_zone(rr, row_path(r), 0, (float)S(&ui, 6));
		if (clicked) {
			int mods = win->mods;
			if (mods & VW_CTRL) { r->sel ^= 1; cursor = anchor_row = i; }
			else if ((mods & VW_SHIFT) && anchor_row >= 0 && anchor_row < nrows) { select_range(anchor_row, i); cursor = i; }
			else {
				if (nclicks >= 2) { dbl = i; nclicks = 0; }
				select_only(i);
				cursor = anchor_row = i;
			}
		}
		int dim = in_clip_cut(row_path(r));
		uint32_t tc = dim ? C_OFF : C_TEXT;
		int ic = icon_for(r);
		vk_icon(ui.cv, ic, VX(&ui, rr.x + S(&ui, 12)), VY(&ui, rr.y + (rh - S(&ui, 20)) / 2), S(&ui, 20), dim ? C_OFF : r->type == FT_DIR ? C_TEXT : C_TEXT2);
		vui_text(&ui, name_x, rr.y, rh, row_name(r), S(&ui, 14), tc, VK_REGULAR, name_w);
		if (view != V_FOLDER) vui_text(&ui, det_x, rr.y, rh, row_sub(r), S(&ui, 13), C_TEXT2, VK_REGULAR, detail - S(&ui, 10));
		if (r->type != FT_DIR) {
			char sz[32];
			fmt_size(r->size, sz, sizeof sz);
			vui_text(&ui, size_x, rr.y, rh, sz, S(&ui, 13), C_TEXT2, VK_REGULAR, S(&ui, 84));
		} else vui_text(&ui, size_x, rr.y, rh, "-", S(&ui, 13), C_OFF, VK_REGULAR, S(&ui, 84));
		char tm[40];
		fmt_time(r->mtime, tm, sizeof tm);
		vui_text(&ui, mod_x, rr.y, rh, tm, S(&ui, 13), C_TEXT2, VK_REGULAR, S(&ui, 150));
	}
	if (!nrows) {
		const char *msg = view == V_TRASH ? "The Trash is empty" : view == V_SEARCH ? (search_done ? "Nothing found" : "Searching...") : "This folder is empty";
		int tw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 15), msg);
		vui_text(&ui, area.x + (area.w - tw) / 2, area.y + S(&ui, 40), S(&ui, 30), msg, S(&ui, 15), C_OFF, VK_REGULAR, area.w);
	}
	int in_list = vui_over(&ui, area);
	vui_scroll_end(&ui);
	if (ui.press && in_list && !box_press && !drag_on && !box_on && box_allowed()) {   /* pressed on empty list space */
		box_arm = 1;
		box_x0 = ui.click_x;
		box_cy0 = ui.click_y - area.y + scroll_off;
		box_mode = (win->mods & VW_CTRL) ? 1 : (win->mods & VW_SHIFT) ? 2 : 0;
	}
	if (content_h > area.h) {
		int bh = (int)((long long)area.h * area.h / content_h), by = (int)((long long)scroll_off * area.h / content_h);
		vk_rrect(c, (float)(area.x + area.w - S(&ui, 8)), (float)(area.y + by + S(&ui, 2)), (float)S(&ui, 4), (float)(bh - S(&ui, 4)), (float)S(&ui, 2), C_OFF);
	}
	if (box_on && (smx != -1 || smy != -1)) draw_box(c, area, smx, smy);
	/* clicks on the list: double click opens, right click opens the menu, a click on nothing selects nothing */
	if (dbl >= 0) { open_row(dbl); }
	else if (rclick_row >= 0) {
		if (!rows[rclick_row].sel) { select_only(rclick_row); cursor = anchor_row = rclick_row; }
		menu_show(smx, smy, 1);
	} else if (ui.rclick && in_list) {
		for (int i = 0; i < nrows; i++) rows[i].sel = 0;
		menu_show(smx, smy, 0);
	} else if (ui.click && in_list && rclick_row == -2 && ui.active < 0) {
		/* a left click that hit no row (rows consume theirs) */
		int hit = 0;
		for (int i = first; i <= last && !hit; i++) {
			int ry = area.y + i * rh - scroll_off;
			if (ui.click_y >= ry && ui.click_y < ry + rh && ui.click_x >= area.x + S(&ui, 6) && ui.click_x < area.x + area.w - S(&ui, 6)) hit = 1;
		}
		if (!hit && !(win->mods & (VW_CTRL | VW_SHIFT))) for (int i = 0; i < nrows; i++) rows[i].sel = 0;
	}

	/* the bar at the bottom: what is selected, messages, hidden files */
	int sy = c->h - stat_h;
	vk_rrect(c, (float)x0, (float)sy, (float)(c->w - x0), (float)stat_h, 0, C_PANEL);
	vk_rrect(c, (float)x0, (float)sy, (float)(c->w - x0), 1, 0, C_LINE);
	char line[360];
	if (status[0]) snprintf(line, sizeof line, "%s", status);
	else if (view == V_SEARCH) {
		const char *more = srch && !search_done ? " (searching ...)" : srch && fsearch_truncated(srch) ? " (stopped at 1000)" : "";
		snprintf(line, sizeof line, "%d found%s", nrows, more);
		if (ns) { size_t l = strlen(line); snprintf(line + l, sizeof line - l, ", %d selected", ns); }
	} else if (ns) {
		uint64_t bytes = 0;
		int files = 0;
		for (int i = 0; i < nrows; i++) if (rows[i].sel && rows[i].type == FT_FILE) { bytes += rows[i].size; files++; }
		char sz[32] = "";
		if (files) { fmt_size(bytes, sz, sizeof sz); }
		snprintf(line, sizeof line, "%d of %d selected%s%s", ns, nrows, files ? ", " : "", sz);
	} else snprintf(line, sizeof line, "%d item%s", nrows, nrows == 1 ? "" : "s");
	vui_text(&ui, x0 + S(&ui, 16), sy, stat_h, line, S(&ui, 13), status[0] ? C_LIGHT : C_TEXT2, VK_REGULAR, c->w - x0 - S(&ui, 280));
	if (view != V_TRASH) {
		const char *lab = "Show hidden files";
		int lw = vk_text_width(ui.font, VK_REGULAR, S(&ui, 13), lab);
		int tx = c->w - S(&ui, 16) - S(&ui, 44);
		vui_text(&ui, tx - S(&ui, 10) - lw, sy, stat_h, lab, S(&ui, 13), C_TEXT2, VK_REGULAR, lw + S(&ui, 4));
		if (vui_toggle(&ui, tx, sy + (stat_h - S(&ui, 24)) / 2, show_hidden, 1)) do_action(A_HIDDEN);
	}

	if (blocked) { ui.mx = smx; ui.my = smy; }
	if (drag_on && smx >= 0) draw_drag_label(c, smx, smy);

	/* ---- things on top ---- */
	if (modal != M_NONE || job_visible()) vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x000000, 150));
	if (job_visible() && modal == M_NONE) {
		static const char *const verbs[] = { "Copying...", "Moving...", "Moving to the Trash...", "Deleting...", "Restoring...", "Emptying the Trash...", "Copying to Downloads..." };
		int cw = S(&ui, 420), ch = S(&ui, 150);
		struct vui_rect cr = R((c->w - cw) / 2, (c->h - ch) / 2, cw, ch);
		vk_soft_border(c, (float)cr.x, (float)cr.y, (float)cr.w, (float)cr.h, (float)S(&ui, 14), 1, C_TILE, C_BORDER);
		vui_text(&ui, cr.x + S(&ui, 24), cr.y + S(&ui, 18), S(&ui, 28), verbs[job.kind], S(&ui, 16), C_TEXT, VK_SEMIBOLD, cr.w - S(&ui, 48));
		struct vui_rect br = R(cr.x + S(&ui, 24), cr.y + S(&ui, 64), cr.w - S(&ui, 48), S(&ui, 8));
		vk_rrect(c, (float)br.x, (float)br.y, (float)br.w, (float)br.h, (float)S(&ui, 4), C_FIELD);
		if (job.total > 0) {
			int fwid = (int)((long long)br.w * (job.done > job.total ? job.total : job.done) / (long long)job.total);
			vk_rrect(c, (float)br.x, (float)br.y, (float)fwid, (float)br.h, (float)S(&ui, 4), C_ACCENT);
		} else {
			int seg = br.w / 4, pos = (int)((vwin_picture_ms() / 6) % (br.w - seg));
			vk_rrect(c, (float)(br.x + pos), (float)br.y, (float)seg, (float)br.h, (float)S(&ui, 4), C_ACCENT);
		}
		if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - S(&ui, 100), cr.y + ch - S(&ui, 56), S(&ui, 100), S(&ui, 36)), "Cancel", 0, !job.cancelled)) job_cancel();
	}
	if (modal != M_NONE) {
		int cw = S(&ui, 440);
		struct wline wl[14];
		int lines = modal_text[0] ? wrap_text(modal_text, cw - S(&ui, 48), S(&ui, 14), wl, 14) : 0;
		int napp = modal == M_OPENWITH ? (napps < 9 ? napps : 9) : 0;
		int ch = S(&ui, 150) + (modal == M_NAME ? S(&ui, 56) : 0) + (lines ? lines * S(&ui, 22) + S(&ui, 6) : 0) + napp * S(&ui, 40);
		struct vui_rect cr = R((c->w - cw) / 2, (c->h - ch) / 2, cw, ch);
		vk_soft_border(c, (float)cr.x, (float)cr.y, (float)cr.w, (float)cr.h, (float)S(&ui, 14), 1, C_TILE, C_BORDER);
		vui_text(&ui, cr.x + S(&ui, 24), cr.y + S(&ui, 18), S(&ui, 28), modal_title, S(&ui, 16), C_TEXT, VK_SEMIBOLD, cr.w - S(&ui, 48));
		int ty2 = cr.y + S(&ui, 58);
		if (lines) {
			for (int i = 0; i < lines; i++) {
				char tmp[600];
				snprintf(tmp, sizeof tmp, "%.*s", wl[i].len, modal_text + wl[i].off);
				vui_text(&ui, cr.x + S(&ui, 24), ty2, S(&ui, 22), tmp, S(&ui, 14), modal == M_NAME ? C_DANGER : C_TEXT2, VK_REGULAR, cr.w - S(&ui, 48));
				ty2 += S(&ui, 22);
			}
			ty2 += S(&ui, 6);
		}
		int bw = S(&ui, 100), bh = S(&ui, 36), by = cr.y + ch - S(&ui, 24) - bh, close_modal = 0, ok = 0;
		if (modal == M_NAME) {
			modal_fid = ui.nid;
			int r = vui_field(&ui, R(cr.x + S(&ui, 24), ty2, cr.w - S(&ui, 48), S(&ui, 40)), modal_field, sizeof modal_field, 0, "Name");
			if (modal_fresh) {
				modal_fresh = 0;
				const char *dot = modal_act == A_RENAME ? strrchr(modal_field, '.') : NULL;     /* a file's ending stays out of the selection */
				ui.anchor = 0;
				ui.cursor = dot && dot != modal_field ? (int)(dot - modal_field) : (int)strlen(modal_field);
			}
			if (r == 1) ok = 1;
			if (r == -1) close_modal = 1;
			if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - bw, by, bw, bh), modal_act == A_NEWFOLDER ? "Create" : "Rename", 1, 1)) ok = 1;
			if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - 2 * bw - S(&ui, 8), by, bw, bh), "Cancel", 0, 1)) close_modal = 1;
		} else if (modal == M_CONFIRM) {
			if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - bw, by, bw, bh), "Delete", 2, 1)) ok = 1;
			if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - 2 * bw - S(&ui, 8), by, bw, bh), "Cancel", 0, 1)) close_modal = 1;
		} else if (modal == M_MESSAGE) {
			if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - bw, by, bw, bh), "OK", 1, 1)) close_modal = 1;
		} else if (modal == M_OPENWITH) {
			int pick = -1;
			for (int i = 0; i < napp; i++) {
				struct vui_rect rr = R(cr.x + S(&ui, 16), ty2 + i * S(&ui, 40), cr.w - S(&ui, 32), S(&ui, 38));
				if (vui_row(&ui, rr, 0, (float)S(&ui, 8))) pick = i;
				vui_text(&ui, rr.x + S(&ui, 14), rr.y, rr.h, apps[i].name, S(&ui, 14), C_TEXT, VK_REGULAR, rr.w - S(&ui, 28));
			}
			if (!napps) vui_text(&ui, cr.x + S(&ui, 24), ty2, S(&ui, 30), "There are no apps to choose from.", S(&ui, 14), C_OFF, VK_REGULAR, cr.w - S(&ui, 48));
			if (vui_button(&ui, R(cr.x + cr.w - S(&ui, 24) - bw, by, bw, bh), "Cancel", 0, 1)) close_modal = 1;
			if (pick >= 0) {
				char *target = strdup(modal_target), id[64];   /* (modal_target is exact-size: a path of any length) */
				snprintf(id, sizeof id, "%s", apps[pick].id);
				modal = M_NONE;
				if (target) open_target(target, id, 0); else say("Out of memory.");
				free(target);
			}
		}
		if (ok) { modal_ok(); if (modal == M_NONE && ui.focus >= 0) vui_focus(&ui, -1); }
		if (close_modal) { modal = M_NONE; if (ui.focus >= 0) vui_focus(&ui, -1); vwin_redraw(win); }
	}
	if (menu_open) {
		int mw = S(&ui, 232), mh = S(&ui, 12), ih = S(&ui, VUI_MENU_ROW);
		for (int i = 0; i < menu_n; i++) mh += ih + (menu[i].line_before ? S(&ui, 9) : 0);
		int mx = menu_x + mw > c->w ? c->w - mw - S(&ui, 6) : menu_x, my = menu_y + mh > c->h ? c->h - mh - S(&ui, 6) : menu_y;
		struct vui_rect mr = R(mx, my, mw, mh);
		vui_popup(&ui, mr);
		int y = my + S(&ui, 6), picked = A_NONE;
		for (int i = 0; i < menu_n; i++) {
			if (menu[i].line_before) { vui_divider(&ui, mx + S(&ui, 10), y + S(&ui, 4), mw - S(&ui, 20)); y += S(&ui, 9); }
			if (vui_popup_row(&ui, R(mx + S(&ui, 6), y, mw - S(&ui, 12), ih), menu_icon(menu[i].act), menu[i].label, -1, menu[i].enabled)) picked = menu[i].act;
			y += ih;
		}
		int outside = (ui.press || ui.rclick) && !(ui.mx >= mr.x && ui.mx < mr.x + mr.w && ui.my >= mr.y && ui.my < mr.y + mr.h);
		if (picked != A_NONE) { menu_open = 0; do_action(picked); }
		else if (outside) { menu_open = 0; vwin_redraw(win); }
	}
	/* The keys go to a text field only while there is one that has the focus. */
	if (ui.focus >= 0 && ui.focus != search_fid && ui.focus != modal_fid) ui.focus = -1;
	vui_end(&ui);
	/* timers: search, messages, the progress window, the caret of a text field */
	rearm();
}

/* ---- window callbacks ------------------------------------------------------------------------------------------------ */

static void step_search(void)
{
	if (!srch || search_done) return;
	int before = nrows;
	int more = fsearch_step(srch, 12);
	search_sync();
	if (!more) { search_done = 1; vwin_redraw(win); }
	else if (nrows != before) vwin_redraw(win);
}

static void rearm(void)
{
	long long now = vwin_now_ms(), next = 0;
#define NEXT(t) do { long long t_ = (t); if (t_ && (!next || t_ < next)) next = t_; } while (0)
	NEXT(search_due);
	if (srch && !search_done) NEXT(now + 6);
	NEXT(status_until);
	if (job.active && !job_visible()) NEXT(job.start + 400);
	if (job_visible() && job.total == 0) NEXT(now + 60);
	NEXT(quit_at);
	if (drag_scroll) NEXT(now + 16);
#undef NEXT
	if (next) vwin_wake_at(win, next);
}

static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(win); return; }
	if (search_due && now >= search_due) { apply_search(); vwin_redraw(win); }
	step_search();                                  /* (asks for a picture itself when it has found something) */
	if (status_until && now >= status_until) { status[0] = 0; status_until = 0; vwin_redraw(win); }
	if (job.active || drag_scroll) vwin_redraw(win);
	rearm();
}

/* Clicks are counted when the events arrive, not when the picture is made: two quick clicks can share one picture. */
static int up_x, up_y;
static long long up_ms;

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	if (what == VW_PTR_UP && button == BTN_LEFT && (drag_on || drag_swallow)) {
		/* the end of a drag: drop where the last picture had a place under the pointer; no click */
		int z = drag_on ? drop_at(x, y) : -1;
		uint32_t token;
		const char *app = drag_on ? vwin_drag_target(win, &token) : NULL;
		if (app && !*app) say(drag_n > 1 ? "Drag one file at a time to open it." : "That app cannot open this item.");
		else if (app) {
			const char *file = drag_list[0];
			if (strlen(file) > 400) say("This path is too long to open. Try a shorter name.");
			else open_target(file, app, token);
		} else if (z >= 0) drop_on(z, (win->mods & VW_CTRL) != 0);
		drag_end();
		drag_swallow = 0;
		vui_pointer(&ui, what, x, y, button);
		ui.click = 0;
		ui.active = -1;
		nclicks = 0;
		return;
	}
	if (what == VW_PTR_UP && button == BTN_LEFT && box_on) {
		/* the end of a box: the next picture selects up to here and ends it; no click */
		vui_pointer(&ui, what, x, y, button);
		ui.click = 0;
		ui.active = -1;
		nclicks = 0;
		return;
	}
	if (what == VW_PTR_UP && button == BTN_LEFT) {
		drag_row = -1;
		box_arm = 0;
		long long t = vwin_now_ms();
		if (t - up_ms < 450 && abs(x - up_x) < S(&ui, 6) && abs(y - up_y) < S(&ui, 6)) nclicks++;
		else nclicks = 1;
		up_ms = t; up_x = x; up_y = y;
	}
	if (dbg) fprintf(stderr, "pointer %d at %d,%d button %d\n", what, x, y, button);
	vui_pointer(&ui, what, x, y, button);
}
static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; vui_scroll(&ui, dy); }
static void on_resized(struct vwin *w) { ui.s = w->scale; }
static void scan_drives(void)
{
	if (root[0]) return;  /* Headless tests use their own root. */
	if (drag_on) { drag_end(); drag_swallow = 1; }
	media_scan();
	if (fops_inside(MEDIA_DIR, modal_target) && (!media_for(modal_target) || !media_for(modal_target)->mounted)) modal = M_NONE;
	if (fops_inside(MEDIA_DIR, cwd) && (!media_for(cwd) || !media_for(cwd)->mounted)) {
		modal = M_NONE;
		enter_folder(home, 0);
		say("The drive has been disconnected.");
	}
	vwin_redraw(win);
}

static void on_media(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	if (media_event(fd)) scan_drives();
}

static void on_focus(struct vwin *w, int has)
{
	(void)w;
	if (has) { ui.blink0 = vwin_now_ms(); scan_drives(); }
	vwin_redraw(win);
}

static void move_cursor(int to, int extend)
{
	if (!nrows) return;
	if (to < 0) to = 0;
	if (to >= nrows) to = nrows - 1;
	if (extend && anchor_row >= 0 && anchor_row < nrows) select_range(anchor_row, to);
	else { select_only(to); anchor_row = to; }
	cursor = to;
	ensure_visible(to);
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	int ctrl = mods & VW_CTRL, shift = mods & VW_SHIFT, alt = mods & VW_ALT;
	if (dbg) fprintf(stderr, "key %u ch %u mods %d modal %d focus %d\n", code, ch, mods, modal, ui.focus);
	if (ctrl && code == KEY_W) { vwin_quit(win); return; }
	if (drag_on) {
		if (code == KEY_ESC) { drag_end(); drag_swallow = 1; }
		vwin_redraw(win);                       /* Ctrl changes the label between Move and Copy */
		return;
	}
	if (box_on) {
		if (code == KEY_ESC) { box_cancel(); drag_swallow = 1; }
		vwin_redraw(win);
		return;
	}
	if (job_visible() && modal == M_NONE) { if (code == KEY_ESC) job_cancel(); return; }
	if (modal != M_NONE) {
		if (modal == M_NAME) { vui_key(&ui, code, ch, mods); return; }
		if (code == KEY_ESC) { modal = M_NONE; vwin_redraw(win); }
		else if ((code == KEY_ENTER || code == KEY_KPENTER) && (modal == M_CONFIRM || modal == M_MESSAGE)) {
			if (modal == M_MESSAGE) { modal = M_NONE; vwin_redraw(win); } else modal_ok();
			vwin_redraw(win);
		}
		return;
	}
	if (menu_open) { if (code == KEY_ESC) { menu_open = 0; vwin_redraw(win); } return; }
	if (ui.focus >= 0) {
		if (code == KEY_DOWN && nrows) { vui_focus(&ui, -1); move_cursor(0, 0); vwin_redraw(win); return; }
		vui_key(&ui, code, ch, mods);
		return;
	}
	int ns = count_sel();
	switch (code) {
	case KEY_UP: move_cursor(cursor < 0 ? nrows - 1 : cursor - 1, shift); break;
	case KEY_DOWN: move_cursor(cursor < 0 ? 0 : cursor + 1, shift); break;
	case KEY_PAGEUP: move_cursor((cursor < 0 ? 0 : cursor) - list_h / S(&ui, ROWH), shift); break;
	case KEY_PAGEDOWN: move_cursor((cursor < 0 ? 0 : cursor) + list_h / S(&ui, ROWH), shift); break;
	case KEY_HOME: move_cursor(0, shift); break;
	case KEY_END: move_cursor(nrows - 1, shift); break;
	case KEY_ENTER: case KEY_KPENTER: if (ns == 1) open_row(first_sel()); break;
	case KEY_BACKSPACE: go_up(); break;
	case KEY_LEFT: if (alt) go_back(); break;
	case KEY_RIGHT: if (alt && ns == 1) open_row(first_sel()); break;
	case KEY_DELETE: do_action(view == V_TRASH || media_for(cwd) || shift ? A_DELFOREVER : A_TRASH); break;
	case KEY_F2: do_action(A_RENAME); break;
	case KEY_F5: do_action(A_REFRESH); break;
	case KEY_ESC: if (view == V_SEARCH) go_back(); else for (int i = 0; i < nrows; i++) rows[i].sel = 0; break;
	case KEY_A: if (ctrl) do_action(A_SELECTALL); break;
	case KEY_C: if (ctrl) do_action(A_COPY); break;
	case KEY_X: if (ctrl) do_action(A_CUT); break;
	case KEY_V: if (ctrl) do_action(A_PASTE); break;
	case KEY_H: if (ctrl) do_action(A_HIDDEN); break;
	case KEY_R: if (ctrl) do_action(A_REFRESH); break;
	case KEY_N: if (ctrl && shift) do_action(A_NEWFOLDER); break;
	case KEY_F: if (ctrl && view != V_TRASH) vui_focus_next(&ui); break;
	}
	if (code == KEY_DELETE && view != V_TRASH && shift && ns) { /* Shift+Delete outside the Trash only trashes */ }
	vwin_redraw(win);
}

static const struct vwin_ops ops = { .fallback = launch_request, .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	if (getenv("VFILES_ROOT")) root = getenv("VFILES_ROOT");
	dbg = getenv("VFILES_DEBUG") != NULL;
	const char *h = getenv("VFILES_HOME");
	if (!h || !*h) h = getenv("HOME");
	if (!h || !*h) { struct passwd *pw = getpwuid(getuid()); h = pw ? pw->pw_dir : "/root"; }
	char *rh = realpath(h, NULL);
	if (rh) home = rh;
	else vk_set(&home, "%s", h);
	int shot = 0, start_trash = 0;
	const char *start = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--secs") && i + 1 < argc) shot = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--path") && i + 1 < argc) start = argv[++i];
		else if (!strcmp(argv[i], "--trash")) start_trash = 1;
		else if (argv[i][0] == '/') {                     /* the file to open: Writer's socket (opened by Writer's Open) */
			struct stat st;
			if (!stat(argv[i], &st) && S_ISSOCK(st.st_mode) && strlen(argv[i]) < sizeof ((struct sockaddr_un *)0)->sun_path) {
				vk_set(&pick_sock, "%s", argv[i]);
				for (int k = 0; k < (int)(sizeof pickers / sizeof pickers[0]); k++)
					if (strstr(argv[i], pickers[k].dir)) pick_kind = k;
			}
		}
	}
	if (fops_prepare_home(home, APPS_GID)) fprintf(stderr, "vfiles: cannot prepare %s: %s\n", home, strerror(errno));
	win = vwin_create("Files", "files", LOOK_WIDTH(680), 680, 700, 440, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	vwin_page(win);
	ui.rows_ok = 1;                    /* a hover or a caret blink redraws only its rows (review 2026-12-06) */
	load_apps();
	vk_set(&cwd, "%s", home);
	if (!root[0]) {
		media_fd = media_watch();
		if (media_fd >= 0) vwin_watch_fd(win, media_fd, on_media, NULL);
		media_scan();
	}
	if (start && enter_folder(start, 0)) vk_set(&cwd, "%s", home);
	if (start_trash && !pick_sock[0]) enter_trash(0);
	else if (!start) load_folder();
	if (shot) quit_at = vwin_now_ms() + shot * 1000L;
	vwin_redraw(win);
	rearm();
	vwin_run(win);
	if (job.active) { kill(job.pid, SIGTERM); waitpid(job.pid, NULL, 0); }
	if (media_fd >= 0) close(media_fd);
	free(media);
	vwin_destroy(win);
	return 0;
}
