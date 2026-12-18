/* vdocapp: see vdocapp.h. The dialogs look and behave as Writer's (writer.c), whose code this follows. */
#define _GNU_SOURCE
#include "vdocapp.h"
#include "fops.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pwd.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define APPS_GID 20000
#define MAX_FILE (64u << 20)

struct da da;

enum { M_NONE, M_SAVEAS, M_UNSAVED, M_OVERWRITE, M_MESSAGE };
static int modal, modal_fresh, exporting, overwrite_ok, after_quit, name_fid = -1;
static char modal_title[160], modal_text[800], name_buf[256], *pending_path = vk_nothing;
static char *folders[3] = { vk_nothing, vk_nothing, vk_nothing }, folder_label[3][64];
static int nfolders, folder_sel;

/* *d = s. Nothing happens when they are already the same text: a caller can pass da.file_path or pending_path itself as s
   and keep using it. */
static void set_path(char **d, const char *s)
{
	if (*d != s && strcmp(*d, s)) vk_set(d, "%s", s);
}

static void cp(char *d, size_t n, const char *s)
{
	size_t l = strlen(s);
	if (l >= n) l = n - 1;
	memmove(d, s, l);
	d[l] = 0;
}

static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

const char *da_base(const char *path)
{
	const char *s = strrchr(path, '/');
	return s ? s + 1 : path;
}

static int ext_is(const char *p, const char *e)
{
	size_t a = strlen(p), b = strlen(e);
	return a >= b && !strcasecmp(p + a - b, e);
}

static int has_ctrl(const char *s)
{
	for (; *s; s++) if ((unsigned char)*s < 32 || *s == 127) return 1;
	return 0;
}

void da_setup(const struct da_spec *sp)
{
	memset(&da, 0, sizeof da);
	da.root = da.home = da.file_path = vk_nothing;
	da.sp = sp;
	char k[64];
	snprintf(k, sizeof k, "%s_ROOT", sp->env_prefix);
	if (getenv(k)) vk_set(&da.root, "%s", getenv(k));
	snprintf(k, sizeof k, "%s_DEBUG", sp->env_prefix);
	da.dbg = getenv(k) != NULL;
	snprintf(k, sizeof k, "%s_HOME", sp->env_prefix);
	const char *h = getenv(k);
	if (!h || !*h) h = getenv("HOME");
	if (!h || !*h) { struct passwd *pw = getpwuid(getuid()); h = pw ? pw->pw_dir : "/root"; }
	char *rh = realpath(h, NULL);
	if (rh) da.home = rh;
	else vk_set(&da.home, "%s", h);
	if (fops_prepare_home(da.home, APPS_GID)) fprintf(stderr, "%s: cannot prepare %s: %s\n", sp->app_id, da.home, strerror(errno));
}

void da_start(struct vwin *w, struct vui *ui)
{
	da.win = w;
	da.ui = ui;
	da_update_title();
}

void da_update_title(void)
{
	static char last[400];
	char t[400];
	snprintf(t, sizeof t, "%.200s%s - %s", da.file_path[0] ? da_base(da.file_path) : "Untitled", da.modified ? " *" : "", da.sp->name);
	if (strcmp(t, last)) { cp(last, sizeof last, t); vwin_set_title(da.win, t); }
}

void da_message(const char *title, const char *fmt, ...)
{
	va_list ap;
	cp(modal_title, sizeof modal_title, title);
	va_start(ap, fmt);
	vsnprintf(modal_text, sizeof modal_text, fmt, ap);
	va_end(ap);
	modal = M_MESSAGE;
	if (da.dbg) fprintf(stderr, "message: %s | %s\n", modal_title, modal_text);
	vwin_redraw(da.win);
}

void da_say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(da.status, sizeof da.status, fmt, ap);
	va_end(ap);
	da.status_until = vwin_now_ms() + 4000;
	if (da.dbg) fprintf(stderr, "say: %s\n", da.status);
	vwin_redraw(da.win);
}


int da_modal(void) { return modal != M_NONE; }

/* ---- files --------------------------------------------------------------------------------------------------------------- */

static char *read_file(const char *path, size_t *n, char *err, size_t el)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
	if (fd < 0) { snprintf(err, el, "%s", strerror(errno)); return NULL; }
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) { snprintf(err, el, "That is not a file."); close(fd); return NULL; }
	if ((unsigned long long)st.st_size > MAX_FILE) { snprintf(err, el, "The file is too big."); close(fd); return NULL; }
	char *b = malloc((size_t)st.st_size + 1);
	if (!b) { snprintf(err, el, "Out of memory."); close(fd); return NULL; }
	size_t got = 0;
	while (got < (size_t)st.st_size) {
		ssize_t r = read(fd, b + got, (size_t)st.st_size - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) break;
		got += (size_t)r;
	}
	close(fd);
	b[got] = 0;
	*n = got;
	return b;
}

int da_write_file(const char *path, const char *data, size_t n, char *err, size_t el)
{
	char real[PATH_MAX], tmp[PATH_MAX + 40];
	if (!realpath(path, real)) cp(real, sizeof real, path);
	struct stat st;
	int have = !stat(real, &st);
	if (have && !S_ISREG(st.st_mode)) { snprintf(err, el, "%.100s is not a plain file.", da_base(real)); return -1; }
	char dir[PATH_MAX];
	cp(dir, sizeof dir, real);
	char *sl = strrchr(dir, '/');
	if (sl) { if (sl == dir) dir[1] = 0; else *sl = 0; } else cp(dir, sizeof dir, ".");
	snprintf(tmp, sizeof tmp, "%s/.%s.%s-%d", dir, da_base(real), da.sp->app_id, (int)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, have ? (st.st_mode & 07777) | 0600 : 0644);
	if (fd < 0) { snprintf(err, el, "%s", strerror(errno)); return -1; }
	size_t done = 0;
	while (done < n) {
		ssize_t w = write(fd, data + done, n - done);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) { snprintf(err, el, "%s", strerror(errno)); close(fd); unlink(tmp); return -1; }
		done += (size_t)w;
	}
	if (have) { (void)!fchown(fd, st.st_uid, st.st_gid); (void)!fchmod(fd, st.st_mode & 07777); }
	if (fsync(fd)) { snprintf(err, el, "%s", strerror(errno)); close(fd); unlink(tmp); return -1; }
	close(fd);
	if (rename(tmp, real)) { snprintf(err, el, "%s", strerror(errno)); unlink(tmp); return -1; }
	char dl[PATH_MAX];
	snprintf(dl, sizeof dl, "%.4000s/Downloads", da.home);
	if (fops_inside(dl, real)) fops_share(real, APPS_GID);      /* sandboxed apps can read it there */
	return 0;
}

int da_open_path(const char *path)
{
	char err[300], abs[PATH_MAX];
	if (path[0] != '/') {
		char cwd[PATH_MAX];
		if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0;
		size_t prefix = strlen(cwd), length = strlen(path);
		if (prefix && prefix + 1 + length < sizeof abs) {
			memcpy(abs, cwd, prefix);
			abs[prefix] = '/';
			memcpy(abs + prefix + 1, path, length + 1);
			path = abs;
		}
	}
	size_t n;
	char *data = read_file(path, &n, err, sizeof err);
	if (!data) { da_message("Cannot open the file", "%s: %s", da_base(path), err); return -1; }
	if (da.sp->load(data, n, err, sizeof err)) {
		free(data);
		da_message("Cannot open the file", "%s: %s", da_base(path), err);
		return -1;
	}
	free(data);
	set_path(&da.file_path, path);
	da.modified = 0;
	da_update_title();
	vwin_redraw(da.win);
	return 0;
}

static void do_write(const char *path)
{
	char err[300];
	size_t n;
	if (exporting) {
		exporting = 0;
		char *data = da.sp->export_(&n, err, sizeof err);
		if (!data) { da_message("Cannot export", "%s", err); return; }
		int r = da_write_file(path, data, n, err, sizeof err);
		free(data);
		if (r) { da_message("Cannot export", "%s: %s", da_base(path), err); return; }
		da_say("Exported %s.", da_base(path));
		return;
	}
	char *data = da.sp->save(&n);
	if (!data) { da_message("Cannot save", "Out of memory."); after_quit = 0; return; }
	int r = da_write_file(path, data, n, err, sizeof err);
	free(data);
	if (r) { da_message("Cannot save", "%s: %s", da_base(path), err); after_quit = 0; return; }
	set_path(&da.file_path, path);
	da.modified = 0;
	da_update_title();
	da_say("Saved %s.", da_base(path));
	if (after_quit) vwin_quit(da.win);
}

static void finish_target(const char *path)
{
	struct stat st;
	if ((exporting || strcmp(path, da.file_path)) && !overwrite_ok && !lstat(path, &st)) {
		set_path(&pending_path, path);
		cp(modal_title, sizeof modal_title, "Replace the file?");
		snprintf(modal_text, sizeof modal_text, "A file called %.200s is already there. %s will replace it.", da_base(path), exporting ? "Exporting" : "Saving");
		modal = M_OVERWRITE;
		return;
	}
	overwrite_ok = 0;
	modal = M_NONE;
	do_write(path);
}

static void load_folders(void)
{
	nfolders = 0;
	if (da.file_path[0]) {
		char d[PATH_MAX];
		cp(d, sizeof d, da.file_path);
		char *sl = strrchr(d, '/');
		if (sl && sl != d) {
			*sl = 0;
			vk_set(&folders[nfolders], "%s", d);
			cp(folder_label[nfolders], sizeof folder_label[0], da_base(d));
			nfolders++;
		}
	}
	const char *names[2] = { "Documents", "Downloads" };
	for (int i = 0; i < 2; i++) {
		vk_set(&folders[nfolders], "%s/%s", da.home, names[i]);
		int dup = 0;
		for (int k = 0; k < nfolders; k++) if (!strcmp(folders[k], folders[nfolders])) dup = 1;
		if (dup) continue;
		cp(folder_label[nfolders], sizeof folder_label[0], names[i]);
		nfolders++;
	}
	folder_sel = 0;
	if (!da.file_path[0]) for (int i = 0; i < nfolders; i++) if (!strcmp(folder_label[i], "Documents")) folder_sel = i;
}

static void open_saveas(int exp)
{
	exporting = exp;
	load_folders();
	char nm[256];
	cp(nm, sizeof nm, da.file_path[0] ? da_base(da.file_path) : "Untitled");
	char *dot = strrchr(nm, '.');
	if (dot && dot != nm) *dot = 0;
	snprintf(name_buf, sizeof name_buf, "%.200s%s", nm, exp ? da.sp->export_ext : da.sp->ext);
	snprintf(modal_title, sizeof modal_title, "%s", exp ? da.sp->export_label : "Save as");
	modal_text[0] = 0;
	modal = M_SAVEAS;
	modal_fresh = 1;
	vui_focus_next(da.ui);
	vwin_redraw(da.win);
}

static void saveas_ok(void)
{
	size_t l = strlen(name_buf);
	if (!l || l >= 200 || strchr(name_buf, '/') || !strcmp(name_buf, ".") || !strcmp(name_buf, "..") || has_ctrl(name_buf)) {
		snprintf(modal_text, sizeof modal_text, "That name cannot be used: it is empty, has a slash in it or has odd characters.");
		return;
	}
	char name[300];
	const char *want = exporting ? da.sp->export_ext : da.sp->ext;
	cp(name, sizeof name, name_buf);
	if (!ext_is(name, want)) snprintf(name + strlen(name), sizeof name - strlen(name), "%s", want);
	char path[PATH_MAX + 300];
	snprintf(path, sizeof path, "%s/%s", folders[folder_sel], name);
	if (strlen(path) >= PATH_MAX - 1) { snprintf(modal_text, sizeof modal_text, "That name is too long."); return; }
	struct stat st;
	if (stat(folders[folder_sel], &st) || !S_ISDIR(st.st_mode)) { snprintf(modal_text, sizeof modal_text, "That folder is not there."); return; }
	overwrite_ok = 0;
	modal = M_NONE;
	if (da.ui->focus >= 0) vui_focus(da.ui, -1);
	finish_target(path);
}

void da_cmd_save(int as)
{
	if (as || !da.file_path[0]) { open_saveas(0); return; }
	exporting = 0;
	overwrite_ok = 1;
	finish_target(da.file_path);
}

void da_cmd_export(void) { open_saveas(1); }

/* ---- other apps ------------------------------------------------------------------------------------------------------------ */

static int launch_fd = -1;
static char launch_buf[300];
static size_t launch_len;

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
	vwin_unwatch_fd(da.win, fd);
	close(fd);
	launch_fd = -1;
	if (strncmp(launch_buf, "ok", 2)) da_message("Cannot start the app", "%s", !strncmp(launch_buf, "error ", 6) ? launch_buf + 6 : "The app did not start.");
}

void da_launch(const char *id, const char *file)
{
	if (launch_fd >= 0) { vwin_unwatch_fd(da.win, launch_fd); close(launch_fd); launch_fd = -1; }
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) { da_message("Cannot start the app", "%s", strerror(errno)); return; }
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s/run/vinit/apps", da.root);
	char req[PATH_MAX + 100];
	int rl = file ? snprintf(req, sizeof req, "launch %s %s\n", id, file) : snprintf(req, sizeof req, "launch %s\n", id);
	if (rl < 0 || (size_t)rl >= sizeof req) { close(fd); da_message("Cannot start the app", "The file's name is too long."); return; }
	if (connect(fd, (struct sockaddr *)&a, sizeof a) || write(fd, req, (size_t)rl) != rl) {
		da_message("Cannot start the app", "The app launcher does not answer (%s).", strerror(errno));
		close(fd);
		return;
	}
	launch_fd = fd;
	launch_len = 0;
	vwin_watch_fd(da.win, fd, launch_cb, NULL);
}

/* ---- Open: Files picks the document (as Writer's Open, writer.c) ------------------------------------------------------------ */

static int open_lfd = -1;
static char open_sock[sizeof ((struct sockaddr_un *)0)->sun_path];   /* (the longest a socket's path can be) */

int da_drop_file(struct vwin *w, const char *path)
{
	(void)w;
	int empty = !da_modal() && !da.file_path[0] && !da.modified && da.sp->blank();
	if (!path) return empty;
	if (empty) da_open_path(path);
	else da_launch(da.sp->app_id, path);
	return 0;
}

static void open_conn(struct vwin *w, int lfd, void *ud)
{
	(void)w; (void)ud;
	int c = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
	if (c < 0) return;
	struct ucred cr;
	socklen_t cl = sizeof cr;
	char line[PATH_MAX + 16];
	size_t n = 0;
	if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) || cr.uid != getuid()) { close(c); return; }
	struct pollfd p = { c, POLLIN, 0 };
	while (n < sizeof line - 1 && poll(&p, 1, 1000) > 0) {
		ssize_t r = read(c, line + n, sizeof line - 1 - n);
		if (r <= 0) break;
		n += (size_t)r;
		if (memchr(line, '\n', n)) break;
	}
	line[n] = 0;
	char *nl = strchr(line, '\n');
	if (!nl || strncmp(line, "open /", 6)) { close(c); return; }
	*nl = 0;
	const char *path = line + 5;
	int here = !da.file_path[0] && !da.modified && da.sp->blank();
	if (da.dbg) fprintf(stderr, "%s: Files picked %s (%s)\n", da.sp->app_id, path, here ? "opened here" : "a new window");
	if (here) da_open_path(path);
	else da_launch(da.sp->app_id, path);
	(void)!write(c, "ok\n", 3);
	close(c);
}

static int open_socket(void)
{
	if (open_lfd >= 0) return 0;
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%s/run/%s", da.root, da.sp->sock_dir);
	if (mkdir(dir, 0700) && errno != EEXIST) return -1;
	struct stat st;
	if (lstat(dir, &st) || !S_ISDIR(st.st_mode) || st.st_uid != getuid()) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	int n = snprintf(open_sock, sizeof open_sock, "%s/open-%d", dir, (int)getpid());
	if (n < 0 || (size_t)n >= sizeof a.sun_path) { open_sock[0] = 0; return -1; }
	memcpy(a.sun_path, open_sock, (size_t)n + 1);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	if (fd < 0) return -1;
	unlink(open_sock);
	if (bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 4)) { close(fd); unlink(open_sock); open_sock[0] = 0; return -1; }
	open_lfd = fd;
	vwin_watch_fd(da.win, fd, open_conn, NULL);
	return 0;
}

void da_cmd_open(void)
{
	if (open_socket()) { da_launch("files", NULL); return; }
	da_launch("files", open_sock);
}

void da_finish(void)
{
	if (open_lfd < 0) return;
	close(open_lfd);
	open_lfd = -1;
	if (open_sock[0]) unlink(open_sock);
}

/* ---- the dialogs --------------------------------------------------------------------------------------------------------- */

static void modal_cancel(void)
{
	modal = M_NONE;
	after_quit = 0;
	exporting = 0;
	if (da.ui->focus >= 0) vui_focus(da.ui, -1);
	vwin_redraw(da.win);
}

static void modal_default(void)
{
	switch (modal) {
	case M_UNSAVED: modal = M_NONE; after_quit = 1; da_cmd_save(0); break;
	case M_OVERWRITE: modal = M_NONE; overwrite_ok = 1; finish_target(pending_path); break;
	case M_MESSAGE: modal = M_NONE; break;
	default: break;
	}
	vwin_redraw(da.win);
}

int da_close(void)
{
	if (modal != M_NONE) return 0;
	if (!da.modified) return 1;
	cp(modal_title, sizeof modal_title, "Save your changes?");
	snprintf(modal_text, sizeof modal_text, "%.200s has changes that are not saved. They are lost if you close without saving.",
	         da.file_path[0] ? da_base(da.file_path) : "This document");
	modal = M_UNSAVED;
	vwin_redraw(da.win);
	return 0;
}

int da_key(unsigned code, uint32_t ch, int mods)
{
	if (modal == M_NONE) return 0;
	if (modal == M_SAVEAS) {
		if (code == KEY_ESC && da.ui->focus < 0) modal_cancel();
		else if ((code == KEY_ENTER || code == KEY_KPENTER) && da.ui->focus < 0) { saveas_ok(); vwin_redraw(da.win); }
		else vui_key(da.ui, code, ch, mods);
		return 1;
	}
	if (code == KEY_ESC) { if (modal == M_MESSAGE) modal = M_NONE; else modal_cancel(); }
	else if (code == KEY_ENTER || code == KEY_KPENTER) modal_default();
	vwin_redraw(da.win);
	return 1;
}

/* Word wrap of the dialog's text: up to `max` lines that fit `w`. */
static int wrap(const char *t, int w, int px, int *off, int *len, int max)
{
	int n = 0, i = 0, L = (int)strlen(t);
	while (i < L && n < max) {
		int best = -1, j = i;
		while (j <= L) {
			if (j == L || t[j] == ' ') {
				char tmp[800];
				snprintf(tmp, sizeof tmp, "%.*s", j - i, t + i);
				if (vk_text_width(da.ui->font, VK_REGULAR, px, tmp) > w && best >= 0) break;
				best = j;
				if (j == L) break;
			}
			j++;
		}
		if (best < 0) best = L;
		off[n] = i; len[n] = best - i; n++;
		i = best;
		while (i < L && t[i] == ' ') i++;
	}
	return n;
}

void da_draw_modal(struct vk_canvas *c)
{
	if (modal == M_NONE) { name_fid = -1; return; }
	struct vui *ui = da.ui;
	int s = da.win->scale;
	vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x000000, 150));
	int cw = 480 * s;
	if (cw > c->w - 24 * s) cw = c->w - 24 * s;
	int off[10], len[10];
	int lines = modal_text[0] ? wrap(modal_text, cw - 48 * s, 14 * s, off, len, 10) : 0;
	int ch = 150 * s + (lines ? lines * 22 * s + 6 * s : 0);
	if (modal == M_SAVEAS) ch = 236 * s + lines * 22 * s;
	struct vui_rect cr = R((c->w - cw) / 2, (c->h - ch) / 2, cw, ch);
	vk_rrect_border(c, (float)cr.x, (float)cr.y, (float)cr.w, (float)cr.h, (float)(14 * s), 1, C_TILE, C_BORDER);
	vui_text(ui, cr.x + 24 * s, cr.y + 18 * s, 28 * s, modal_title, 16 * s, C_TEXT, VK_SEMIBOLD, cr.w - 48 * s);
	int ty = cr.y + 58 * s;
	int bw = 110 * s, bh = 36 * s, by = cr.y + ch - 24 * s - bh, rx = cr.x + cr.w - 24 * s;
	if (modal == M_SAVEAS) {
		name_fid = ui->nid;
		int r = vui_field(ui, R(cr.x + 24 * s, ty, cr.w - 48 * s, 40 * s), name_buf, sizeof name_buf, 0, "Name");
		if (modal_fresh) {
			modal_fresh = 0;
			const char *dot = strrchr(name_buf, '.');
			ui->anchor = 0;
			ui->cursor = dot && dot != name_buf ? (int)(dot - name_buf) : (int)strlen(name_buf);
			vwin_redraw(da.win);
		}
		vui_text(ui, cr.x + 24 * s, ty + 48 * s, 22 * s, "Save in", 13 * s, C_TEXT2, VK_REGULAR, cr.w - 48 * s);
		int fw = (cr.w - 48 * s - (nfolders - 1) * 8 * s) / (nfolders ? nfolders : 1);
		for (int i = 0; i < nfolders; i++) {
			struct vui_rect fr = R(cr.x + 24 * s + i * (fw + 8 * s), ty + 74 * s, fw, 36 * s);
			if (vui_row(ui, fr, i == folder_sel, (float)(8 * s))) folder_sel = i;
			vk_rrect_border(c, (float)fr.x, (float)fr.y, (float)fr.w, (float)fr.h, (float)(8 * s), (float)s, VK_RGBA(0x000000, 0), i == folder_sel ? C_ACCENT : C_BORDER);
			int tw = vk_text_width(ui->font, VK_REGULAR, 14 * s, folder_label[i]);
			if (tw > fr.w - 12 * s) tw = fr.w - 12 * s;
			vui_text(ui, fr.x + (fr.w - tw) / 2, fr.y, fr.h, folder_label[i], 14 * s, C_TEXT, VK_REGULAR, fr.w - 12 * s);
		}
		int ey = ty + 120 * s;
		for (int i = 0; i < lines; i++) {
			char tmp[800];
			snprintf(tmp, sizeof tmp, "%.*s", len[i], modal_text + off[i]);
			vui_text(ui, cr.x + 24 * s, ey, 22 * s, tmp, 14 * s, C_DANGER, VK_REGULAR, cr.w - 48 * s);
			ey += 22 * s;
		}
		int ok = r == 1;
		if (vui_button(ui, R(rx - bw, by, bw, bh), exporting ? "Export" : "Save", 1, 1)) ok = 1;
		if (vui_button(ui, R(rx - 2 * bw - 8 * s, by, bw, bh), "Cancel", 0, 1) || r == -1) modal_cancel();
		else if (ok) saveas_ok();
		if (ui->focus >= 0 && ui->focus != name_fid) ui->focus = -1;
		return;
	}
	for (int i = 0; i < lines; i++) {
		char tmp[800];
		snprintf(tmp, sizeof tmp, "%.*s", len[i], modal_text + off[i]);
		vui_text(ui, cr.x + 24 * s, ty, 22 * s, tmp, 14 * s, C_TEXT2, VK_REGULAR, cr.w - 48 * s);
		ty += 22 * s;
	}
	int act = 0, cancel = 0;
	if (modal == M_UNSAVED) {
		if (vui_button(ui, R(rx - bw, by, bw, bh), "Save", 1, 1)) act = 1;
		if (vui_button(ui, R(rx - 2 * bw - 28 * s, by, bw + 20 * s, bh), "Don't save", 2, 1)) { vwin_quit(da.win); return; }
		if (vui_button(ui, R(rx - 3 * bw - 36 * s, by, bw, bh), "Cancel", 0, 1)) cancel = 1;
	} else if (modal == M_OVERWRITE) {
		if (vui_button(ui, R(rx - bw, by, bw, bh), "Replace", 2, 1)) act = 1;
		if (vui_button(ui, R(rx - 2 * bw - 8 * s, by, bw, bh), "Cancel", 0, 1)) cancel = 1;
	} else {
		if (vui_button(ui, R(rx - bw, by, bw, bh), "OK", 1, 1)) act = 1;
	}
	if (act) modal_default();
	else if (cancel) modal_cancel();
}
