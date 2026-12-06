/* wltest: a small Wayland client for testing vcomp's server (milestone 7,
   steps 4 and 5). It makes a window with a known picture, reports everything
   the server sends it on stdout (lines the bench reads), and has a few keys
   that exercise the clipboard, popups, maximising, minimising and moving.
   Written with the plain libwayland client library and our xdg-shell and
   xdg-decoration files, like any real app.

     wltest win NAME W H COLOR [options]   window of logical size W x H, filled with COLOR (rrggbb)
        --secs N      stop after N seconds (default 40)
        --anim        move a small box with frame callbacks, 60 frames, then print ANIM
        --anim-on     move it back and forth for as long as frame callbacks come; print FRAMES N every 10 frames
        --scale1      draw at buffer scale 1 (an app that knows nothing about scale)
        --snoop SEC   keep every clipboard offer, try to read the last one after SEC seconds
        --title TEXT  window title (default: NAME)
        --app-id ID   application id (default voidix.wltest)
        --min W H     smallest size the app can work at (xdg_toplevel.set_min_size)
        --max W H     largest size (xdg_toplevel.set_max_size)
        --csd         ask for client-side decorations (the server answers server-side anyway)
        --nodeco      do not use the decoration protocol at all
        --argb        the picture in ARGB8888 (alpha 255 everywhere), like a browser's
        --opaque WHAT set_opaque_region with each picture: all (the whole window), left (its left half) or none (an empty region)
        --no-pong SEC do not answer the compositor's pings for SEC seconds (then answer the last one)
        --no-close    do not close when asked to (as a stuck app: the compositor ends it after 5 s)
     wltest abuse CASE                     do something a good app would not; expect to be thrown out
   Keys in the window: Q quit, C copy "voidix-clipboard-test", V print the clipboard,
   P open a popup, M maximise or restore, F full screen or back, N minimise,
   D start a move and R a resize (from the bottom right corner) while a button is held. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"

static const char CLIP_TEXT[] = "voidix-clipboard-test";

struct app {
	const char *name;
	struct wl_display *dpy;
	struct wl_registry *reg;
	struct wl_compositor *comp;
	struct wl_subcompositor *subc;
	struct wl_shm *shm;
	struct xdg_wm_base *wm;
	struct wl_seat *seat;
	struct wl_output *out;
	struct wl_data_device_manager *ddm;
	struct zxdg_decoration_manager_v1 *dm;
	struct zxdg_toplevel_decoration_v1 *deco;
	const char *title, *app_id;
	int min_w, min_h, max_w, max_h, want_csd, no_deco, fullscreen;
	int argb;
	const char *opaque;
	struct wl_surface *surf;
	struct xdg_surface *xs;
	struct xdg_toplevel *top;
	struct wl_pointer *ptr;
	struct wl_keyboard *kb;
	struct wl_data_device *dd;
	struct wl_data_source *src;
	struct wl_data_offer *offer;       /* current clipboard offer */
	struct wl_data_offer *kept;        /* the last offer seen, kept on purpose by --snoop */
	int kept_has_text;
	uint32_t color;
	int lw, lh;                        /* logical size drawn */
	int scale;
	int configured, mapped, quit, maximized, snoop_after;
	long mute_until_ms;           /* --no-pong: do not answer pings until then */
	int no_close;                 /* --no-close: a close request is ignored */
	uint32_t held_serial;
	int held;                     /* a ping is waiting for an answer */
	uint32_t last_serial;              /* newest input serial */
	struct wl_buffer *buf;
	void *map; size_t map_size; int buf_w, buf_h;
	int released;
	int anim, anim_frames, anim_x, anim_on;
	struct timespec anim_t0;
	struct wl_callback *frame_cb;
	/* popup */
	struct wl_surface *psurf; struct xdg_surface *pxs; struct xdg_popup *popup; int popup_open;
};

static long ms_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

#define LOG(a, ...) do { printf("CLIENT %s: ", (a)->name); printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

/* ---- pictures ---------------------------------------------------------------------------- */

static struct wl_buffer *make_buffer(struct app *a, int w, int h, uint32_t fmt, void **map_out, size_t *size_out)
{
	size_t size = (size_t)w * h * 4;
	int fd = memfd_create("wltest", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size)) { perror("memfd"); exit(2); }
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { perror("mmap"); exit(2); }
	struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, size);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, fmt);
	wl_shm_pool_destroy(pool);
	close(fd);
	*map_out = map;
	*size_out = size;
	return b;
}

static void buffer_release(void *data, struct wl_buffer *b) { struct app *a = data; (void)b; a->released = 1; }
static const struct wl_buffer_listener buffer_listener = { buffer_release };

/* The window picture: COLOR everywhere, a white 20 x 20 marker at the top left and a yellow
   one at the bottom right (logical pixels). The bench draws the same picture to compare. */
static void paint_window(struct app *a)
{
	int s = a->scale, w = a->lw * s, h = a->lh * s;
	if (!a->buf || a->buf_w != w || a->buf_h != h) {
		if (a->buf) { wl_buffer_destroy(a->buf); munmap(a->map, a->map_size); }
		a->buf = make_buffer(a, w, h, a->argb ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888, &a->map, &a->map_size);
		wl_buffer_add_listener(a->buf, &buffer_listener, a);
		a->buf_w = w; a->buf_h = h;
	}
	uint32_t *p = a->map;
	for (int i = 0; i < w * h; i++) p[i] = a->color;
	for (int y = 0; y < 20 * s && y < h; y++)
		for (int x = 0; x < 20 * s && x < w; x++) p[y * w + x] = 0xffffff;
	for (int y = h - 20 * s; y < h; y++)
		for (int x = w - 20 * s; x < w; x++) if (x >= 0 && y >= 0) p[y * w + x] = 0xffff00;
	if (a->argb) for (int i = 0; i < w * h; i++) p[i] |= 0xff000000u;
	if (a->opaque) {
		struct wl_region *r = wl_compositor_create_region(a->comp);
		if (!strcmp(a->opaque, "all")) wl_region_add(r, 0, 0, a->lw, a->lh);
		else if (!strcmp(a->opaque, "left")) wl_region_add(r, 0, 0, a->lw / 2, a->lh);
		wl_surface_set_opaque_region(a->surf, r);
		wl_region_destroy(r);
	}
}

static void box_rect(struct app *a, int x, int *bx, int *by)   /* the moving box, buffer pixels */
{
	*bx = x * a->scale;
	*by = (a->lh / 2 - 8) * a->scale;
}

static void draw_box(struct app *a, int x, uint32_t color)
{
	int bx, by, s = a->scale, w = a->buf_w;
	box_rect(a, x, &bx, &by);
	uint32_t *p = a->map;
	for (int y = 0; y < 16 * s; y++)
		for (int xx = 0; xx < 16 * s; xx++) p[(by + y) * w + bx + xx] = color;
}

static void commit_full(struct app *a)
{
	paint_window(a);
	wl_surface_set_buffer_scale(a->surf, a->scale);
	wl_surface_attach(a->surf, a->buf, 0, 0);
	wl_surface_damage_buffer(a->surf, 0, 0, a->buf_w, a->buf_h);
	a->released = 0;
	wl_surface_commit(a->surf);
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time);
static const struct wl_callback_listener frame_listener = { frame_done };

static void request_frame(struct app *a)
{
	a->frame_cb = wl_surface_frame(a->surf);
	wl_callback_add_listener(a->frame_cb, &frame_listener, a);
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t time)
{
	struct app *a = data;
	(void)time;
	wl_callback_destroy(cb);
	a->frame_cb = NULL;
	if (!a->anim || !a->mapped) return;
	if (a->anim_frames == 0) clock_gettime(CLOCK_MONOTONIC, &a->anim_t0);
	if (a->anim_on && a->anim_frames % 10 == 0 && a->anim_frames) LOG(a, "FRAMES %d", a->anim_frames);
	if (a->anim_frames >= 60 && !a->anim_on) {
		struct timespec t1;
		clock_gettime(CLOCK_MONOTONIC, &t1);
		long ms = (t1.tv_sec - a->anim_t0.tv_sec) * 1000 + (t1.tv_nsec - a->anim_t0.tv_nsec) / 1000000;
		LOG(a, "ANIM frames=%d ms=%ld last_x=%d", a->anim_frames, ms, a->anim_x);
		a->anim = 0;
		return;
	}
	/* erase the box at its old place, draw it at the new one, tell the server only those two places */
	int ox, oy;
	box_rect(a, a->anim_x, &ox, &oy);
	if (a->anim_frames) draw_box(a, a->anim_x, a->color);
	a->anim_x = 40 + (a->anim_on ? a->anim_frames % 100 : a->anim_frames) * 4;
	if (a->anim_x + 16 > a->lw - 20) a->anim_x = a->lw - 36;
	draw_box(a, a->anim_x, 0x3050ff);
	int nx, ny;
	box_rect(a, a->anim_x, &nx, &ny);
	wl_surface_attach(a->surf, a->buf, 0, 0);
	if (a->anim_frames) wl_surface_damage_buffer(a->surf, ox, oy, 16 * a->scale, 16 * a->scale);
	wl_surface_damage_buffer(a->surf, nx, ny, 16 * a->scale, 16 * a->scale);
	request_frame(a);
	wl_surface_commit(a->surf);
	a->anim_frames++;
}

/* ---- xdg-shell ------------------------------------------------------------------------------ */

/* --no-pong SEC: for the first SEC seconds the app does not answer pings (as if stuck); the last ping is answered afterwards. */
static void wm_ping(void *d, struct xdg_wm_base *wm, uint32_t serial)
{
	struct app *a = d;
	if (a->mute_until_ms && ms_now() < a->mute_until_ms) { a->held_serial = serial; a->held = 1; LOG(a, "PING held (not answering)"); return; }
	xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void xs_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
	struct app *a = data;
	xdg_surface_ack_configure(xs, serial);
	if (!a->configured) {
		a->configured = 1;
		if (a->anim) request_frame(a);      /* asked before the commit: it is answered after this picture */
		commit_full(a);
		LOG(a, "mapped-request %dx%d scale %d", a->lw, a->lh, a->scale);
		a->mapped = 1;
	} else if (a->mapped && (a->buf_w != a->lw * a->scale || a->buf_h != a->lh * a->scale)) {
		commit_full(a);
	}
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static void top_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	struct app *a = data;
	(void)t;
	char st[128] = "";
	uint32_t *s;
	wl_array_for_each(s, states) {
		const char *n = *s == XDG_TOPLEVEL_STATE_MAXIMIZED ? "maximized" : *s == XDG_TOPLEVEL_STATE_FULLSCREEN ? "fullscreen" :
			*s == XDG_TOPLEVEL_STATE_ACTIVATED ? "activated" : *s == XDG_TOPLEVEL_STATE_RESIZING ? "resizing" :
			*s == XDG_TOPLEVEL_STATE_TILED_LEFT ? "tiled_left" : *s == XDG_TOPLEVEL_STATE_TILED_RIGHT ? "tiled_right" :
			*s == XDG_TOPLEVEL_STATE_SUSPENDED ? "suspended" : "other";
		strncat(st, st[0] ? "," : "", sizeof st - strlen(st) - 1);
		strncat(st, n, sizeof st - strlen(st) - 1);
	}
	LOG(a, "configure %dx%d states=%s", w, h, st);
	if (w > 0 && h > 0) { a->lw = w; a->lh = h; }
}
static void top_close(void *data, struct xdg_toplevel *t)
{
	struct app *a = data;
	(void)t;
	LOG(a, "close requested%s", a->no_close ? " (ignored: --no-close)" : "");
	if (!a->no_close) a->quit = 1;
}
static void top_bounds(void *data, struct xdg_toplevel *t, int32_t w, int32_t h) { struct app *a = data; (void)t; LOG(a, "bounds %dx%d", w, h); }
static void top_caps(void *data, struct xdg_toplevel *t, struct wl_array *c)
{
	struct app *a = data;
	(void)t;
	LOG(a, "wm_capabilities count=%zu", c->size / sizeof(uint32_t));
}
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close, top_bounds, top_caps };

/* popup */
static void pxs_configure(void *data, struct xdg_surface *xs, uint32_t serial)
{
	struct app *a = data;
	xdg_surface_ack_configure(xs, serial);
	if (a->popup_open) return;
	int w = 120, h = 80, s = a->scale;
	void *map; size_t size;
	struct wl_buffer *b = make_buffer(a, w * s, h * s, WL_SHM_FORMAT_XRGB8888, &map, &size);
	uint32_t *p = map;
	for (int i = 0; i < w * s * h * s; i++) p[i] = 0xff8800;
	wl_surface_set_buffer_scale(a->psurf, s);
	wl_surface_attach(a->psurf, b, 0, 0);
	wl_surface_damage_buffer(a->psurf, 0, 0, w * s, h * s);
	wl_surface_commit(a->psurf);
	a->popup_open = 1;
	LOG(a, "popup committed");
}
static const struct xdg_surface_listener pxs_listener = { pxs_configure };

static void popup_configure(void *data, struct xdg_popup *p, int32_t x, int32_t y, int32_t w, int32_t h)
{
	struct app *a = data;
	(void)p;
	LOG(a, "popup configure %d,%d %dx%d", x, y, w, h);
}
static void popup_done(void *data, struct xdg_popup *p)
{
	struct app *a = data;
	LOG(a, "popup done");
	xdg_popup_destroy(p);
	xdg_surface_destroy(a->pxs);
	wl_surface_destroy(a->psurf);
	a->popup = NULL; a->pxs = NULL; a->psurf = NULL; a->popup_open = 0;
}
static void popup_repositioned(void *data, struct xdg_popup *p, uint32_t token) { (void)data; (void)p; (void)token; }
static const struct xdg_popup_listener popup_listener = { popup_configure, popup_done, popup_repositioned };

static void open_popup(struct app *a)
{
	if (a->popup) return;
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(a->wm);
	xdg_positioner_set_size(pos, 120, 80);
	xdg_positioner_set_anchor_rect(pos, 10, 10, 50, 20);
	xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_constraint_adjustment(pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);
	a->psurf = wl_compositor_create_surface(a->comp);
	a->pxs = xdg_wm_base_get_xdg_surface(a->wm, a->psurf);
	xdg_surface_add_listener(a->pxs, &pxs_listener, a);
	a->popup = xdg_surface_get_popup(a->pxs, a->xs, pos);
	xdg_popup_add_listener(a->popup, &popup_listener, a);
	xdg_popup_grab(a->popup, a->seat, a->last_serial);
	xdg_positioner_destroy(pos);
	wl_surface_commit(a->psurf);
	LOG(a, "popup requested");
}

/* ---- clipboard ------------------------------------------------------------------------------- */

static void src_target(void *d, struct wl_data_source *s, const char *m) { (void)d; (void)s; (void)m; }
static void src_send(void *data, struct wl_data_source *s, const char *mime, int32_t fd)
{
	struct app *a = data;
	(void)s;
	LOG(a, "clipboard send requested (%s)", mime);
	if (write(fd, CLIP_TEXT, sizeof CLIP_TEXT - 1) < 0) perror("write");
	close(fd);
}
static void src_cancelled(void *data, struct wl_data_source *s)
{
	struct app *a = data;
	LOG(a, "clipboard source cancelled");
	wl_data_source_destroy(s);
	if (a->src == s) a->src = NULL;
}
static void src_dnd_drop(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_dnd_finished(void *d, struct wl_data_source *s) { (void)d; (void)s; }
static void src_action(void *d, struct wl_data_source *s, uint32_t a) { (void)d; (void)s; (void)a; }
static const struct wl_data_source_listener src_listener = { src_target, src_send, src_cancelled, src_dnd_drop, src_dnd_finished, src_action };

static void offer_offer(void *data, struct wl_data_offer *o, const char *mime)
{
	struct app *a = data;
	(void)o;
	if (!strcmp(mime, "text/plain")) a->kept_has_text = 1;
}
static void offer_src_actions(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static void offer_action(void *d, struct wl_data_offer *o, uint32_t a) { (void)d; (void)o; (void)a; }
static const struct wl_data_offer_listener offer_listener = { offer_offer, offer_src_actions, offer_action };

static void dd_data_offer(void *data, struct wl_data_device *d, struct wl_data_offer *o)
{
	struct app *a = data;
	(void)d;
	a->kept_has_text = 0;
	wl_data_offer_add_listener(o, &offer_listener, a);
}
static void dd_enter(void *d, struct wl_data_device *dd, uint32_t s, struct wl_surface *sf, wl_fixed_t x, wl_fixed_t y, struct wl_data_offer *o)
{ (void)d; (void)dd; (void)s; (void)sf; (void)x; (void)y; (void)o; }
static void dd_leave(void *d, struct wl_data_device *dd) { (void)d; (void)dd; }
static void dd_motion(void *d, struct wl_data_device *dd, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)dd; (void)t; (void)x; (void)y; }
static void dd_drop(void *d, struct wl_data_device *dd) { (void)d; (void)dd; }
static void dd_selection(void *data, struct wl_data_device *d, struct wl_data_offer *o)
{
	struct app *a = data;
	(void)d;
	if (a->offer && a->offer != a->kept) wl_data_offer_destroy(a->offer);
	a->offer = o;
	if (o) { a->kept = o; LOG(a, "clipboard offered%s", a->kept_has_text ? " (text)" : ""); }
	else LOG(a, "clipboard empty");
}
static const struct wl_data_device_listener dd_listener = { dd_data_offer, dd_enter, dd_leave, dd_motion, dd_drop, dd_selection };

/* Read an offer: returns the text (static buffer) or NULL if nothing came. */
static const char *read_offer(struct app *a, struct wl_data_offer *o)
{
	static char buf[256];
	int fds[2];
	if (!o || pipe(fds)) return NULL;
	wl_data_offer_receive(o, "text/plain", fds[1]);
	close(fds[1]);
	wl_display_flush(a->dpy);
	wl_display_roundtrip(a->dpy);
	struct pollfd pf = { fds[0], POLLIN };
	size_t n = 0;
	while (n < sizeof buf - 1 && poll(&pf, 1, 1500) > 0) {
		ssize_t r = read(fds[0], buf + n, sizeof buf - 1 - n);
		if (r <= 0) break;
		n += r;
	}
	close(fds[0]);
	buf[n] = 0;
	return n ? buf : NULL;
}

/* ---- pointer and keyboard ------------------------------------------------------------------------ */

static void p_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{ struct app *a = data; (void)p; (void)s; a->last_serial = serial; LOG(a, "pointer enter %.1f %.1f", wl_fixed_to_double(x), wl_fixed_to_double(y)); }
static void p_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{ struct app *a = data; (void)p; (void)s; a->last_serial = serial; LOG(a, "pointer leave"); }
static void p_motion(void *data, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y)
{ struct app *a = data; (void)p; (void)t; LOG(a, "pointer motion %.1f %.1f", wl_fixed_to_double(x), wl_fixed_to_double(y)); }
static void p_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t b, uint32_t st)
{ struct app *a = data; (void)p; (void)t; a->last_serial = serial; LOG(a, "pointer button %u %s", b, st ? "down" : "up"); }
static void p_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t ax, wl_fixed_t v)
{ struct app *a = data; (void)p; (void)t; LOG(a, "pointer axis %u %.1f", ax, wl_fixed_to_double(v)); }
static void p_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void p_axis_stop(void *data, struct wl_pointer *p, uint32_t t, uint32_t ax) { struct app *a = data; (void)p; (void)t; LOG(a, "pointer axis_stop %u", ax); }
static void p_axis_discrete(void *data, struct wl_pointer *p, uint32_t ax, int32_t v) { struct app *a = data; (void)p; LOG(a, "pointer axis_discrete %u %d", ax, v); }
static const struct wl_pointer_listener ptr_listener = { p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_axis_source, p_axis_stop, p_axis_discrete };

static void k_keymap(void *data, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size)
{ struct app *a = data; (void)k; LOG(a, "keymap format=%u size=%u", fmt, size); close(fd); }
static void k_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s, struct wl_array *keys)
{ struct app *a = data; (void)k; (void)s; a->last_serial = serial; LOG(a, "keyboard enter (%zu keys held)", keys->size / 4); }
static void k_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s)
{ struct app *a = data; (void)k; (void)s; a->last_serial = serial; LOG(a, "keyboard leave"); }
static void k_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key, uint32_t st)
{
	struct app *a = data;
	(void)k; (void)t;
	a->last_serial = serial;
	LOG(a, "key %u %s", key, st ? "down" : "up");
	if (st != WL_KEYBOARD_KEY_STATE_PRESSED) return;
	if (key == KEY_Q) a->quit = 1;
	else if (key == KEY_C) {
		a->src = wl_data_device_manager_create_data_source(a->ddm);
		wl_data_source_add_listener(a->src, &src_listener, a);
		wl_data_source_offer(a->src, "text/plain");
		wl_data_device_set_selection(a->dd, a->src, serial);
		LOG(a, "clipboard set");
	} else if (key == KEY_V) {
		const char *t2 = read_offer(a, a->offer);
		if (t2) LOG(a, "clipboard text \"%s\"", t2); else LOG(a, "clipboard nothing to read");
	} else if (key == KEY_P) open_popup(a);
	else if (key == KEY_M) {
		if (a->maximized) xdg_toplevel_unset_maximized(a->top); else xdg_toplevel_set_maximized(a->top);
		a->maximized = !a->maximized;
	} else if (key == KEY_F) {
		if (a->fullscreen) xdg_toplevel_unset_fullscreen(a->top); else xdg_toplevel_set_fullscreen(a->top, NULL);
		a->fullscreen = !a->fullscreen;
	} else if (key == KEY_N) {
		LOG(a, "asking to be minimised");
		xdg_toplevel_set_minimized(a->top);
	} else if (key == KEY_D) {
		LOG(a, "asking for a move");
		xdg_toplevel_move(a->top, a->seat, a->last_serial);
	} else if (key == KEY_R) {
		LOG(a, "asking for a resize");
		xdg_toplevel_resize(a->top, a->seat, a->last_serial, XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT);
	}
}
static void k_modifiers(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t dep, uint32_t lat, uint32_t lock, uint32_t grp)
{ struct app *a = data; (void)k; (void)serial; (void)lat; (void)grp; LOG(a, "modifiers depressed=%u locked=%u", dep, lock); }
static void k_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) { struct app *a = data; (void)k; LOG(a, "repeat rate=%d delay=%d", rate, delay); }
static const struct wl_keyboard_listener kb_listener = { k_keymap, k_enter, k_leave, k_key, k_modifiers, k_repeat };

static void seat_caps(void *data, struct wl_seat *s, uint32_t caps)
{
	struct app *a = data;
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !a->ptr) { a->ptr = wl_seat_get_pointer(s); wl_pointer_add_listener(a->ptr, &ptr_listener, a); }
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !a->kb) { a->kb = wl_seat_get_keyboard(s); wl_keyboard_add_listener(a->kb, &kb_listener, a); }
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

/* ---- globals ---------------------------------------------------------------------------------------- */

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sp, const char *mk, const char *md, int32_t tr)
{ (void)d; (void)o; (void)x; (void)y; (void)sp; (void)mk; (void)md; (void)tr; (void)pw; (void)ph; }
static void out_mode(void *data, struct wl_output *o, uint32_t fl, int32_t w, int32_t h, int32_t r)
{ struct app *a = data; (void)o; if (fl & WL_OUTPUT_MODE_CURRENT) LOG(a, "output mode %dx%d %d mHz", w, h, r); }
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *data, struct wl_output *o, int32_t f) { struct app *a = data; (void)o; if (a->scale != 1 || a->scale == 0) a->scale = f; LOG(a, "output scale %d", f); }
static void out_name(void *data, struct wl_output *o, const char *n) { struct app *a = data; (void)o; LOG(a, "output name %s", n); }
static void out_desc(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }
static const struct wl_output_listener out_listener = { out_geometry, out_mode, out_done, out_scale, out_name, out_desc };

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	struct app *a = data;
	if (!strcmp(iface, "wl_compositor")) a->comp = wl_registry_bind(r, name, &wl_compositor_interface, ver < 6 ? ver : 6);
	else if (!strcmp(iface, "wl_shm")) a->shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "wl_subcompositor")) a->subc = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(iface, "xdg_wm_base")) { a->wm = wl_registry_bind(r, name, &xdg_wm_base_interface, ver < 7 ? ver : 7); xdg_wm_base_add_listener(a->wm, &wm_listener, a); }
	else if (!strcmp(iface, "wl_seat")) { a->seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 7 ? ver : 7); wl_seat_add_listener(a->seat, &seat_listener, a); }
	else if (!strcmp(iface, "wl_output")) { a->out = wl_registry_bind(r, name, &wl_output_interface, ver < 4 ? ver : 4); wl_output_add_listener(a->out, &out_listener, a); }
	else if (!strcmp(iface, "wl_data_device_manager")) a->ddm = wl_registry_bind(r, name, &wl_data_device_manager_interface, ver < 3 ? ver : 3);
	else if (!strcmp(iface, "zxdg_decoration_manager_v1")) a->dm = wl_registry_bind(r, name, &zxdg_decoration_manager_v1_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

static int connect_app(struct app *a)
{
	a->dpy = wl_display_connect(NULL);
	if (!a->dpy) { fprintf(stderr, "wltest: cannot connect (%s)\n", strerror(errno)); return -1; }
	a->reg = wl_display_get_registry(a->dpy);
	wl_registry_add_listener(a->reg, &reg_listener, a);
	wl_display_roundtrip(a->dpy);
	wl_display_roundtrip(a->dpy);
	if (!a->comp || !a->shm || !a->wm || !a->seat || !a->ddm) { LOG(a, "missing globals"); return -1; }
	a->dd = wl_data_device_manager_get_data_device(a->ddm, a->seat);
	wl_data_device_add_listener(a->dd, &dd_listener, a);
	LOG(a, "globals ok");
	return 0;
}

static void deco_configure(void *data, struct zxdg_toplevel_decoration_v1 *d, uint32_t mode)
{
	struct app *a = data;
	(void)d;
	LOG(a, "decoration mode %s", mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE ? "server_side" : "client_side");
}
static const struct zxdg_toplevel_decoration_v1_listener deco_listener = { deco_configure };

static void make_window(struct app *a, const char *title)
{
	a->surf = wl_compositor_create_surface(a->comp);
	a->xs = xdg_wm_base_get_xdg_surface(a->wm, a->surf);
	xdg_surface_add_listener(a->xs, &xs_listener, a);
	a->top = xdg_surface_get_toplevel(a->xs);
	xdg_toplevel_add_listener(a->top, &top_listener, a);
	xdg_toplevel_set_title(a->top, a->title ? a->title : title);
	xdg_toplevel_set_app_id(a->top, a->app_id ? a->app_id : "voidix.wltest");
	if (a->min_w || a->min_h) xdg_toplevel_set_min_size(a->top, a->min_w, a->min_h);
	if (a->max_w || a->max_h) xdg_toplevel_set_max_size(a->top, a->max_w, a->max_h);
	if (a->dm && !a->no_deco) {
		a->deco = zxdg_decoration_manager_v1_get_toplevel_decoration(a->dm, a->top);
		zxdg_toplevel_decoration_v1_add_listener(a->deco, &deco_listener, a);
		zxdg_toplevel_decoration_v1_set_mode(a->deco, a->want_csd ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE : ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	}
}

/* ---- the normal client --------------------------------------------------------------------------------- */

static int run_window(struct app *a, int secs)
{
	long end = ms_now() + secs * 1000L, snoop_at = a->snoop_after ? ms_now() + a->snoop_after * 1000L : 0;
	while (!a->quit && ms_now() < end) {
		wl_display_flush(a->dpy);
		while (wl_display_prepare_read(a->dpy) != 0) wl_display_dispatch_pending(a->dpy);
		wl_display_flush(a->dpy);
		struct pollfd pf = { wl_display_get_fd(a->dpy), POLLIN };
		int r = poll(&pf, 1, 100);
		if (r > 0) wl_display_read_events(a->dpy); else wl_display_cancel_read(a->dpy);
		if (wl_display_dispatch_pending(a->dpy) < 0) {
			const struct wl_interface *iface = NULL;
			uint32_t id;
			int code = wl_display_get_protocol_error(a->dpy, &iface, &id);
			LOG(a, "disconnected: protocol error %d on %s", code, iface ? iface->name : "?");
			return 1;
		}
		if (a->held && ms_now() >= a->mute_until_ms) {
			a->held = 0;
			xdg_wm_base_pong(a->wm, a->held_serial);
			LOG(a, "PING answered late");
		}
		if (snoop_at && ms_now() >= snoop_at) {
			snoop_at = 0;
			const char *t = read_offer(a, a->kept);
			if (t) LOG(a, "SNOOP read \"%s\"", t); else LOG(a, "SNOOP got nothing");
		}
	}
	LOG(a, "bye");
	return 0;
}

/* ---- abuse: things a good app would not do ---------------------------------------------------------------- */

static void shown(struct app *a) { (void)a; }

/* The abuse window, really on the screen (configured and with its picture). */
static void abuse_map(struct app *a)
{
	a->configured = 0;
	wl_surface_commit(a->surf);
	for (int i = 0; i < 20 && !a->configured; i++) wl_display_roundtrip(a->dpy);
	wl_display_roundtrip(a->dpy);
}

static struct xdg_positioner *abuse_positioner(struct app *a)
{
	struct xdg_positioner *pos = xdg_wm_base_create_positioner(a->wm);
	xdg_positioner_set_size(pos, 120, 80);
	xdg_positioner_set_anchor_rect(pos, 10, 10, 50, 20);
	return pos;
}

static int abuse(struct app *a, const char *what)
{
	int expect_code = -1;
	int fine_if_alive = 0;            /* cases the server must simply survive (review 2026-11): no error is the right answer */
	a->lw = 100; a->lh = 100; a->scale = 1; a->color = 0x808080;
	make_window(a, "abuse");
	if (!strcmp(what, "buffer-before-configure")) {
		/* a picture before the first configure was acknowledged */
		wl_surface_commit(a->surf);
		int w = 100, h = 100;
		void *m; size_t sz;
		struct wl_buffer *b = make_buffer(a, w, h, WL_SHM_FORMAT_XRGB8888, &m, &sz);
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_commit(a->surf);
		expect_code = XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER;
	} else if (!strcmp(what, "bad-serial")) {
		wl_surface_commit(a->surf);
		wl_display_roundtrip(a->dpy);
		xdg_surface_ack_configure(a->xs, 123456);
		expect_code = XDG_SURFACE_ERROR_INVALID_SERIAL;
	} else if (!strcmp(what, "wrong-scale")) {
		a->scale = 1;
		wl_surface_commit(a->surf);
		wl_display_roundtrip(a->dpy);
		void *m; size_t sz;
		struct wl_buffer *b = make_buffer(a, 101, 100, WL_SHM_FORMAT_XRGB8888, &m, &sz);
		wl_surface_set_buffer_scale(a->surf, 2);
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_commit(a->surf);
		/* needs the configure acknowledged first, so the error may be the earlier one */
		expect_code = -2;
	} else if (!strcmp(what, "cursor-odd-size")) {
		/* (2026-11-21) What Chromium does for its pointer: a surface with no role, buffer scale 2 and a 9x16 picture. Nothing
		   shows it (vcomp draws its own arrow), so there is nothing to refuse: the server must simply go on. */
		wl_surface_commit(a->surf);
		wl_display_roundtrip(a->dpy);
		struct wl_surface *cs = wl_compositor_create_surface(a->comp);
		void *m; size_t sz;
		struct wl_buffer *b = make_buffer(a, 9, 16, WL_SHM_FORMAT_ARGB8888, &m, &sz);
		wl_surface_set_buffer_scale(cs, 2);
		wl_surface_attach(cs, b, 0, 0);
		wl_surface_commit(cs);
		fine_if_alive = 1;
	} else if (!strcmp(what, "huge-buffer")) {
		wl_surface_commit(a->surf);
		wl_display_roundtrip(a->dpy);
		size_t sz = (size_t)20000 * 20000 * 4;
		int fd = memfd_create("huge", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, sz)) { perror("huge memfd"); return 3; }
		struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, sz);
		struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, 20000, 20000, 80000, WL_SHM_FORMAT_XRGB8888);
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_commit(a->surf);
		expect_code = -2;
	} else if (!strcmp(what, "role-twice")) {
		(void)xdg_surface_get_toplevel(a->xs);            /* the surface is a window already */
		expect_code = -2;
	} else if (!strcmp(what, "destroy-order")) {
		xdg_surface_destroy(a->xs);                       /* before its window */
		expect_code = XDG_SURFACE_ERROR_DEFUNCT_ROLE_OBJECT;
	} else if (!strcmp(what, "shrink-memory")) {
		/* a proper window first, then memory that is cut short under the server's feet */
		a->configured = 0;
		wl_surface_commit(a->surf);
		for (int i = 0; i < 20 && !a->configured; i++) wl_display_roundtrip(a->dpy);
		int w = 200, h = 200;
		size_t sz = (size_t)w * h * 4;
		int fd = memfd_create("shrink", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, sz)) return 3;
		struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, sz);
		struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
		if (ftruncate(fd, 0)) return 3;                   /* the memory behind the picture is gone */
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_damage_buffer(a->surf, 0, 0, w, h);
		wl_surface_commit(a->surf);
		expect_code = -2;
	} else if (!strcmp(what, "short-stride")) {
		/* rows shorter than the picture is wide: libwayland lets it through (it only wants stride >= width in pixels); a
		   server that believes it reads four times the app's memory */
		abuse_map(a);
		int w = 400, h = 300;
		size_t sz = (size_t)w * h;
		int fd = memfd_create("stride", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, sz)) return 3;
		struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, sz);
		struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, w, WL_SHM_FORMAT_XRGB8888);
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_damage_buffer(a->surf, 0, 0, w, h);
		wl_surface_commit(a->surf);
		expect_code = -2;
	} else if (!strcmp(what, "wide-stride")) {
		/* (2026-11-14) rows with padding after them (stride > 4 x width), with alpha, then a few rows changed: vcomp sends the
		   rows to its texture through a small buffer then (OpenGL ES 2 cannot skip bytes between rows). The picture stays up
		   for 3 s so a screenshot can compare the GPU path with the CPU one (tests/vcomp-headless/gpu-path.sh). */
		abuse_map(a);
		int w = 200, h = 150, stride = w * 4 + 36;
		size_t sz = (size_t)stride * h;
		int fd = memfd_create("wide", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, sz)) return 3;
		uint8_t *m = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (m == MAP_FAILED) return 3;
		for (int y = 0; y < h; y++) {
			uint32_t *row = (uint32_t *)(m + (size_t)y * stride);
			for (int x = 0; x < w; x++) row[x] = x < 20 ? 0 : 0xff000000u | (uint32_t)(x & 255) << 16 | (uint32_t)(y & 255) << 8 | 0x40;
			memset(m + (size_t)y * stride + w * 4, 0xee, (size_t)stride - w * 4);   /* padding: must never be shown */
		}
		struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, sz);
		struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_damage_buffer(a->surf, 0, 0, w, h);
		wl_surface_commit(a->surf);
		wl_display_roundtrip(a->dpy);
		for (int y = 40; y < 90; y++) {
			uint32_t *row = (uint32_t *)(m + (size_t)y * stride);
			for (int x = 60; x < 120; x++) row[x] = 0xffffffffu;
		}
		wl_surface_attach(a->surf, b, 0, 0);
		wl_surface_damage_buffer(a->surf, 60, 40, 60, 50);
		wl_surface_commit(a->surf);
		long until = ms_now() + 3000;
		while (ms_now() < until && wl_display_roundtrip(a->dpy) >= 0) usleep(50000);
		fine_if_alive = 1;
	} else if (!strcmp(what, "popup-orphan")) {
		/* a popup whose parent is destroyed under it, and which is then asked to move (the server used to look at the freed parent) */
		abuse_map(a);
		struct xdg_positioner *pos = abuse_positioner(a);
		struct wl_surface *ps = wl_compositor_create_surface(a->comp);
		struct xdg_surface *pxs = xdg_wm_base_get_xdg_surface(a->wm, ps);
		struct xdg_popup *pop = xdg_surface_get_popup(pxs, a->xs, pos);
		wl_surface_commit(ps);
		wl_display_roundtrip(a->dpy);
		if (a->deco) zxdg_toplevel_decoration_v1_destroy(a->deco);
		xdg_toplevel_destroy(a->top);
		xdg_surface_destroy(a->xs);
		for (int i = 0; i < 50; i++) xdg_popup_reposition(pop, pos, (uint32_t)i);
		wl_surface_commit(ps);
		fine_if_alive = 1;
	} else if (!strcmp(what, "wm-base-gone")) {
		/* xdg_wm_base destroyed while an xdg_surface (whose wl_surface is gone) and its popup still use it */
		abuse_map(a);
		struct xdg_positioner *pos = abuse_positioner(a), *empty = xdg_wm_base_create_positioner(a->wm);
		struct wl_surface *ps = wl_compositor_create_surface(a->comp);
		struct xdg_surface *pxs = xdg_wm_base_get_xdg_surface(a->wm, ps);
		struct xdg_popup *pop = xdg_surface_get_popup(pxs, a->xs, pos);
		wl_display_roundtrip(a->dpy);
		wl_surface_destroy(ps);
		wl_surface_destroy(a->surf);
		xdg_wm_base_destroy(a->wm);
		xdg_popup_reposition(pop, empty, 1);              /* an error that used to be sent on the destroyed object */
		expect_code = XDG_WM_BASE_ERROR_DEFUNCT_SURFACES;
	} else if (!strcmp(what, "deep-subsurfaces") || !strcmp(what, "deep-subsurfaces-up")) {
		/* a chain of subsurfaces far deeper than any app needs, built from the top down or from the bottom up */
		if (!a->subc) return 3;
		int up = what[16] != 0;
		struct wl_surface *sf[200];
		for (int i = 0; i < 200; i++) sf[i] = wl_compositor_create_surface(a->comp);
		/* Eight at a time, with the server's answer read in between: sent in one go, the rest of the requests reached a
		   server that had already thrown us out, the connection was reset under us and the error could not be read any
		   more (the case then failed four runs out of five with "NOT REFUSED (errno 104)"). */
		int gone = 0;
		if (!up) {
			wl_subcompositor_get_subsurface(a->subc, sf[0], a->surf);
			for (int i = 1; i < 200 && !gone; i++) {
				wl_subcompositor_get_subsurface(a->subc, sf[i], sf[i - 1]);
				if (i % 8 == 7 && wl_display_roundtrip(a->dpy) < 0) gone = 1;
			}
		} else {
			for (int i = 0; i + 1 < 200 && !gone; i++) {
				wl_subcompositor_get_subsurface(a->subc, sf[i], sf[i + 1]);
				if (i % 8 == 7 && wl_display_roundtrip(a->dpy) < 0) gone = 1;
			}
			if (!gone) wl_subcompositor_get_subsurface(a->subc, sf[199], a->surf);
		}
		expect_code = WL_SUBCOMPOSITOR_ERROR_BAD_PARENT;
	} else if (!strcmp(what, "many-objects")) {
		/* far more objects than any app has */
		for (int i = 0; i < 60000; i++) (void)wl_compositor_create_region(a->comp);
		expect_code = WL_DISPLAY_ERROR_NO_MEMORY;
	} else if (!strcmp(what, "many-pictures")) {
		/* one big picture shown on many surfaces: the server keeps a copy for each (over a gigabyte in all) */
		if (!a->subc) return 3;
		abuse_map(a);
		int w = 8000, h = 4000;
		size_t sz = (size_t)w * h * 4;
		int fd = memfd_create("big", MFD_CLOEXEC);
		if (fd < 0 || ftruncate(fd, sz)) return 3;
		struct wl_shm_pool *pool = wl_shm_create_pool(a->shm, fd, sz);
		struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
		for (int i = 0; i < 10; i++) {
			struct wl_surface *s = wl_compositor_create_surface(a->comp);
			struct wl_subsurface *ss = wl_subcompositor_get_subsurface(a->subc, s, a->surf);
			wl_subsurface_set_desync(ss);
			wl_surface_attach(s, b, 0, 0);
			wl_surface_commit(s);
		}
		wl_surface_commit(a->surf);
		expect_code = WL_DISPLAY_ERROR_NO_MEMORY;
	} else {
		fprintf(stderr, "wltest: unknown abuse case %s\n", what);
		return 2;
	}
	(void)shown;
	/* Let the server answer. Either it threw us out with an error, or (for cases without an error) we are still connected. */
	/* Read what the server sent before sending anything more: a flush to a connection the server has already closed fails with
	   EPIPE, and libwayland then never shows the protocol error that is still waiting to be read. */
	wl_display_flush(a->dpy);
	for (int i = 0; i < 24 && !wl_display_get_error(a->dpy); i++) {
		if (wl_display_prepare_read(a->dpy) != 0) {
			if (wl_display_dispatch_pending(a->dpy) < 0) break;
			continue;
		}
		struct pollfd pf = { wl_display_get_fd(a->dpy), POLLIN, 0 };
		if (poll(&pf, 1, 150) > 0 && (pf.revents & POLLIN)) {
			if (wl_display_read_events(a->dpy) < 0) break;
		} else {
			wl_display_cancel_read(a->dpy);
			wl_display_flush(a->dpy);                     /* quiet: send what the event handlers asked for (acks) */
		}
		if (wl_display_dispatch_pending(a->dpy) < 0) break;
	}
	const struct wl_interface *iface = NULL;
	uint32_t id;
	int code = wl_display_get_protocol_error(a->dpy, &iface, &id);
	if (code) {
		LOG(a, "ABUSE %s: refused, error %d on %s", what, code, iface ? iface->name : "?");
		return expect_code >= 0 && code != expect_code ? 1 : 0;
	}
	if (fine_if_alive && !wl_display_get_error(a->dpy) && wl_display_roundtrip(a->dpy) >= 0) {
		LOG(a, "ABUSE %s: survived (the server still answers)", what);
		return 0;
	}
	LOG(a, "ABUSE %s: NOT REFUSED (errno %d)", what, wl_display_get_error(a->dpy));
	return 1;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	static struct app a;
	a.scale = 2;
	if (argc >= 3 && !strcmp(argv[1], "abuse")) {
		a.name = argv[2];
		if (connect_app(&a)) return 2;
		return abuse(&a, argv[2]);
	}
	if (argc < 6 || strcmp(argv[1], "win")) { fprintf(stderr, "usage: wltest win NAME W H COLOR [--secs N] [--anim] [--anim-on] [--scale1] [--snoop SEC] [--title TEXT] [--app-id ID] [--min W H] [--max W H] [--csd] [--nodeco] [--argb] [--opaque all|left|none] [--no-pong SEC] [--no-close] | abuse CASE\n"); return 2; }
	a.name = argv[2];
	a.lw = atoi(argv[3]); a.lh = atoi(argv[4]);
	a.color = strtoul(argv[5], NULL, 16);
	int secs = 40, force_scale1 = 0;
	for (int i = 6; i < argc; i++) {
		if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--anim")) a.anim = 1;
		else if (!strcmp(argv[i], "--anim-on")) a.anim = a.anim_on = 1;
		else if (!strcmp(argv[i], "--scale1")) force_scale1 = 1;
		else if (!strcmp(argv[i], "--snoop") && i + 1 < argc) a.snoop_after = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--no-pong") && i + 1 < argc) a.mute_until_ms = ms_now() + atoi(argv[++i]) * 1000L;
		else if (!strcmp(argv[i], "--no-close")) a.no_close = 1;
		else if (!strcmp(argv[i], "--title") && i + 1 < argc) a.title = argv[++i];
		else if (!strcmp(argv[i], "--app-id") && i + 1 < argc) a.app_id = argv[++i];
		else if (!strcmp(argv[i], "--min") && i + 2 < argc) { a.min_w = atoi(argv[i + 1]); a.min_h = atoi(argv[i + 2]); i += 2; }
		else if (!strcmp(argv[i], "--max") && i + 2 < argc) { a.max_w = atoi(argv[i + 1]); a.max_h = atoi(argv[i + 2]); i += 2; }
		else if (!strcmp(argv[i], "--csd")) a.want_csd = 1;
		else if (!strcmp(argv[i], "--nodeco")) a.no_deco = 1;
		else if (!strcmp(argv[i], "--argb")) a.argb = 1;
		else if (!strcmp(argv[i], "--opaque") && i + 1 < argc) a.opaque = argv[++i];
	}
	if (connect_app(&a)) return 2;
	if (force_scale1) a.scale = 1;
	make_window(&a, a.name);
	wl_surface_commit(a.surf);                  /* the first commit: no picture, the server answers with a configure */
	return run_window(&a, secs);
}
