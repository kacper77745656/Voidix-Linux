/* Snipping (milestone 9b): pictures of the screen. One of Voidix's own apps, so it is trusted and runs as root (it saves into
 * the Gallery folder). The compositor is the only program that can capture the screen (maintainer, 2026-10-17), so this app asks it
 * over the private protocol voidix-capture-v1 (only this app may):
 *   - Windows + Shift + S: the compositor takes a picture the moment the keys are pressed, starts this app (or tells it, if it
 *     runs), and the app shows that frozen picture dimmed on a fullscreen window; drag a box (Esc cancels) and the part inside
 *     is saved as a PNG and copied to the clipboard, and the box flashes.
 *   - The window (from the home menu): Area (the same, with the picture taken now) or Full screen, with an optional delay of
 *     3, 5 or 10 seconds. The window itself is never in the picture.
 * Pictures go to ~/Gallery/Pictures/Screenshots as "Screenshot 1.png", "Screenshot 2.png", ... (the next number after the
 * highest there). Nothing is kept in the app: the PNG goes to the clipboard through the compositor, so the app can quit.
 *
 *   vsnip [--secs N]       (for tests: VSNIP_HOME, VSNIP_DEBUG)
 */
#define _GNU_SOURCE
#include "vui.h"
#include "voidix-capture-v1-client-protocol.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>
#include "vk_z.h"

enum { K_FULL, K_AREA };                      /* what a picture is for */
enum { M_MENU, M_WAIT, M_ASK, M_AREA };       /* the window: the buttons; counting down; waiting for the picture; choosing an area */

static struct vwin *win;
static struct vui ui;
static int dbg;
static long long quit_at;
static char *home = vk_nothing;             /* (a vk_set text of the size it needs, 2026-12-06) */

static struct wl_display *dpy;
static struct voidix_capture *cap;
static int started_area;                      /* the compositor said "area" at the start (Windows + Shift + S) */
static int key_only;                          /* started by the keys with no window of its own: quit after the snip */
static int mode = M_MENU;
static int pending_kind;                      /* K_*: what the picture being waited for is for */
static int delay_secs;
static long long fire_at;
static char status[300];
static int status_err;

/* the picture */
static struct {
	const uint32_t *px;                       /* mapped from the compositor's memory file: B, G, R, X */
	size_t map_size;
	int w, h, scale;
	int stride;                               /* in pixels */
} pic;
static uint32_t *view_base;                   /* the picture at the window's size (the picture itself if it is the same) */
static int view_w, view_h, view_owned;

/* the selection (window pixels) */
static int sel_a_x, sel_a_y, sel_b_x, sel_b_y, dragging, have_sel, ptr_x = -1, ptr_y = -1;

static void say(int err, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(int err, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(status, sizeof status, fmt, ap);
	va_end(ap);
	status_err = err;
	if (dbg) fprintf(stderr, "vsnip: %s\n", status);
}

static void rearm(void);
static void request_picture(int kind, int frozen);
static void finish_area(int saved);

/* ---- the picture ------------------------------------------------------------------------------------------------------- */

static void drop_views(void)
{
	if (view_owned) free(view_base);
	view_base = NULL;
	view_w = view_h = view_owned = 0;
}

static void drop_picture(void)
{
	drop_views();
	if (pic.px) munmap((void *)pic.px, pic.map_size);
	memset(&pic, 0, sizeof pic);
}

/* The picture at the size of the window, built when the window's size is known. */
static int ensure_views(int W, int H)
{
	if (view_base && view_w == W && view_h == H) return 0;
	drop_views();
	if (!pic.px || W < 1 || H < 1) return -1;
	size_t n = (size_t)W * (size_t)H;
	if (pic.w == W && pic.h == H && pic.stride == W) {
		view_base = (uint32_t *)pic.px;
		view_owned = 0;
	} else {
		view_base = malloc(n * 4);
		if (!view_base) return -1;
		view_owned = 1;
		int *xs = malloc((size_t)W * sizeof *xs);
		if (!xs) { free(view_base); view_base = NULL; view_owned = 0; return -1; }
		for (int x = 0; x < W; x++) xs[x] = (int)((long long)x * pic.w / W);
		for (int y = 0; y < H; y++) {
			const uint32_t *src = pic.px + (size_t)((long long)y * pic.h / H) * (size_t)pic.stride;
			uint32_t *dst = view_base + (size_t)y * W;
			for (int x = 0; x < W; x++) dst[x] = src[xs[x]];
		}
		free(xs);
	}
	view_w = W; view_h = H;
	return 0;
}

/* ---- saving ------------------------------------------------------------------------------------------------------------ */

static void put32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

static size_t chunk(unsigned char *out, const char type[4], const unsigned char *data, size_t n)
{
	put32(out, (uint32_t)n);
	memcpy(out + 4, type, 4);
	if (n) memcpy(out + 8, data, n);
	put32(out + 8 + n, vk_crc32(0, out + 4, n + 4));
	return n + 12;
}

/* A PNG (RGB, 8 bits) of the part x, y, w, h of the picture. malloc'd, *size bytes; NULL if it fails. */
static unsigned char *make_png(int x0, int y0, int w, int h, size_t *size)
{
	size_t row = (size_t)w * 3;
	size_t rawn = (row + 1) * (size_t)h;
	unsigned char *raw = malloc(rawn);
	unsigned char *cur = malloc(row), *prev = calloc(1, row), *fs = malloc(row), *fu = malloc(row);
	if (!raw || !cur || !prev || !fs || !fu) { free(raw); free(cur); free(prev); free(fs); free(fu); return NULL; }
	for (int y = 0; y < h; y++) {
		const uint32_t *src = pic.px + (size_t)(y0 + y) * (size_t)pic.stride + (size_t)x0;
		for (int x = 0; x < w; x++) {
			uint32_t p = src[x];
			cur[3 * x] = (unsigned char)(p >> 16); cur[3 * x + 1] = (unsigned char)(p >> 8); cur[3 * x + 2] = (unsigned char)p;
		}
		long s0 = 0, s1 = 0, s2 = 0;
		for (size_t i = 0; i < row; i++) {
			int a = i >= 3 ? cur[i - 3] : 0;
			fs[i] = (unsigned char)(cur[i] - a);
			fu[i] = (unsigned char)(cur[i] - prev[i]);
			s0 += abs((int8_t)cur[i]); s1 += abs((int8_t)fs[i]); s2 += abs((int8_t)fu[i]);
		}
		unsigned char *o = raw + (size_t)y * (row + 1);
		if (s0 <= s1 && s0 <= s2) { o[0] = 0; memcpy(o + 1, cur, row); }
		else if (s1 <= s2) { o[0] = 1; memcpy(o + 1, fs, row); }
		else { o[0] = 2; memcpy(o + 1, fu, row); }
		memcpy(prev, cur, row);
	}
	free(cur); free(prev); free(fs); free(fu);
	size_t zn;
	unsigned char *z = vk_deflate(raw, rawn, &zn, 1);
	free(raw);
	if (!z) return NULL;
	unsigned char *png = malloc(8 + 25 + 12 + zn + 12);
	if (!png) { free(z); return NULL; }
	memcpy(png, "\x89PNG\r\n\x1a\n", 8);
	size_t n = 8;
	unsigned char ihdr[13];
	put32(ihdr, (uint32_t)w); put32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
	n += chunk(png + n, "IHDR", ihdr, 13);
	n += chunk(png + n, "IDAT", z, zn);
	n += chunk(png + n, "IEND", NULL, 0);
	free(z);
	*size = n;
	return png;
}

static int mkdirs(const char *path)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *c = p + 1; *c; c++) {
		if (*c != '/') continue;
		*c = 0;
		if (mkdir(p, 0755) && errno != EEXIST) return -1;
		*c = '/';
	}
	return mkdir(p, 0755) && errno != EEXIST ? -1 : 0;
}

/* Write the PNG as the next "Screenshot N.png" in the Screenshots folder. Returns 0 and the file's name, or -1 (errno). */
static int write_screenshot(const unsigned char *png, size_t n, char *name, size_t namelen)
{
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%.3900s/Gallery/Pictures/Screenshots", home);
	if (mkdirs(dir)) return -1;
	int max = 0;
	DIR *d = opendir(dir);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			int num = 0, used = 0;
			if (sscanf(e->d_name, "Screenshot %d.png%n", &num, &used) == 1 && used && !e->d_name[used] && num > max && num < 100000000) max = num;
		}
		closedir(d);
	}
	for (int num = max + 1; num < max + 1000; num++) {
		char path[PATH_MAX];
		snprintf(name, namelen, "Screenshot %d.png", num);
		snprintf(path, sizeof path, "%.4000s/%.60s", dir, name);
		int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd < 0) { if (errno == EEXIST) continue; return -1; }
		size_t off = 0;
		while (off < n) {
			ssize_t r = write(fd, png + off, n - off);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) { int e = errno ? errno : EIO; close(fd); unlink(path); errno = e; return -1; }
			off += (size_t)r;
		}
		if (fsync(fd) && errno != EINVAL) { int e = errno; close(fd); unlink(path); errno = e; return -1; }
		close(fd);
		return 0;
	}
	errno = EEXIST;
	return -1;
}

static void to_clipboard(const unsigned char *png, size_t n)
{
	int fd = memfd_create("vsnip-png", MFD_CLOEXEC);
	if (fd < 0) return;
	size_t off = 0;
	while (off < n) {
		ssize_t r = write(fd, png + off, n - off);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) { close(fd); return; }
		off += (size_t)r;
	}
	voidix_capture_set_clipboard(cap, fd, (uint32_t)n);
	wl_display_flush(dpy);
	close(fd);                                            /* the request carries its own copy of the descriptor */
}

/* Save and copy the part of the picture x, y, w, h (picture pixels) and flash it. Returns 0 on success. */
static int take(int x, int y, int w, int h)
{
	if (!pic.px || w < 1 || h < 1 || x < 0 || y < 0 || x + w > pic.w || y + h > pic.h) { say(1, "That area is not on the screen."); return -1; }
	size_t n = 0;
	unsigned char *png = make_png(x, y, w, h, &n);
	if (!png) { say(1, "Could not make the picture (out of memory)."); return -1; }
	char name[64];
	if (write_screenshot(png, n, name, sizeof name)) {
		say(1, "Could not save the picture: %s.", strerror(errno));
		free(png);
		return -1;
	}
	if (n <= (64u << 20)) to_clipboard(png, n);
	int sc = pic.scale > 0 ? pic.scale : 1;
	voidix_capture_flash(cap, x / sc, y / sc, (w + sc - 1) / sc + 1, (h + sc - 1) / sc + 1);
	wl_display_flush(dpy);
	free(png);
	say(0, "Saved \"%s\" in Screenshots, and copied it.", name);
	return 0;
}

/* ---- pictures from the compositor ---------------------------------------------------------------------------------------- */

static void frame_ready(void *data, struct voidix_capture_frame *f, int32_t fd, uint32_t w, uint32_t h, uint32_t stride, uint32_t scale)
{
	int kind = (int)(intptr_t)data;
	voidix_capture_frame_destroy(f);
	struct stat st;
	size_t size = (size_t)stride * h;
	if (w < 1 || h < 1 || w > 16384 || h > 16384 || stride < w * 4 || stride % 4 || fstat(fd, &st) || (size_t)st.st_size < size) {
		close(fd);
		say(1, "The compositor sent a damaged picture.");
		if (mode == M_ASK) mode = M_MENU;
		if (key_only) vwin_quit(win);
		return;
	}
	void *m = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) { say(1, "Could not read the picture."); if (mode == M_ASK) mode = M_MENU; return; }
	drop_picture();
	pic.px = m; pic.map_size = size; pic.w = (int)w; pic.h = (int)h; pic.scale = (int)(scale ? scale : 1); pic.stride = (int)(stride / 4);
	if (dbg) fprintf(stderr, "vsnip: picture %ux%u scale %u (for %s)\n", w, h, scale, kind == K_AREA ? "an area" : "the whole screen");
	if (!win) return;                                      /* before the window exists (the start by the keys): the window shows it */
	if (kind == K_FULL) {
		take(0, 0, pic.w, pic.h);
		drop_picture();
		mode = M_MENU;
		if (key_only) vwin_quit(win);
	} else {
		mode = M_AREA;
		have_sel = dragging = 0;
		vwin_set_fullscreen(win, 1);
	}
	vwin_redraw(win);
}

static void frame_failed(void *data, struct voidix_capture_frame *f, const char *reason)
{
	(void)data;
	voidix_capture_frame_destroy(f);
	say(1, "No picture: %s.", reason);
	if (mode == M_ASK) mode = M_MENU;
	if (win) { if (key_only) vwin_quit(win); vwin_redraw(win); }
}

static const struct voidix_capture_frame_listener frame_listener = { frame_ready, frame_failed };

static void request_picture(int kind, int frozen)
{
	struct voidix_capture_frame *f = frozen ? voidix_capture_frozen(cap) : voidix_capture_screen(cap);
	voidix_capture_frame_add_listener(f, &frame_listener, (void *)(intptr_t)kind);
	pending_kind = kind;
	wl_display_flush(dpy);
}

static void on_start(void *data, struct voidix_capture *c, uint32_t m)
{
	(void)data; (void)c;
	if (dbg) fprintf(stderr, "vsnip: start %u\n", m);
	if (m != VOIDIX_CAPTURE_MODE_AREA) return;
	if (!win) { started_area = 1; return; }                /* during the start-up: prepare() takes it from here */
	if (mode == M_AREA || mode == M_ASK) return;           /* already choosing */
	mode = M_ASK;
	request_picture(K_AREA, 1);                            /* the picture taken when the keys went down */
}

static const struct voidix_capture_listener cap_listener = { on_start };

static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
	(void)data; (void)version;
	if (!strcmp(iface, "voidix_capture") && !cap) {
		cap = wl_registry_bind(reg, name, &voidix_capture_interface, 1);
		voidix_capture_add_listener(cap, &cap_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* Called by vwin_create after the compositor is reached, before the window is made: bind the capture protocol, hear why we were
   started, and (by the keys) get the frozen picture before anything is shown. Non-zero: the window starts fullscreen. */
static int prepare(struct wl_display *d, void *ud)
{
	(void)ud;
	dpy = d;
	struct wl_registry *reg = wl_display_get_registry(d);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(d);
	if (!cap) { fprintf(stderr, "vsnip: the compositor has no screen pictures for this app\n"); return 0; }
	wl_display_roundtrip(d);                               /* the start event */
	if (!started_area) return 0;
	request_picture(K_AREA, 1);
	wl_display_roundtrip(d);                               /* the picture (or "failed") */
	if (!pic.px) { started_area = 0; return 0; }
	key_only = 1;
	mode = M_AREA;
	return 1;
}

/* ---- drawing ------------------------------------------------------------------------------------------------------------- */

static int S_(int n) { return n * win->scale; }
static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

static void fill(struct vk_canvas *c, int x, int y, int w, int h, uint32_t col)
{
	if (x < 0) { w += x; x = 0; }
	int top = vk_top(c), bottom = vk_bottom(c);
	if (y < top) { h -= top - y; y = top; }
	if (x + w > c->w) w = c->w - x;
	if (y + h > bottom) h = bottom - y;
	for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) vk_row(c, y + j)[x + i] = col;
}

static void sel_rect(int *x, int *y, int *w, int *h)
{
	int x0 = sel_a_x < sel_b_x ? sel_a_x : sel_b_x, x1 = sel_a_x < sel_b_x ? sel_b_x : sel_a_x;
	int y0 = sel_a_y < sel_b_y ? sel_a_y : sel_b_y, y1 = sel_a_y < sel_b_y ? sel_b_y : sel_a_y;
	*x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}

static void pill(struct vk_canvas *c, int cx, int top, const char *text, int px)
{
	int tw = vk_text_width(win->font, VK_REGULAR, px, text);
	int pad = S_(10), h = px + S_(12);
	vk_rrect(c, (float)(cx - tw / 2 - pad), (float)top, (float)(tw + 2 * pad), (float)h, (float)h / 2, C_TILE);
	vk_text(c, win->font, VK_REGULAR, px, cx - tw / 2, top, h, text, C_TEXT, tw + 4);
}

static inline uint32_t dim_pixel(uint32_t p)
{
	return 0xff000000u | ((p >> 1) & 0x007f7f7fu) | ((p >> 3) & 0x001f1f1fu);
}

static void draw_area(struct vk_canvas *c)
{
	int W = c->w, H = c->h;
	if (ensure_views(W, H)) { for (int i = 0; i < W * H; i++) c->pix[i] = 0xff000000u; return; }
	int top = vk_top(c), bottom = vk_bottom(c);
	int sx, sy, sw, sh;
	sel_rect(&sx, &sy, &sw, &sh);
	/* Dim just the damaged rows directly into the Wayland buffer. Each
	   pixel is written once, with no second screen-sized picture. */
	for (int y = top; y < bottom; y++) {
		const uint32_t *src = view_base + (size_t)y * W;
		uint32_t *dst = vk_row(c, y);
		int inside = have_sel && y >= sy && y < sy + sh && sw > 0;
		int a = inside ? (sx < 0 ? 0 : sx > W ? W : sx) : 0;
		int b = inside ? (sx + sw > W ? W : sx + sw < a ? a : sx + sw) : 0;
		for (int x = 0; x < a; x++) dst[x] = dim_pixel(src[x]);
		for (int x = a; x < b; x++) dst[x] = src[x] | 0xff000000u;
		for (int x = b; x < W; x++) dst[x] = dim_pixel(src[x]);
	}
	if (have_sel && sw > 0 && sh > 0) {
		int t = S_(1);
		fill(c, sx - t, sy - t, sw + 2 * t, t, C_TEXT);           /* the frame, just outside the picture */
		fill(c, sx - t, sy + sh, sw + 2 * t, t, C_TEXT);
		fill(c, sx - t, sy, t, sh, C_TEXT);
		fill(c, sx + sw, sy, t, sh, C_TEXT);
		int pw = (int)((long long)sw * pic.w / W), ph = (int)((long long)sh * pic.h / H);
		char label[40];
		snprintf(label, sizeof label, "%d \xc3\x97 %d", pw, ph);
		int px = S_(12), tw = vk_text_width(win->font, VK_SEMIBOLD, px, label), lh = px + S_(10), lw = tw + S_(16);
		int lx = sx + sw - lw, ly = sy + sh + S_(8);
		if (ly + lh > H) ly = sy + sh - lh - S_(8);
		if (ly < 0) ly = 0;
		if (lx < 0) lx = 0;
		if (lx + lw > W) lx = W - lw;
		vk_rrect(c, (float)lx, (float)ly, (float)lw, (float)lh, (float)S_(6), C_TILE);
		vk_text(c, win->font, VK_SEMIBOLD, px, lx + S_(8), ly, lh, label, C_TEXT, tw + 4);
	} else {
		if (ptr_x >= 0 && ptr_y >= 0) {                                      /* hairlines through the pointer */
			uint32_t line = VK_RGBA(LOOK_TEXT, 0x90);
			for (int x = 0; x < W; x++) c->pix[(size_t)ptr_y * W + x] = vk_blend(c->pix[(size_t)ptr_y * W + x], line, 255);
			for (int y = 0; y < H; y++) c->pix[(size_t)y * W + ptr_x] = vk_blend(c->pix[(size_t)y * W + ptr_x], line, 255);
		}
		pill(c, W / 2, S_(28), "Drag to choose an area   \xc2\xb7   Esc to cancel", S_(14));
	}
}

static void tile(struct vui_rect r, int icon, const char *title, const char *sub, int *clicked)
{
	vk_rrect(ui.cv, r.x, r.y, r.w, r.h, S_(LOOK_INSET), C_PANEL);
	if (vui_row(&ui, r, 0, (float)S_(LOOK_INSET))) *clicked = 1;
	vk_rrect_border(ui.cv, (float)r.x, (float)r.y, (float)r.w, (float)r.h, (float)S_(LOOK_INSET), 1, VK_RGBA(0x000000, 0), C_BORDER);
	vk_icon(ui.cv, icon, r.x + S_(18), r.y + S_(18), S_(28), C_LIGHT);
	vui_text(&ui, r.x + S_(18), r.y + S_(52), S_(20), title, S_(15), C_TEXT, VK_SEMIBOLD, r.w - S_(36));
	vui_text(&ui, r.x + S_(18), r.y + S_(72), S_(18), sub, S_(12), C_TEXT2, VK_REGULAR, r.w - S_(36));
}

static void draw_menu(struct vk_canvas *c)
{
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	int M = S_(LOOK_GROUP), W = c->w - 2 * M;
	if (W > S_(LOOK_WIDTH(340))) { W = S_(LOOK_WIDTH(340)); M = (c->w - W) / 2; }
	/* the window buttons on the title's line, its free part moves the window (the look redesign, 2026-12-15) */
	vk_rrect(c,0,0,c->w,S_(LOOK_TOP),0,C_PANEL);
	vui_top_row(&ui, R(0, 0, c->w, S_(LOOK_TOP)));
	vui_text(&ui, S_(LOOK_DOTS_W), S_(9), S_(30), "Snipping", S_(15), C_TEXT, VK_SEMIBOLD, c->w - S_(LOOK_DOTS_W) - S_(LOOK_GROUP));
	vui_text(&ui, M, S_(58), S_(26), "Capture screen", S_(18), C_TEXT, VK_SEMIBOLD, W);
	vui_text(&ui, M, S_(85), S_(20), "Area shortcut    Windows + Shift + S", S_(13), C_TEXT2, VK_REGULAR, W);
	if (mode == M_WAIT || mode == M_ASK) {
		long long left = fire_at - vwin_now_ms();
		char msg[80];
		if (mode == M_WAIT) snprintf(msg, sizeof msg, "Taking the picture in %d\xe2\x80\xa6", (int)((left + 999) / 1000 < 0 ? 0 : (left + 999) / 1000));
		else snprintf(msg, sizeof msg, "Taking the picture\xe2\x80\xa6");
		vui_text(&ui, M, S_(130), S_(40), msg, S_(22), C_TEXT, VK_SEMIBOLD, W);
		if (mode == M_WAIT && vui_button(&ui, R(M, S_(186), S_(110), S_(34)), "Cancel", 0, 1)) { mode = M_MENU; vwin_wake_at(win, 0); }
	} else {
		int gap = S_(LOOK_INSET), tw = (W - gap) / 2, th = S_(104), ty = S_(112);
		int go_area = 0, go_full = 0;
		tile(R(M, ty, tw, th), VK_ICON_SNIP, "Area", "Drag to select", &go_area);
		tile(R(M + tw + gap, ty, tw, th), VK_ICON_IMAGE, "Full screen", "Capture the whole display", &go_full);
		int dy = ty + th + S_(24);
		vui_text(&ui, M, dy, S_(34), "Delay", S_(13), C_TEXT2, VK_REGULAR, S_(60));
		static const int delays[] = { 0, 3, 5, 10 };
		static const char *const labels[] = { "None", "3 s", "5 s", "10 s" };
		int sel = 0;
		while (sel < 3 && delays[sel] != delay_secs) sel++;
		int picked = vui_choice(&ui, R(M + S_(64), dy, W - S_(64), S_(34)), labels, 4, sel, 1);
		if (picked >= 0) delay_secs = delays[picked];
		if (go_area || go_full) {
			status[0] = 0;
			pending_kind = go_area ? K_AREA : K_FULL;
			if (delay_secs > 0) { mode = M_WAIT; fire_at = vwin_now_ms() + delay_secs * 1000LL; }
			else { mode = M_ASK; fire_at = 0; request_picture(pending_kind, 0); }
		}
	}
	if (!status[0] && mode == M_MENU && c->h >= S_(336))
		vui_text(&ui,M,S_(286),S_(22),"Copied to clipboard and saved in Screenshots",S_(13),C_TEXT2,VK_REGULAR,W);
	if (status[0]) vui_text(&ui, M, c->h - S_(46), S_(26), status, S_(13), status_err ? C_DANGER : C_TEXT2, VK_REGULAR, W);
	vui_end(&ui);
}

static int area_ready(void) { return mode == M_AREA && pic.px && win->w >= pic.w * 9 / 10 && win->h >= pic.h * 9 / 10; }

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	if (dbg) fprintf(stderr, "vsnip: draw %dx%d scale %d mode %d ready %d\n", c->w, c->h, win->scale, mode, area_ready());
	if (area_ready()) draw_area(c);
	else draw_menu(c);
	rearm();
}

static void rearm(void)
{
	long long next = 0;
	if (mode == M_WAIT) {
		long long left = fire_at - vwin_now_ms();
		next = vwin_now_ms() + (left > 250 ? 250 : left > 0 ? left : 1);
	}
	if (quit_at && (!next || quit_at < next)) next = quit_at;
	vwin_wake_at(win, next);
}

static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(win); return; }
	if (mode == M_WAIT) {
		if (now >= fire_at) { mode = M_ASK; request_picture(pending_kind, 0); }
		vwin_redraw(win);
	}
	rearm();
}

/* ---- the area ------------------------------------------------------------------------------------------------------------ */

/* The snip is over (saved, or given up): back to the window, or quit if the keys started the app. */
static void finish_area(int saved)
{
	(void)saved;
	have_sel = dragging = 0;
	drop_picture();
	mode = M_MENU;
	if (key_only) { vwin_quit(win); return; }
	vwin_set_fullscreen(win, 0);
	vwin_redraw(win);
}

static void commit_area(void)
{
	int x, y, w, h;
	sel_rect(&x, &y, &w, &h);
	if (w < S_(4) || h < S_(4)) { have_sel = dragging = 0; vwin_redraw(win); return; }       /* a click, not a box */
	int W = view_w ? view_w : win->w, H = view_h ? view_h : win->h;
	int px = (int)((long long)x * pic.w / W), py = (int)((long long)y * pic.h / H);
	int pw = (int)(((long long)(x + w) * pic.w + W - 1) / W) - px, ph = (int)(((long long)(y + h) * pic.h + H - 1) / H) - py;
	if (px + pw > pic.w) pw = pic.w - px;
	if (py + ph > pic.h) ph = pic.h - py;
	int ok = take(px, py, pw, ph) == 0;
	finish_area(ok);
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	if (dbg && what != VW_PTR_MOVE) fprintf(stderr, "vsnip: pointer %d at %d,%d button %d (mode %d ready %d)\n", what, x, y, button, mode, area_ready());
	if (area_ready()) {
		if (x < 0) x = 0;
		if (y < 0) y = 0;
		if (x > win->w) x = win->w;
		if (y > win->h) y = win->h;
		if (what == VW_PTR_LEAVE) { ptr_x = ptr_y = -1; vwin_redraw(win); return; }
		ptr_x = x < win->w ? x : win->w - 1;
		ptr_y = y < win->h ? y : win->h - 1;
		if (what == VW_PTR_DOWN && button == BTN_LEFT) { sel_a_x = sel_b_x = x; sel_a_y = sel_b_y = y; dragging = 1; have_sel = 1; }
		else if (what == VW_PTR_MOVE && dragging) {
			int full = x == sel_a_x || y == sel_a_y ||
			           sel_b_x == sel_a_x || sel_b_y == sel_a_y;
			int low = sel_a_y < sel_b_y ? sel_a_y : sel_b_y;
			int high = sel_a_y > sel_b_y ? sel_a_y : sel_b_y;
			if (y < low) low = y;
			if (y > high) high = y;
			sel_b_x = x; sel_b_y = y;
			/* Include the selection frame and its size label on either side. */
			if (full) vwin_redraw(win);
			else vwin_redraw_rows(win, low - S_(48), high + S_(48));
			return;
		}
		else if (what == VW_PTR_UP && button == BTN_LEFT && dragging) { sel_b_x = x; sel_b_y = y; dragging = 0; commit_area(); return; }
		vwin_redraw(win);
		return;
	}
	if (mode == M_AREA) return;                                  /* waiting for the window to become fullscreen */
	vui_pointer(&ui, what, x, y, button);
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w; (void)ch; (void)mods;
	if (mode == M_MENU && ((mods & VW_CTRL && code == KEY_W) || code == KEY_ESC)) { vwin_quit(w); return; }
	if (mode == M_AREA || mode == M_ASK || mode == M_WAIT) {
		if (code == KEY_ESC) {
			if (mode == M_AREA) finish_area(0);
			else if (mode == M_WAIT) { mode = M_MENU; vwin_wake_at(win, 0); vwin_redraw(win); }
		}
		return;
	}
	vui_key(&ui, code, ch, mods);
}

static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; (void)dy; }
/* Called from inside vwin_create (first configure), when the global `win` is not set yet: use the argument. */
static void on_resized(struct vwin *w) { vwin_redraw(w); }
static int on_close(struct vwin *w) { (void)w; return 1; }

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .close = on_close };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	dbg = getenv("VSNIP_DEBUG") != NULL;
	const char *h = getenv("VSNIP_HOME");
	if (!h || !*h) h = getenv("HOME");
	if (!h || !*h) { struct passwd *pw = getpwuid(getuid()); h = pw ? pw->pw_dir : "/root"; }
	char *rh = realpath(h, NULL);
	if (rh) home = rh;
	else vk_set(&home, "%s", h);
	int secs = 0;
	for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
	vwin_set_prepare(prepare, NULL);
	win = vwin_create("Snipping", "snipping", LOOK_WIDTH(340), 340, 380, 320, &ops, NULL);
	if (!win) return 1;
	if (dbg) fprintf(stderr, "vsnip: window made, %dx%d scale %d, mode %d\n", win->w, win->h, win->scale, mode);
	if (!cap) { fprintf(stderr, "vsnip: not allowed to take pictures of the screen\n"); vwin_destroy(win); return 1; }
	vui_init(&ui, win);
	if (secs) quit_at = vwin_now_ms() + secs * 1000L;
	vwin_redraw(win);
	rearm();
	vwin_run(win);
	int err = wl_display_get_error(dpy);
	if (err && dbg) fprintf(stderr, "vsnip: the connection ended with error %d\n", err);
	drop_picture();
	vwin_destroy(win);
	return 0;
}
