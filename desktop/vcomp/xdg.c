/* xdg.c: xdg-shell, the standard way apps get windows: xdg_wm_base,
   xdg_surface, xdg_toplevel (windows), xdg_popup and xdg_positioner (menus),
   and xdg-decoration (vcomp always draws the title bar itself).

   What a window looks like and how it is moved, resized, snapped, minimised
   and closed is in wm.c; this file is the protocol side: it passes the apps'
   requests on and sends them the configure events. The window menu request
   is accepted and ignored. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))

/* ---- helpers ------------------------------------------------------------------ */

struct rect xdgs_geometry(const struct xdgs *xs)
{
	if (xs->geom_set) return xs->geom;
	const struct surface *sf = xs->surf;
	if (!sf || !surface_has_picture(sf)) return (struct rect){ 0, 0, 0, 0 };
	int w, h;
	surface_logical_size(sf, &w, &h);
	return (struct rect){ 0, 0, w, h };
}

struct window *surface_window(const struct surface *sf)
{
	for (int i = 0; sf->sub && sf->sub->parent && i < 64; i++) sf = sf->sub->parent;   /* a part of a window belongs to the window */
	if (sf->win) return sf->win;
	const struct popup *p = sf->pop;
	for (int depth = 0; p && depth < 64; depth++) {
		const struct xdgs *px = p->parent;
		if (!px) return NULL;
		if (px->win) return px->win;
		p = px->pop;
	}
	return NULL;
}

/* An error that belongs on the app's xdg_wm_base object; on `fallback` when that object is gone already. */
static void base_error(struct xdgs *xs, struct wl_resource *fallback, uint32_t code, const char *msg)
{
	wl_resource_post_error(xs && xs->wm_base ? xs->wm_base : fallback, code, "%s", msg);
}

/* A popup is only ever on the screen as part of a window that is on the screen (never on its own, floating over other apps). */
static int popup_has_window(const struct popup *p)
{
	const struct window *w = p->surf ? surface_window(p->surf) : NULL;
	return w && w->mapped && !w->minimized;
}

/* A line of text from an app, made safe to print: printable ASCII only. */
static void clean_copy(char *dst, size_t n, const char *src)
{
	size_t i = 0;
	for (; src[i] && i + 1 < n; i++) dst[i] = (unsigned char)src[i] >= 32 && (unsigned char)src[i] < 127 ? src[i] : '?';
	dst[i] = 0;
}

static void send_serial_configure(struct xdgs *xs)
{
	uint32_t serial = srv_next_serial(xs->srv);
	if (xs->nserials == 8) { memmove(xs->serials, xs->serials + 1, 7 * sizeof xs->serials[0]); xs->nserials = 7; }
	xs->serials[xs->nserials++] = serial;
	xdg_surface_send_configure(xs->res, serial);
	xs->sent_first_configure = 1;
}

/* ---- windows ------------------------------------------------------------------- */

void window_configure(struct window *w, int width, int height)
{
	struct srv *s = w->srv;
	if (w->xw) { xwl_configure(w, width, height); return; }   /* an X11 window (xwayland.c) */
	if (!w->xs) return;
	struct wl_array states;
	wl_array_init(&states);
	uint32_t *st;
	if (w->maximized && (st = wl_array_add(&states, sizeof *st))) *st = XDG_TOPLEVEL_STATE_MAXIMIZED;
	if (w->fullscreen && (st = wl_array_add(&states, sizeof *st))) *st = XDG_TOPLEVEL_STATE_FULLSCREEN;
	if (s->active == w && (st = wl_array_add(&states, sizeof *st))) *st = XDG_TOPLEVEL_STATE_ACTIVATED;
	if (w->resizing && (st = wl_array_add(&states, sizeof *st))) *st = XDG_TOPLEVEL_STATE_RESIZING;
	/* Minimised: nothing of it can be seen, so the app need not draw or keep its picture (review 2026-12-06: Terminal, kept
	   running while hidden, kept its 19 MB picture and went on drawing into it; our apps let it go, see vwin.c). */
	/* And hidden behind other windows (battery look, 2026-12-06: srv_covered_tick, srv.c; not our own apps). */
	if (((w->minimized && !w->wake_at) || w->cover_suspended) &&
	    wl_resource_get_version(w->res) >= XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION &&
	    (st = wl_array_add(&states, sizeof *st))) *st = XDG_TOPLEVEL_STATE_SUSPENDED;
	if (w->snap && wl_resource_get_version(w->res) >= XDG_TOPLEVEL_STATE_TILED_LEFT_SINCE_VERSION) {
		if ((st = wl_array_add(&states, sizeof *st))) *st = w->snap == SNAP_LEFT ? XDG_TOPLEVEL_STATE_TILED_LEFT : XDG_TOPLEVEL_STATE_TILED_RIGHT;
	}
	w->cfg_w = width;
	w->cfg_h = height;
	xdg_toplevel_send_configure(w->res, width, height, &states);
	wl_array_release(&states);
	send_serial_configure(w->xs);
}

void window_raise(struct window *w)
{
	struct srv *s = w->srv;
	if (!w->mapped || !w->linked || s->windows.next == &w->link) return;
	wl_list_remove(&w->link);
	wl_list_insert(&s->windows, &w->link);
	srv_damage_window(s, w);
	xwl_restack(s);                                     /* X11 menus stay on top; the X server learns the new order */
	seat_repick(s, seat_now());
}

void window_send_close(struct window *w)
{
	if (w->res) {
		pid_t pid = 0; uid_t u; gid_t g;
		wl_client_get_credentials(wl_resource_get_client(w->res), &pid, &u, &g);
		dbg("asked app pid %d to close its window \"%.60s\"", (int)pid, w->title);
		xdg_toplevel_send_close(w->res);
	} else if (w->xw) {
		xwl_close(w);
	}
	srv_flush(w->srv);
}

static void popup_unmap(struct popup *p);

/* Close every popup (menu) that belongs to the window. */
void window_dismiss_popups(struct window *w)
{
	struct srv *s = w->srv;
	struct popup *p, *tmp;
	wl_list_for_each_safe(p, tmp, &s->popups, link)
		if (p->surf && surface_window(p->surf) == w) {
			if (p->res) xdg_popup_send_popup_done(p->res);
			popup_unmap(p);
		}
}

void window_unmap(struct window *w)
{
	struct srv *s = w->srv;
	if (!w->mapped) return;
	window_dismiss_popups(w);                           /* the window's popups go with it */
	anim_window_out(w);                                 /* a snapshot of it fades out where it was */
	shell_window_gone(s, w);
	w->mapped = 0;
	w->minimized = 0;
	w->wake_at = 0;
	window_thumb_free(w);
	wm_window_gone(s, w);
	if (w->linked) { wl_list_remove(&w->link); w->linked = 0; }
	srv_damage_window(s, w);
	if (s->active == w) {
		struct window *next = NULL, *c;
		wl_list_for_each(c, &s->windows, link) if (c->mapped && c->surf && !c->minimized) { next = c; break; }
		s->active = NULL;
		if (next) seat_focus_window(s, next);
		else seat_set_kb_focus(s, NULL);
	}
	seat_repick(s, seat_now());
	srv_changed(s);
}

void window_map_toplevel(struct window *w)
{
	struct srv *s = w->srv;
	struct xdgs *xs = w->xs;
	struct surface *sf = w->surf;
	if (!xs || !sf) return;
	struct rect g = xdgs_geometry(xs);
	window_place_new(w);              /* in the middle, each new floating window a little down and to the right */
	w->mapped = 1;
	wl_list_insert(&s->windows, &w->link);
	w->linked = 1;
	if (dbg_on()) {                   /* (the title only with the debug switch: it does not belong in the system log) */
		char t[64];
		clean_copy(t, sizeof t, w->title);
		fprintf(stderr, "vcomp: window mapped at %d,%d size %dx%d title \"%s\"\n", w->x, w->y, g.w, g.h, t);
	}
	srv_damage_window(s, w);
	anim_window_in(w);
	seat_focus_window(s, w);
	seat_repick(s, seat_now());
	srv_changed(s);
	wm_window_mapped(w);
}

static void toplevel_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void toplevel_set_parent(struct wl_client *c, struct wl_resource *r, struct wl_resource *parent)
{
	(void)c;
	if (parent && wl_resource_get_user_data(parent) == wl_resource_get_user_data(r))
		wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_PARENT, "a window cannot be its own parent");
	else ((struct window *)wl_resource_get_user_data(r))->has_parent = parent != NULL;
	/* Stacking dialogs above their parent comes with window management (step 5). */
}

static void toplevel_set_title(struct wl_client *c, struct wl_resource *r, const char *title)
{
	(void)c;
	struct window *w = wl_resource_get_user_data(r);
	snprintf(w->title, sizeof w->title, "%s", title);
	window_title_changed(w);
}

/* What the app's description file (/usr/share/apps/ID.app, written by its package, or /var/apps/ID.app, by Apps) says that the compositor needs:
   - "titlebar = app": the app draws its own top row with the window buttons. Then vcomp draws no buttons over it.
   - "buttons = X,Y": centre of the first compositor button, for apps with navigation in the corner.
   - "scroll = F" (0.1 to 1): two-finger touchpad scrolling is F times as much for this app. Anything else (missing, not a number, out of range) is 1.
   The app id is untrusted text: only a plain file name is looked up. */
void app_file_settings(const char *id, int *own_top, double *scroll, int *dot_x, int *dot_y)
{
	*own_top = 0;
	*dot_x = *dot_y = 0;
	*scroll = 1.0;
	size_t n = strlen(id);
	if (n == 0 || n > 64 || id[0] == '.') return;
	for (size_t i = 0; i < n; i++) {
		unsigned char ch = (unsigned char)id[i];
		if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.')) return;
	}
	char path[384];
	const char *dir = getenv("VCOMP_APPS_DIR");                 /* the tests' own app files (tests/vcomp-headless) */
	snprintf(path, sizeof path, "%s/%s.app", dir && dir[0] && strlen(dir) < 256 ? dir : "/usr/share/apps", id);
	FILE *f = fopen(path, "r");
	if (!f) {                                                    /* one that the Apps app installed */
		snprintf(path, sizeof path, "/var/apps/%s.app", id);
		f = fopen(path, "r");
	}
	if (!f) return;
	char line[256];
	while (fgets(line, sizeof line, f)) {
		char k[32], v[32];
		if (sscanf(line, " %31[a-z] = %31s", k, v) != 2) continue;
		if (!strcmp(k, "titlebar")) *own_top = !strcmp(v, "app");
		else if (!strcmp(k, "buttons")) {
			int x, y;
			char extra;
			if (sscanf(v, "%4d,%4d%c", &x, &y, &extra) == 2 &&
			    x >= LOOK_DOT_STEP / 2 && x <= 512 && y >= LOOK_DOT_STEP / 2 && y <= 96) {
				*dot_x = x;
				*dot_y = y;
			}
		} else if (!strcmp(k, "scroll")) {
			char *end;
			double d = strtod(v, &end);
			if (end != v && *end == 0 && d >= 0.1 && d <= 1.0) *scroll = d;
		}
	}
	fclose(f);
}

static void deco_answer(struct wl_resource *d);

static void toplevel_set_app_id(struct wl_client *c, struct wl_resource *r, const char *id)
{
	(void)c;
	struct window *w = wl_resource_get_user_data(r);
	snprintf(w->app_id, sizeof w->app_id, "%s", id);
	int own, x, y;
	app_file_settings(w->app_id, &own, &w->scroll_touchpad, &x, &y);
	if (w->mapped && (x != w->dot_x || y != w->dot_y)) srv_damage_window(w->srv, w);
	w->dot_x = x;
	w->dot_y = y;
	if (own != w->own_top) {
		if (w->mapped) srv_damage_window(w->srv, w);
		w->own_top = own;
		if (w->mapped) { window_layout(w, 1); srv_damage_window(w->srv, w); }
		if (w->deco && w->deco_csd) deco_answer(w->deco);   /* who draws the frame may change with it */
	}
}

static void toplevel_show_window_menu(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial, int32_t x, int32_t y)
{ (void)c; (void)r; (void)seat; (void)serial; (void)x; (void)y; }

/* A move or resize the app asks for is only done while a pointer button is held down over that app's own window
   (the serial is not checked further: an app cannot start a move out of the blue). */
static int app_holds_button(const struct window *w)
{
	const struct seat *st = &w->srv->seat;
	return st->buttons_down > 0 && st->ptr_focus && surface_window(st->ptr_focus) == w && !st->wm_grab;
}

static void toplevel_move(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial)
{
	(void)c; (void)seat; (void)serial;
	struct window *w = wl_resource_get_user_data(r);
	if (w->mapped && app_holds_button(w)) wm_start_move(w->srv, w);
}

static void toplevel_resize(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial, uint32_t edges)
{
	(void)c; (void)seat; (void)serial;
	static const uint32_t ok[] = { 0, 1, 2, 4, 5, 6, 8, 9, 10 };
	struct window *w = wl_resource_get_user_data(r);
	for (size_t i = 0; i < sizeof ok / sizeof *ok; i++)
		if (edges == ok[i]) {
			if (edges && w->mapped && app_holds_button(w)) wm_start_resize(w->srv, w, edges);
			return;
		}
	wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_RESIZE_EDGE, "invalid resize edge %u", edges);
}

static void toplevel_set_max_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c;
	struct window *win = wl_resource_get_user_data(r);
	if (w < 0 || h < 0) { wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_SIZE, "negative maximum size"); return; }
	win->max_w = w; win->max_h = h;
}

static void toplevel_set_min_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c;
	struct window *win = wl_resource_get_user_data(r);
	if (w < 0 || h < 0) { wl_resource_post_error(r, XDG_TOPLEVEL_ERROR_INVALID_SIZE, "negative minimum size"); return; }
	win->min_w = w; win->min_h = h;
}

static void toplevel_set_maximized(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	window_set_maximized(wl_resource_get_user_data(r), 1);
}

static void toplevel_unset_maximized(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	window_set_maximized(wl_resource_get_user_data(r), 0);
}

static void toplevel_set_fullscreen(struct wl_client *c, struct wl_resource *r, struct wl_resource *output)
{
	(void)c; (void)output;
	window_set_fullscreen(wl_resource_get_user_data(r), 1);
}

static void toplevel_unset_fullscreen(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	window_set_fullscreen(wl_resource_get_user_data(r), 0);
}

static void toplevel_set_minimized(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	window_minimize(wl_resource_get_user_data(r));
}

static const struct xdg_toplevel_interface toplevel_impl = {
	.destroy = toplevel_destroy_req, .set_parent = toplevel_set_parent, .set_title = toplevel_set_title,
	.set_app_id = toplevel_set_app_id, .show_window_menu = toplevel_show_window_menu, .move = toplevel_move,
	.resize = toplevel_resize, .set_max_size = toplevel_set_max_size, .set_min_size = toplevel_set_min_size,
	.set_maximized = toplevel_set_maximized, .unset_maximized = toplevel_unset_maximized,
	.set_fullscreen = toplevel_set_fullscreen, .unset_fullscreen = toplevel_unset_fullscreen,
	.set_minimized = toplevel_set_minimized,
};

static void toplevel_resource_destroy(struct wl_resource *res)
{
	struct window *w = wl_resource_get_user_data(res);
	dbg("window \"%.60s\" is gone", w->title);
	if (w->deco) {                       /* the decoration object has to be destroyed first */
		struct wl_resource *d = w->deco;
		w->deco = NULL;
		wl_resource_set_user_data(d, NULL);
		wl_resource_post_error(d, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ORPHANED, "xdg_toplevel destroyed before its decoration object");
	}
	window_unmap(w);
	if (w->linked) { wl_list_remove(&w->link); w->linked = 0; }
	if (w->xs) {
		w->xs->win = NULL;
		w->xs->sent_first_configure = w->xs->acked = 0;   /* a new role object starts again */
		w->xs->nserials = 0;
	}
	if (w->surf) w->surf->win = NULL;
	free(w);
}

/* ---- popups ------------------------------------------------------------------------ */

void popup_global_origin(const struct popup *p, int *gx, int *gy)
{
	int x = p->x, y = p->y;
	const struct popup *c = p;
	for (int depth = 0; depth < 64; depth++) {
		const struct xdgs *px = c->parent;
		if (!px) break;
		if (px->win) { x += px->win->x; y += px->win->y; break; }
		if (!px->pop) break;
		c = px->pop;
		x += c->x; y += c->y;
	}
	*gx = x; *gy = y;
}

static void anchor_point(struct rect a, uint32_t anchor, int *x, int *y)
{
	int left = anchor == XDG_POSITIONER_ANCHOR_LEFT || anchor == XDG_POSITIONER_ANCHOR_TOP_LEFT || anchor == XDG_POSITIONER_ANCHOR_BOTTOM_LEFT;
	int right = anchor == XDG_POSITIONER_ANCHOR_RIGHT || anchor == XDG_POSITIONER_ANCHOR_TOP_RIGHT || anchor == XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT;
	int top = anchor == XDG_POSITIONER_ANCHOR_TOP || anchor == XDG_POSITIONER_ANCHOR_TOP_LEFT || anchor == XDG_POSITIONER_ANCHOR_TOP_RIGHT;
	int bottom = anchor == XDG_POSITIONER_ANCHOR_BOTTOM || anchor == XDG_POSITIONER_ANCHOR_BOTTOM_LEFT || anchor == XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT;
	*x = left ? a.x : right ? a.x + a.w : a.x + a.w / 2;
	*y = top ? a.y : bottom ? a.y + a.h : a.y + a.h / 2;
}

static void gravity_shift(int w, int h, uint32_t g, int *dx, int *dy)
{
	int left = g == XDG_POSITIONER_GRAVITY_LEFT || g == XDG_POSITIONER_GRAVITY_TOP_LEFT || g == XDG_POSITIONER_GRAVITY_BOTTOM_LEFT;
	int right = g == XDG_POSITIONER_GRAVITY_RIGHT || g == XDG_POSITIONER_GRAVITY_TOP_RIGHT || g == XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT;
	int top = g == XDG_POSITIONER_GRAVITY_TOP || g == XDG_POSITIONER_GRAVITY_TOP_LEFT || g == XDG_POSITIONER_GRAVITY_TOP_RIGHT;
	int bottom = g == XDG_POSITIONER_GRAVITY_BOTTOM || g == XDG_POSITIONER_GRAVITY_BOTTOM_LEFT || g == XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT;
	*dx = left ? -w : right ? 0 : -w / 2;
	*dy = top ? -h : bottom ? 0 : -h / 2;
}

static uint32_t mirror(uint32_t v, int horizontal)
{
	if (horizontal) {
		switch (v) {
		case 3: return 4; case 4: return 3; case 5: return 7; case 7: return 5; case 6: return 8; case 8: return 6;
		}
	} else {
		switch (v) {
		case 1: return 2; case 2: return 1; case 5: return 6; case 6: return 5; case 7: return 8; case 8: return 7;
		}
	}
	return v;
}

static void rules_position(const struct positioner *r, uint32_t anchor, uint32_t gravity, int *x, int *y)
{
	int ax, ay, dx, dy;
	anchor_point(r->anchor_rect, anchor, &ax, &ay);
	gravity_shift(r->w, r->h, gravity, &dx, &dy);
	*x = ax + dx + r->off_x;
	*y = ay + dy + r->off_y;
}

/* Where the popup goes, relative to its parent's geometry corner, kept on the
   screen as far as the app allowed (flip first, then slide). */
static void popup_place(struct popup *p)
{
	struct srv *s = p->srv;
	int lw = s->out.width / s->out.scale, lh = s->out.height / s->out.scale;
	int px = 0, py = 0;                       /* parent's geometry corner, global */
	if (p->parent) {
		if (p->parent->win) { px = p->parent->win->x; py = p->parent->win->y; }
		else if (p->parent->pop) popup_global_origin(p->parent->pop, &px, &py);
	}
	const struct positioner *r = &p->rules;
	int x, y;
	rules_position(r, r->anchor, r->gravity, &x, &y);
	if ((r->adjust & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X) && (px + x < 0 || px + x + r->w > lw)) {
		int fx, fy;
		rules_position(r, mirror(r->anchor, 1), mirror(r->gravity, 1), &fx, &fy);
		if (px + fx >= 0 && px + fx + r->w <= lw) x = fx;
	}
	if ((r->adjust & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y) && (py + y < 0 || py + y + r->h > lh)) {
		int fx, fy;
		rules_position(r, mirror(r->anchor, 0), mirror(r->gravity, 0), &fx, &fy);
		if (py + fy >= 0 && py + fy + r->h <= lh) y = fy;
	}
	if (r->adjust & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X) {
		if (px + x + r->w > lw) x = lw - r->w - px;
		if (px + x < 0) x = -px;
	}
	if (r->adjust & XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y) {
		if (py + y + r->h > lh) y = lh - r->h - py;
		if (py + y < 0) y = -py;
	}
	p->x = x; p->y = y;
}

static void popup_send_configure(struct popup *p)
{
	xdg_popup_send_configure(p->res, p->x, p->y, p->rules.w, p->rules.h);
	send_serial_configure(p->xs);
}

static void popup_unmap(struct popup *p)
{
	struct srv *s = p->srv;
	if (!p->mapped) return;
	struct rect was = p->surf ? surface_phys_rect(s, p->surf) : (struct rect){ 0, 0, 0, 0 };
	if (s->seat.kb_focus && p->surf == s->seat.kb_focus)
		seat_set_kb_focus(s, s->active && s->active->surf ? s->active->surf : NULL);
	p->mapped = 0;
	if (p->linked) { wl_list_remove(&p->link); p->linked = 0; }
	srv_damage_phys(s, was);
	seat_repick(s, seat_now());
}

void popup_dismiss_grabs(struct srv *s)
{
	struct popup *p, *tmp;
	wl_list_for_each_safe(p, tmp, &s->popups, link) {      /* topmost first */
		if (p->res) xdg_popup_send_popup_done(p->res);
		popup_unmap(p);
	}
}

int popup_grab_active(const struct srv *s)
{
	const struct popup *p;
	wl_list_for_each(p, &s->popups, link) if (p->mapped && p->grab) return 1;
	return 0;
}

static void popup_destroy_req(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct popup *p = wl_resource_get_user_data(r);
	/* Only the topmost popup may be destroyed. */
	if (p->mapped && p->srv->popups.next != &p->link) {
		base_error(p->xs, r, XDG_WM_BASE_ERROR_NOT_THE_TOPMOST_POPUP, "popup destroyed before the popups above it");
		return;
	}
	wl_resource_destroy(r);
}

static void popup_grab(struct wl_client *c, struct wl_resource *r, struct wl_resource *seat, uint32_t serial)
{
	(void)c; (void)seat; (void)serial;
	struct popup *p = wl_resource_get_user_data(r);
	if (p->mapped) { wl_resource_post_error(r, XDG_POPUP_ERROR_INVALID_GRAB, "grab after the popup was mapped"); return; }
	p->grab = 1;
}

static const struct positioner *positioner_of(struct wl_resource *res) { return wl_resource_get_user_data(res); }

static void popup_reposition(struct wl_client *c, struct wl_resource *r, struct wl_resource *positioner, uint32_t token)
{
	(void)c;
	struct popup *p = wl_resource_get_user_data(r);
	const struct positioner *pos = positioner_of(positioner);
	if (!p->xs) return;                       /* its xdg_surface is gone: nothing to place */
	if (pos->w <= 0 || pos->h <= 0 || pos->anchor_rect.w <= 0 || pos->anchor_rect.h <= 0) {
		base_error(p->xs, r, XDG_WM_BASE_ERROR_INVALID_POSITIONER, "incomplete positioner");
		return;
	}
	struct rect was = p->surf ? surface_phys_rect(p->srv, p->surf) : (struct rect){ 0, 0, 0, 0 };
	p->rules = *pos;
	p->rules.res = NULL;
	popup_place(p);
	xdg_popup_send_repositioned(r, token);
	popup_send_configure(p);
	srv_damage_phys(p->srv, was);
}

static const struct xdg_popup_interface popup_impl = { popup_destroy_req, popup_grab, popup_reposition };

static void popup_resource_destroy(struct wl_resource *res)
{
	struct popup *p = wl_resource_get_user_data(res);
	p->res = NULL;
	popup_unmap(p);
	if (p->linked) { wl_list_remove(&p->link); p->linked = 0; }
	wl_list_remove(&p->all);
	if (p->xs) {
		p->xs->pop = NULL;
		p->xs->sent_first_configure = p->xs->acked = 0;
		p->xs->nserials = 0;
	}
	if (p->surf) p->surf->pop = NULL;
	free(p);
}

/* ---- xdg_positioner ------------------------------------------------------------------- */

static void positioner_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void positioner_set_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c;
	struct positioner *p = wl_resource_get_user_data(r);
	if (w <= 0 || h <= 0) { wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "size must be positive"); return; }
	p->w = w; p->h = h;
}

static void positioner_set_anchor_rect(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	struct positioner *p = wl_resource_get_user_data(r);
	if (w <= 0 || h <= 0) { wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "anchor rectangle must have a size"); return; }
	p->anchor_rect = (struct rect){ x, y, w, h };
}

static void positioner_set_anchor(struct wl_client *c, struct wl_resource *r, uint32_t a)
{
	(void)c;
	if (a > XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT) { wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "bad anchor"); return; }
	((struct positioner *)wl_resource_get_user_data(r))->anchor = a;
}

static void positioner_set_gravity(struct wl_client *c, struct wl_resource *r, uint32_t g)
{
	(void)c;
	if (g > XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT) { wl_resource_post_error(r, XDG_POSITIONER_ERROR_INVALID_INPUT, "bad gravity"); return; }
	((struct positioner *)wl_resource_get_user_data(r))->gravity = g;
}

static void positioner_set_adjust(struct wl_client *c, struct wl_resource *r, uint32_t a)
{
	(void)c;
	((struct positioner *)wl_resource_get_user_data(r))->adjust = a;
}

static void positioner_set_offset(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y)
{
	(void)c;
	struct positioner *p = wl_resource_get_user_data(r);
	p->off_x = x; p->off_y = y;
}

static void positioner_unused_reactive(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void positioner_unused_size(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void positioner_unused_serial(struct wl_client *c, struct wl_resource *r, uint32_t s) { (void)c; (void)r; (void)s; }

static const struct xdg_positioner_interface positioner_impl = {
	.destroy = positioner_destroy_req, .set_size = positioner_set_size, .set_anchor_rect = positioner_set_anchor_rect,
	.set_anchor = positioner_set_anchor, .set_gravity = positioner_set_gravity,
	.set_constraint_adjustment = positioner_set_adjust, .set_offset = positioner_set_offset,
	.set_reactive = positioner_unused_reactive, .set_parent_size = positioner_unused_size,
	.set_parent_configure = positioner_unused_serial,
};

static void positioner_resource_destroy(struct wl_resource *res) { free(wl_resource_get_user_data(res)); }

/* ---- xdg_surface ------------------------------------------------------------------------ */

static void xdgs_destroy_req(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct xdgs *xs = wl_resource_get_user_data(r);
	if (xs->win || xs->pop) { wl_resource_post_error(r, XDG_SURFACE_ERROR_DEFUNCT_ROLE_OBJECT, "xdg_surface destroyed before its window or popup"); return; }
	wl_resource_destroy(r);
}

static void xdgs_get_toplevel(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct xdgs *xs = wl_resource_get_user_data(res);
	struct surface *sf = xs->surf;
	if (xs->win || xs->pop) { wl_resource_post_error(res, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "xdg_surface already has a role"); return; }
	if (!sf) { wl_resource_post_error(res, XDG_SURFACE_ERROR_DEFUNCT_ROLE_OBJECT, "the wl_surface is gone"); return; }
	if (sf->role != ROLE_NONE && sf->role != ROLE_TOPLEVEL) { base_error(xs, res, XDG_WM_BASE_ERROR_ROLE, "the surface has another role"); return; }
	struct window *w = calloc(1, sizeof *w);
	if (!w) { wl_client_post_no_memory(client); return; }
	w->res = wl_resource_create(client, &xdg_toplevel_interface, wl_resource_get_version(res), id);
	if (!w->res) { free(w); wl_client_post_no_memory(client); return; }
	w->srv = xs->srv;
	w->xs = xs;
	w->surf = sf;
	w->scroll_touchpad = 1.0;
	wl_resource_set_implementation(w->res, &toplevel_impl, w, toplevel_resource_destroy);
	xs->win = w;
	sf->win = w;
	sf->role = ROLE_TOPLEVEL;
}

static void xdgs_get_popup(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *parent, struct wl_resource *positioner)
{
	struct xdgs *xs = wl_resource_get_user_data(res);
	struct surface *sf = xs->surf;
	if (xs->win || xs->pop) { wl_resource_post_error(res, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED, "xdg_surface already has a role"); return; }
	if (!sf) { wl_resource_post_error(res, XDG_SURFACE_ERROR_DEFUNCT_ROLE_OBJECT, "the wl_surface is gone"); return; }
	if (sf->role != ROLE_NONE && sf->role != ROLE_POPUP) { base_error(xs, res, XDG_WM_BASE_ERROR_ROLE, "the surface has another role"); return; }
	if (!parent) { base_error(xs, res, XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT, "a popup needs a parent"); return; }
	struct xdgs *pxs = wl_resource_get_user_data(parent);
	if (pxs == xs || (!pxs->win && !pxs->pop)) { base_error(xs, res, XDG_WM_BASE_ERROR_INVALID_POPUP_PARENT, "the popup parent has no role"); return; }
	const struct positioner *pos = positioner_of(positioner);
	if (pos->w <= 0 || pos->h <= 0 || pos->anchor_rect.w <= 0 || pos->anchor_rect.h <= 0) {
		base_error(xs, res, XDG_WM_BASE_ERROR_INVALID_POSITIONER, "incomplete positioner");
		return;
	}
	struct popup *p = calloc(1, sizeof *p);
	if (!p) { wl_client_post_no_memory(client); return; }
	p->res = wl_resource_create(client, &xdg_popup_interface, wl_resource_get_version(res), id);
	if (!p->res) { free(p); wl_client_post_no_memory(client); return; }
	p->srv = xs->srv;
	p->xs = xs;
	p->surf = sf;
	p->parent = pxs;
	p->rules = *pos;
	p->rules.res = NULL;
	wl_resource_set_implementation(p->res, &popup_impl, p, popup_resource_destroy);
	wl_list_insert(&p->srv->all_popups, &p->all);
	xs->pop = p;
	sf->pop = p;
	sf->role = ROLE_POPUP;
}

static void xdgs_set_window_geometry(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	struct xdgs *xs = wl_resource_get_user_data(r);
	if (w <= 0 || h <= 0) { wl_resource_post_error(r, XDG_SURFACE_ERROR_INVALID_SIZE, "window geometry must have a size"); return; }
	xs->geom_pending = (struct rect){ x, y, w, h };
	xs->geom_pending_set = 1;
}

static void xdgs_ack_configure(struct wl_client *c, struct wl_resource *r, uint32_t serial)
{
	(void)c;
	struct xdgs *xs = wl_resource_get_user_data(r);
	for (int i = 0; i < xs->nserials; i++)
		if (xs->serials[i] == serial) {
			memmove(xs->serials, xs->serials + i + 1, (size_t)(xs->nserials - i - 1) * sizeof xs->serials[0]);
			xs->nserials -= i + 1;
			xs->acked = 1;
			if (xs->win) wm_after_ack(xs->win);
			return;
		}
	wl_resource_post_error(r, XDG_SURFACE_ERROR_INVALID_SERIAL, "configure serial %u was never sent", serial);
}

static const struct xdg_surface_interface xdgs_impl = {
	xdgs_destroy_req, xdgs_get_toplevel, xdgs_get_popup, xdgs_set_window_geometry, xdgs_ack_configure,
};

static void xdgs_resource_destroy(struct wl_resource *res)
{
	struct xdgs *xs = wl_resource_get_user_data(res);
	/* Popups that were opened from this surface lose their parent: they are closed, and nothing points here any more (a
	   popup that kept pointing at freed memory could be made to read it: review 2026-11). */
	struct popup *p;
	wl_list_for_each(p, &xs->srv->all_popups, all)
		if (p->parent == xs) {
			if (p->mapped && p->res) xdg_popup_send_popup_done(p->res);
			popup_unmap(p);
			p->parent = NULL;
		}
	wl_list_remove(&xs->link);
	if (xs->surf) xs->surf->xs = NULL;
	if (xs->win) xs->win->xs = NULL;
	if (xs->pop) xs->pop->xs = NULL;
	free(xs);
}

/* The surface is about to be committed. Sends the first configure after the
   app's first commit, and refuses a picture on a surface that has not been
   configured. Returns 1 if an error was sent. */
int xdg_precommit(struct surface *sf)
{
	struct xdgs *xs = sf->xs;
	if (!xs) return 0;
	int has_buf = sf->p.has_buffer && sf->p.buffer;
	if (!xs->win && !xs->pop) {
		if (has_buf) { wl_resource_post_error(xs->res, XDG_SURFACE_ERROR_NOT_CONSTRUCTED, "picture attached before the surface got a role"); return 1; }
		return 0;
	}
	if (!xs->sent_first_configure) {
		if (has_buf) { wl_resource_post_error(xs->res, XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER, "picture attached before the first configure"); return 1; }
		if (xs->win) {
			struct window *w = xs->win;
			struct srv *s = xs->srv;
			if (wl_resource_get_version(w->res) >= XDG_TOPLEVEL_CONFIGURE_BOUNDS_SINCE_VERSION)
				xdg_toplevel_send_configure_bounds(w->res, s->work.w, s->work.h);
			if (wl_resource_get_version(w->res) >= XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION) {
				struct wl_array caps;
				wl_array_init(&caps);
				uint32_t *c = wl_array_add(&caps, 3 * sizeof *c);
				if (c) { c[0] = XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE; c[1] = XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN; c[2] = XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE; }
				xdg_toplevel_send_wm_capabilities(w->res, &caps);
				wl_array_release(&caps);
			}
			window_open_maximised(w);       /* (Settings: "Open apps maximised") */
			window_configure(w, w->cfg_w, w->cfg_h);
		} else {
			popup_place(xs->pop);
			popup_send_configure(xs->pop);
		}
		return 0;
	}
	if (has_buf && !xs->acked) { wl_resource_post_error(xs->res, XDG_SURFACE_ERROR_UNCONFIGURED_BUFFER, "picture attached before the configure was acknowledged"); return 1; }
	return 0;
}

/* The commit has been applied (has_content: the surface has a picture). */
void xdg_postcommit(struct surface *sf, int has_content)
{
	struct xdgs *xs = sf->xs;
	if (!xs) return;
	if (xs->geom_pending_set) { xs->geom = xs->geom_pending; xs->geom_set = 1; xs->geom_pending_set = 0; }
	if (xs->win) {
		struct window *w = xs->win;
		if (!has_content) {
			if (w->mapped) {                                /* a mapped window that loses its picture starts again */
				window_unmap(w);
				xs->sent_first_configure = xs->acked = 0;
				xs->nserials = 0;
			}
		} else if (!w->mapped && xs->acked) {
			if (w->xw) xwl_map(w);                     /* an X11 window: its own rules (xwayland.c) */
			else window_map_toplevel(w);
		} else if (w->mapped) {
			wm_commit(w);
		}
	} else if (xs->pop) {
		struct popup *p = xs->pop;
		struct srv *s = xs->srv;
		if (!has_content) {
			if (p->mapped) {
				popup_unmap(p);
				xs->sent_first_configure = xs->acked = 0;
				xs->nserials = 0;
			}
		} else if (!p->mapped && xs->acked && popup_has_window(p)) {
			p->mapped = 1;
			wl_list_insert(&s->popups, &p->link);
			p->linked = 1;
			srv_damage_surface_all(s, sf);
			if (p->grab) seat_set_kb_focus(s, sf);
			seat_repick(s, seat_now());
		}
	}
}

/* The wl_surface is being destroyed. */
void xdg_surface_gone(struct surface *sf)
{
	if (sf->win) {
		struct window *w = sf->win;
		window_unmap(w);
		w->surf = NULL;
		sf->win = NULL;
	}
	if (sf->pop) {
		struct popup *p = sf->pop;
		if (p->res) xdg_popup_send_popup_done(p->res);
		popup_unmap(p);
		p->surf = NULL;
		sf->pop = NULL;
	}
	if (sf->xs) { sf->xs->surf = NULL; sf->xs = NULL; }
}

/* ---- xdg_wm_base --------------------------------------------------------------------------- */

static void wm_destroy_req(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct srv *s = ((struct wmbase *)wl_resource_get_user_data(r))->srv;
	struct xdgs *xs;                          /* (every xdg_surface counts, also one whose wl_surface is gone already) */
	wl_list_for_each(xs, &s->xdgss, link)
		if (xs->wm_base == r) {
			wl_resource_post_error(r, XDG_WM_BASE_ERROR_DEFUNCT_SURFACES, "xdg_wm_base destroyed before its surfaces");
			return;
		}
	wl_resource_destroy(r);
}

static void wm_create_positioner(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct positioner *p = calloc(1, sizeof *p);
	if (!p) { wl_client_post_no_memory(client); return; }
	p->res = wl_resource_create(client, &xdg_positioner_interface, wl_resource_get_version(res), id);
	if (!p->res) { free(p); wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(p->res, &positioner_impl, p, positioner_resource_destroy);
}

static void wm_get_xdg_surface(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *surface)
{
	struct srv *s = ((struct wmbase *)wl_resource_get_user_data(res))->srv;
	struct surface *sf = wl_resource_get_user_data(surface);
	if (sf->xs || sf->sub || sf->role != ROLE_NONE) { wl_resource_post_error(res, XDG_WM_BASE_ERROR_ROLE, "the surface already has a role"); return; }
	if (surface_has_picture(sf) || (sf->p.has_buffer && sf->p.buffer)) {
		wl_resource_post_error(res, XDG_WM_BASE_ERROR_INVALID_SURFACE_STATE, "the surface already has a picture");
		return;
	}
	struct xdgs *xs = calloc(1, sizeof *xs);
	if (!xs) { wl_client_post_no_memory(client); return; }
	xs->res = wl_resource_create(client, &xdg_surface_interface, wl_resource_get_version(res), id);
	if (!xs->res) { free(xs); wl_client_post_no_memory(client); return; }
	xs->srv = s;
	xs->surf = sf;
	xs->wm_base = res;
	wl_list_insert(&s->xdgss, &xs->link);
	wl_resource_set_implementation(xs->res, &xdgs_impl, xs, xdgs_resource_destroy);
	sf->xs = xs;
}

/* ---- is the app alive? -------------------------------------------------------------------------------------------------------- */

static void wmbase_titles(struct wmbase *b)
{
	struct window *w;
	wl_list_for_each(w, &b->srv->windows, link)
		if (w->xs && w->xs->wm_base == b->res) window_title_changed(w);
}

static void wm_pong(struct wl_client *c, struct wl_resource *r, uint32_t serial)
{
	(void)c;
	struct wmbase *b = wl_resource_get_user_data(r);
	if (!b->pinging || serial != b->serial) return;
	b->pinging = 0;
	b->next_ms = seat_now() + b->srv->ping_every_ms;
	if (b->stuck) {
		b->stuck = 0;
		fprintf(stderr, "vcomp: the app answers again\n");
		wmbase_titles(b);
		srv_changed(b->srv);
	}
}

/* Pings go out only when the user does something with an app (a click or a key in it, or closing one of its windows), at
   most once every ping_every_ms per app outside closing: an app nobody touches is never woken just to be asked. An app that has not answered within ping_stuck_ms is "not responding". */
void xdg_ping_client(struct srv *s, struct wl_client *c, int force)
{
	if (!c || apps_client_frozen(c)) return;
	uint32_t now = seat_now();
	struct wmbase *b;
	int sent = 0;
	wl_list_for_each(b, &s->wmbases, link) {
		if (wl_resource_get_client(b->res) != c || b->pinging) continue;
		if (!force && (int32_t)(now - b->next_ms) < 0) continue;
		b->serial = ++s->ping_serial;
		b->pinging = 1;
		b->sent_ms = now;
		xdg_wm_base_send_ping(b->res, b->serial);
		sent = 1;
	}
	if (sent) srv_flush(s);
}


void xdg_ping_tick(struct srv *s, uint32_t now)
{
	struct wmbase *b;
	wl_list_for_each(b, &s->wmbases, link) {
		if (!b->pinging) continue;
		if (apps_client_frozen(wl_resource_get_client(b->res))) { b->sent_ms = now; continue; }   /* frozen on purpose */
		if (!b->stuck && (uint32_t)(now - b->sent_ms) >= s->ping_stuck_ms) {
			b->stuck = 1;
			pid_t pid = 0;
			uid_t uid;
			gid_t gid;
			wl_client_get_credentials(wl_resource_get_client(b->res), &pid, &uid, &gid);
			fprintf(stderr, "vcomp: an app does not answer (process %d): not responding\n", (int)pid);
			wmbase_titles(b);
			srv_changed(s);
		}
	}
	/* Windows asked to close: an app that has not answered since is ended. */
	struct window *w, *tmp;
	wl_list_for_each_safe(w, tmp, &s->windows, link) {
		if (!w->close_at || (int32_t)(now - w->close_at) < 0) continue;
		w->close_at = 0;
		if (w->xw) {                                                   /* X11: only an app that did not answer the ping is ended */
			if (xwl_ping_unanswered(w)) { window_end_app(w); return; }
			continue;
		}
		if (!w->xs || !w->xs->wm_base) continue;
		struct wmbase *wb = wl_resource_get_user_data(w->xs->wm_base);
		if (wb && wb->pinging) { window_end_app(w); return; }          /* (the window list changed: the rest waits for the next round) */
	}
}

long xdg_next_ms(struct srv *s, uint32_t now)
{
	long best = -1;
	struct wmbase *b;
	wl_list_for_each(b, &s->wmbases, link) {
		if (!b->pinging || b->stuck) continue;
		long d = (long)s->ping_stuck_ms - (long)(uint32_t)(now - b->sent_ms);
		if (d < 0) d = 0;
		if (best < 0 || d < best) best = d;
	}
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->close_at) continue;
		long d = (int32_t)(w->close_at - now);
		if (d < 0) d = 0;
		if (best < 0 || d < best) best = d;
	}
	return best;
}

/* The window belongs to an app that does not answer. */
int window_unresponsive(const struct window *w)
{
	if (!w->xs || !w->xs->wm_base) return 0;
	struct wmbase *b = wl_resource_get_user_data(w->xs->wm_base);
	return b ? b->stuck : 0;
}

static const struct xdg_wm_base_interface wm_impl = { wm_destroy_req, wm_create_positioner, wm_get_xdg_surface, wm_pong };

static void wmbase_destroy(struct wl_resource *res)
{
	struct wmbase *b = wl_resource_get_user_data(res);
	struct xdgs *xs;                          /* (when the app disconnects this object can go before its surfaces) */
	wl_list_for_each(xs, &b->srv->xdgss, link) if (xs->wm_base == res) xs->wm_base = NULL;
	wl_list_remove(&b->link);
	free(b);
}

static void wm_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	struct wmbase *b = calloc(1, sizeof *b);
	if (!b) { wl_client_post_no_memory(client); return; }
	b->res = wl_resource_create(client, &xdg_wm_base_interface, MIN(version, 7), id);
	if (!b->res) { free(b); wl_client_post_no_memory(client); return; }
	b->srv = s;
	b->next_ms = seat_now();
	wl_list_insert(&s->wmbases, &b->link);
	wl_resource_set_implementation(b->res, &wm_impl, b, wmbase_destroy);
}

/* ---- xdg-decoration ------------------------------------------------------------------------
   An app may ask who draws its title bar. We do ("server side"), except for an app whose .app file says it draws its own
   top row (titlebar = app, own_top) and that asks to draw its frame itself: then the answer is "client side" (2026-11-21,
   Chromium: told "server side", it leaves out its window buttons, and with titlebar = app we draw none either). GTK 3
   apps (LibreWolf) do not use this protocol; Voidix's own apps ask for server side. */

static void deco_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void deco_answer(struct wl_resource *d)
{
	struct window *w = wl_resource_get_user_data(d);
	int csd = w && w->own_top && w->deco_csd;
	zxdg_toplevel_decoration_v1_send_configure(d, csd ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
	                                               : ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	if (w && w->xs && w->xs->sent_first_configure) window_configure(w, w->cfg_w, w->cfg_h);   /* the answer travels in a configure */
}

static void deco_set_mode(struct wl_client *c, struct wl_resource *r, uint32_t mode)
{
	(void)c;
	if (mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE && mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) {
		wl_resource_post_error(r, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_INVALID_MODE, "unknown decoration mode %u", mode);
		return;
	}
	struct window *w = wl_resource_get_user_data(r);
	if (w) w->deco_csd = mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
	deco_answer(r);
}

static void deco_unset_mode(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct window *w = wl_resource_get_user_data(r);
	if (w) w->deco_csd = 0;                   /* no wish: ours */
	deco_answer(r);
}

static const struct zxdg_toplevel_decoration_v1_interface deco_impl = { deco_destroy_req, deco_set_mode, deco_unset_mode };

static void deco_resource_destroy(struct wl_resource *res)
{
	struct window *w = wl_resource_get_user_data(res);
	if (w && w->deco == res) w->deco = NULL;
}

static void decomgr_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void decomgr_get(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *toplevel)
{
	struct window *w = wl_resource_get_user_data(toplevel);
	if (w->deco) {
		wl_resource_post_error(res, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ALREADY_CONSTRUCTED, "the window already has a decoration object");
		return;
	}
	struct wl_resource *d = wl_resource_create(client, &zxdg_toplevel_decoration_v1_interface, wl_resource_get_version(res), id);
	if (!d) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(d, &deco_impl, w, deco_resource_destroy);
	w->deco = d;
	deco_answer(d);
}

static const struct zxdg_decoration_manager_v1_interface decomgr_impl = { decomgr_destroy_req, decomgr_get };

static void decomgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &zxdg_decoration_manager_v1_interface, MIN(version, 1), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &decomgr_impl, data, NULL);
}

int xdg_init(struct srv *s)
{
	if (!wl_global_create(s->display, &xdg_wm_base_interface, 7, s, wm_bind)) return -1;
	return wl_global_create(s->display, &zxdg_decoration_manager_v1_interface, 1, s, decomgr_bind) ? 0 : -1;
}
