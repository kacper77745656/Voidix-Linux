/* wm.c: window management (milestone 7, step 5): the window's rounded corners
   and, for apps without their own top row, the three buttons as dots over the
   top-left corner; where the pointer is in terms of windows, moving, resizing, snapping to half or the whole
   screen, minimising, maximising, closing, Alt+Tab, Alt+F4 and Windows key +
   arrows. The look is the mock-up's (see BLUEPRINT.md); windows open, close,
   snap and minimise at once (decision: "for now, instant").

   Geometry: w->x, w->y is the top-left corner of the app's window geometry
   (the "content"). Since the look redesign (2026-12-15) there is no frame
   around it: no title strip and no border; the window is its content.
   Floating windows have the look's round corners; maximised (without the
   gap), snapped and full-screen windows have square ones. All numbers here
   are logical pixels unless the name says phys. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "gpu_text.h"
#include "../vkit/vk_grow.h"
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

static int screen_w(const struct srv *s) { return s->out.width / s->out.scale; }
static int screen_h(const struct srv *s) { return s->out.height / s->out.scale; }

static struct rect phys(const struct srv *s, struct rect r)
{
	int k = s->out.scale;
	return (struct rect){ r.x * k, r.y * k, r.w * k, r.h * k };
}

/* One line on stderr when a window changes where it is or what state it is in (the bench reads these). */
static void wm_log(const struct window *w, const char *why)
{
	if (!dbg_on()) return;                    /* window titles do not belong in the system log (review 2026-11) */
	char t[48];
	size_t n = 0;
	for (; w->title[n] && n + 1 < sizeof t; n++) {
		unsigned char ch = (unsigned char)w->title[n];
		t[n] = ch >= 32 && ch < 127 && ch != '"' ? (char)ch : '?';
	}
	t[n] = 0;
	struct rect c = window_content_rect(w);
	const char *st = w->fullscreen ? "fullscreen" : w->maximized ? "maximized" : w->snap == SNAP_LEFT ? "left" : w->snap == SNAP_RIGHT ? "right" : "floating";
	fprintf(stderr, "vcomp: wm %s \"%s\" at %d,%d size %dx%d state=%s%s active=%d\n", why, t, w->x, w->y, c.w, c.h, st,
		w->minimized ? ",minimized" : "", w->srv->active == w);
}

/* ---- the frame's measurements ---------------------------------------------------- */

/* No title strip and no border. The corners: the look's radius (Settings > Personalisation) for a window that
   stands free; square when it fills the screen, the work area or its half. X11 menus and tooltips stay square. */
int window_radius(const struct window *w)
{
	if (w->fullscreen || w->x11_or || w->snap || (w->maximized && !w->srv->look.max_gap)) return 0;
	return look_corner_radius(&w->srv->look);
}

/* Does vcomp draw the window buttons (the three dots) over this window's top-left corner? For an app that has no top row
   of its own ("titlebar = app" in its .app file draws them itself). */
static int window_has_dots(const struct window *w) { return !w->own_top && !w->fullscreen && !w->x11_or; }

struct rect window_content_rect(const struct window *w)
{
	if (!w->xs) return (struct rect){ 0, 0, 0, 0 };
	struct rect g = xdgs_geometry(w->xs);
	return (struct rect){ w->x, w->y, g.w, g.h };
}

struct rect window_frame_rect(const struct window *w) { return window_content_rect(w); }

struct rect window_frame_phys(const struct srv *s, const struct window *w)
{
	if (!w->mapped || w->minimized || !w->xs || !w->surf || !surface_has_picture(w->surf)) return (struct rect){ 0, 0, 0, 0 };
	return phys(s, window_frame_rect(w));
}

/* Repaint the frame where it was and where it is now (nothing if the window is not shown any more). */
void srv_damage_window(struct srv *s, struct window *w)
{
	struct rect now = window_frame_phys(s, w);
	int shadow = window_shadow(w) > 0;
	srv_damage_phys(s, w->shown_shadow ? shadow_rect(s, w->shown) : w->shown);
	srv_damage_phys(s, shadow ? shadow_rect(s, now) : now);
	w->shown = now;
	w->shown_shadow = shadow;
	if (w->xw) xwl_window_changed(w);              /* an X11 window: the X server learns where it is now */
}

int window_corner_phys(const struct srv *s, const struct window *w) { return window_radius(w) * s->out.scale; }

/* Dark windows over each other had no visible edge (2026-12-22). The active window's shadow is deeper. */
float window_shadow(const struct window *w)
{
	if (w->x11_or || w->fullscreen || w->maximized || w->snap != SNAP_NONE) return 0;
	return w->srv->active == w ? 0.72f : 0.50f;
}

void wm_render_shadow(struct srv *s, const struct window *w, struct rect f, float alpha)
{
	int k = s->out.scale;
	if (window_shadow(w) > 0 && !rect_empty(rect_intersect(shadow_rect(s, f), gpu_draw_area(s->gpu))))
		gpu_shadow(s->gpu, f, LOOK_SHADOW_DROP * k, window_corner_phys(s, w), LOOK_SHADOW * k, alpha * window_shadow(w));
}

/* Drawing, hover damage and input must agree on the space reserved by the app. */
static struct rect dots_rect(const struct window *w)
{
	struct rect c = window_content_rect(w);
	int x = w->dot_x ? w->dot_x : LOOK_DOT_X;
	int y = w->dot_y ? w->dot_y : LOOK_TOP / 2;
	int width = 3 * LOOK_DOT_STEP;
	return (struct rect){ c.x + MAX(0, MIN(x - LOOK_DOT_STEP / 2, c.w - width)),
	                      c.y + MAX(0, MIN(y - LOOK_DOT_STEP / 2, c.h - LOOK_DOT_STEP)),
	                      width, LOOK_DOT_STEP };
}

static void button_rects(const struct window *w, struct rect out[3])
{
	struct rect r = dots_rect(w);
	static const int zone_dot[3] = { LOOK_DOT_MIN, LOOK_DOT_MAX, LOOK_DOT_CLOSE };
	for (int i = 0; i < 3; i++)
		out[i] = (struct rect){ r.x + zone_dot[i] * LOOK_DOT_STEP, r.y, LOOK_DOT_STEP, LOOK_DOT_STEP };
}

static void damage_logical(struct srv *s, struct rect r) { srv_damage_phys(s, phys(s, r)); }

static void damage_button(struct srv *s, const struct window *w, int zone)
{
	if (zone < Z_BTN_MIN || zone > Z_BTN_CLOSE || !w || !w->mapped || w->minimized) return;
	if (!window_has_dots(w)) return;
	struct rect br[3];
	button_rects(w, br);
	/* (symbols on hover: all three change when the pointer comes onto or leaves any of them) */
	if (s->look.symbols == LOOK_SYM_HOVER) for (int i = 0; i < 3; i++) damage_logical(s, br[i]);
	else damage_logical(s, br[zone - Z_BTN_MIN]);
}

void window_title_changed(struct window *w) { srv_changed(w->srv); }        /* no title is drawn: only the pill shows it */

/* The dots are the set's colours on the active window and grey on the others. */
void window_focus_changed(struct window *w)
{
	if (!w || !w->mapped || w->minimized || !w->xs || !w->surf || !surface_has_picture(w->surf)) return;
	if (window_shadow(w) > 0) srv_damage_phys(w->srv, shadow_rect(w->srv, window_frame_phys(w->srv, w)));   /* (its shadow and edge change too) */
	else if (window_has_dots(w)) damage_logical(w->srv, dots_rect(w));
}

/* ---- painting -------------------------------------------------------------------- */

static void fill(struct srv *s, struct rect r, uint32_t rgb)
{
	gpu_fill(s->gpu, r, rgb, 1.0f);
}

/* A square outline `stroke` pixels wide (the snap preview). */
static void outline(struct srv *s, struct rect r, int stroke, uint32_t rgb)
{
	fill(s, (struct rect){ r.x, r.y, r.w, stroke }, rgb);
	fill(s, (struct rect){ r.x, r.y + r.h - stroke, r.w, stroke }, rgb);
	fill(s, (struct rect){ r.x, r.y + stroke, stroke, r.h - 2 * stroke }, rgb);
	fill(s, (struct rect){ r.x + r.w - stroke, r.y + stroke, stroke, r.h - 2 * stroke }, rgb);
}

/* Four equal round corners (the Alt+Tab list). */
static void rbox(struct srv *s, struct rect r, uint32_t rgb, int radius)
{
	gpu_rrect(s->gpu, r, rgb, 1.0f, radius, radius, radius, radius);
}

/* The three dots over the top-left corner: plain round, no symbols; Settings can turn
   symbols on, always or while the pointer is on one of them. */
static void paint_dots(struct srv *s, const struct window *w)
{
	struct wm *m = &s->wm;
	int sc = s->out.scale, d = LOOK_DOT_D * sc, focused = s->active == w;
	struct rect br[3];
	button_rects(w, br);
	static const int zone_dot[3] = { LOOK_DOT_MIN, LOOK_DOT_MAX, LOOK_DOT_CLOSE };
	int any = m->hover_win == w && m->btn_hover >= Z_BTN_MIN && m->btn_hover < Z_BTN_MIN + 3;
	for (int i = 0; i < 3; i++) {
		int zone = Z_BTN_MIN + i;
		struct rect b = phys(s, br[i]);
		int hover = m->hover_win == w && m->btn_hover == zone && (m->mode == WM_IDLE || (m->mode == WM_PRESS_BTN && m->btn_down == zone));
		int down = m->mode == WM_PRESS_BTN && m->grab == w && m->btn_down == zone && m->btn_hover == zone && m->hover_win == w;
		int cx = b.x + b.w / 2, cy = b.y + b.h / 2;
		uint32_t col = look_dot_colour(&s->look, zone_dot[i], focused, hover, down);
		gpu_rrect(s->gpu, (struct rect){ cx - d / 2, cy - d / 2, d, d }, col, 1.0f, d / 2, d / 2, d / 2, d / 2);
		if (look_symbols_on(&s->look, any)) {
			float l[2][4];
			int n = look_dot_symbol(zone_dot[i], l);
			for (int k = 0; k < n; k++)
				gpu_line(s->gpu, cx + l[k][0] * sc, cy + l[k][1] * sc, cx + l[k][2] * sc, cy + l[k][3] * sc, LOOK_SYM_THICK * sc,
				         look_symbol_colour(col), 1.0f);
		}
	}
}

void wm_render_window(struct srv *s, struct window *w)
{
	if (!w->mapped || w->minimized || !w->xs || !w->surf || !surface_has_picture(w->surf)) return;
	struct rect F = window_frame_phys(s, w), area = gpu_draw_area(s->gpu);
	/* Nothing of it is drawn where this frame does not draw (desktop review item 7). */
	if (rect_empty(rect_intersect(F, area))) return;
	/* Behind the app's picture: only needed where the picture might not cover the window (transparent, or smaller). An app
	   with its own top row draws all of it. */
	if (!w->own_top) {
		struct rect pr = surface_phys_rect(s, w->surf);
		int covered = !w->surf->has_alpha && pr.x <= F.x && pr.y <= F.y && pr.x + pr.w >= F.x + F.w && pr.y + pr.h >= F.y + F.h;
		int r = window_corner_phys(s, w);
		if (!covered) gpu_rrect(s->gpu, F, COL_BODY, 1.0f, r, r, r, r);
	}
}

/* The dots go over the app's picture, so they are drawn after it (srv_render_window_plain, anim.c). */
void wm_render_dots(struct srv *s, struct window *w)
{
	if (!w->mapped || w->minimized || !w->xs || !w->surf || !surface_has_picture(w->surf)) return;
	/* A single physical pixel of light inside the edge of a window that stands free. */
	if (window_shadow(w) > 0) {
		struct rect f = window_frame_phys(s, w);
		if (!rect_empty(rect_intersect(f, gpu_draw_area(s->gpu)))) gpu_rim(s->gpu, f, window_corner_phys(s, w), s->active == w ? 0.26f : 0.15f);
	}
	if (!window_has_dots(w)) return;
	struct rect D = phys(s, dots_rect(w));
	if (rect_empty(rect_intersect(D, gpu_draw_area(s->gpu)))) return;
	paint_dots(s, w);
}

/* ---- the overlays: snap preview and the Alt+Tab list --------------------------------- */

/* ---- two snapped windows: the seam between them can be dragged ----------- */

#define DIV_HALF 4                      /* the grab strip is this wide on each side of the seam (logical px) */

/* Width of the left snapped window: the dragged seam's place when there is one (and both halves keep room), else half. */
static int snap_left_w(const struct srv *s, int use_split)
{
	int w = s->work.w, sp = s->wm.split;
	if (use_split && sp >= FR_MIN_W && w - sp >= FR_MIN_W) return sp;
	return w / 2;
}

/* Is a window other than `excl` snapped to `side`? (Minimised ones count: they come back to that place.) */
static int has_snapped(const struct srv *s, int side, const struct window *excl)
{
	const struct window *w;
	wl_list_for_each(w, &s->windows, link)
		if (w != excl && w->mapped && w->snap == side && !w->maximized && !w->fullscreen) return 1;
	return 0;
}

/* The topmost visible window on each side of the seam. Returns 1 only when there is one on each side. */
static int snap_pair(struct srv *s, struct window **l, struct window **r)
{
	*l = *r = NULL;
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->mapped || w->minimized || !w->surf || !w->xs || !w->snap || w->maximized || w->fullscreen) continue;
		if (w->snap == SNAP_LEFT && !*l) *l = w;
		else if (w->snap == SNAP_RIGHT && !*r) *r = w;
	}
	return *l && *r;
}

static struct rect snap_rect(const struct srv *s, int cand)
{
	struct rect k = s->work;
	if (cand == 1 || cand == 2) {
		int lw = snap_left_w(s, has_snapped(s, cand == 1 ? SNAP_RIGHT : SNAP_LEFT, s->wm.grab));
		if (cand == 1) return (struct rect){ k.x, k.y, lw, k.h };
		return (struct rect){ k.x + lw, k.y, k.w - lw, k.h };
	}
	return k;
}

#define ALT_ITEM_W 200
#define ALT_ITEM_H 56
#define ALT_GAP LOOK_GAP
#define ALT_PAD LOOK_INSET

/* The Alt+Tab list: the visible entries and the panel, in logical pixels. */
static void alt_layout(const struct srv *s, struct rect *panel, int *first, int *nvis)
{
	const struct wm *m = &s->wm;
	int fit = (screen_w(s) - 64 - 2 * ALT_PAD + ALT_GAP) / (ALT_ITEM_W + ALT_GAP);
	if (fit < 1) fit = 1;
	int n = m->alt_n;
	*nvis = MIN(n, fit);
	int f = m->alt_sel - *nvis / 2;
	if (f > n - *nvis) f = n - *nvis;
	if (f < 0) f = 0;
	*first = f;
	int w = *nvis * ALT_ITEM_W + (*nvis - 1) * ALT_GAP + 2 * ALT_PAD, h = ALT_ITEM_H + 2 * ALT_PAD;
	*panel = (struct rect){ (screen_w(s) - w) / 2, (screen_h(s) - h) / 2, w, h };
}

static void damage_overlays(struct srv *s)
{
	struct wm *m = &s->wm;
	if (m->alt_active && m->alt_n) {
		struct rect panel;
		int f, n;
		alt_layout(s, &panel, &f, &n);
		damage_logical(s, panel);
	}
	if (m->snap_cand) damage_logical(s, snap_rect(s, m->snap_cand));
}

static const char *window_label(const struct window *w)
{
	return w->title[0] ? w->title : w->app_id[0] ? w->app_id : "Untitled";
}

void wm_render_overlays(struct srv *s)
{
	struct wm *m = &s->wm;
	int sc = s->out.scale;
	if (m->snap_cand && m->mode == WM_MOVE && m->moved) {
		struct rect o = snap_rect(s, m->snap_cand);
		o.x += 4; o.y += 4; o.w -= 8; o.h -= 8;
		outline(s, phys(s, o), sc, s->look.accent);
	}
	if (m->alt_active && m->alt_n) {
		struct rect panel;
		int first, nvis;
		alt_layout(s, &panel, &first, &nvis);
		struct rect pp = phys(s, panel);
		rbox(s, pp, COL_BORDER, 12 * sc);
		rbox(s, (struct rect){ pp.x + 1, pp.y + 1, pp.w - 2, pp.h - 2 }, s->look.menus, 12 * sc - 1);
		for (int i = 0; i < nvis; i++) {
			struct window *w = m->alt_list[first + i];
			struct rect item = phys(s, (struct rect){ panel.x + ALT_PAD + i * (ALT_ITEM_W + ALT_GAP), panel.y + ALT_PAD, ALT_ITEM_W, ALT_ITEM_H });
			int sel = first + i == m->alt_sel;
			if (sel) {
				rbox(s, item, s->look.accent, 10 * sc);
				rbox(s, (struct rect){ item.x + sc, item.y + sc, item.w - 2 * sc, item.h - 2 * sc }, COL_SELECT, 9 * sc);
			}
			struct rect icon = { item.x + 12 * sc, item.y + 12 * sc, 32 * sc, 32 * sc };
			rbox(s, icon, COL_TILE, 8 * sc);
			if (!s->wm.text) continue;
			const char *label = window_label(w);
			char letter[8] = { 0 };
			size_t n = 1;
			unsigned char c0 = (unsigned char)label[0];
			if (c0 >= 0xf0) n = 4; else if (c0 >= 0xe0) n = 3; else if (c0 >= 0xc0) n = 2;
			if (strnlen(label, 4) >= n) memcpy(letter, label, n);
			if (letter[0] >= 'a' && letter[0] <= 'z') letter[0] -= 32;
			int lpx = 15 * sc, lwid = text_width(s->wm.text, TEXT_SEMIBOLD, lpx, letter);
			struct rect screen = { 0, 0, s->out.width, s->out.height };
			gpu_text(s->gpu, s->wm.text, TEXT_SEMIBOLD, lpx, icon.x + (icon.w - lwid) / 2, icon.y + text_baseline(s->wm.text, TEXT_SEMIBOLD, lpx, icon.h), letter, COL_TEXT, 1.0f, screen, icon.w);
			uint32_t col = w->minimized ? LOOK_DISABLED : sel ? COL_TEXT : COL_TEXT_IDLE;
			int px = 13 * sc, tx = item.x + 56 * sc;
			gpu_text(s->gpu, s->wm.text, TEXT_REGULAR, px, tx, item.y + text_baseline(s->wm.text, TEXT_REGULAR, px, item.h), label, col, 1.0f, screen, item.w - 56 * sc - 12 * sc);
		}
	}
}

/* ---- window states: maximised, snapped, full screen, restore ------------------------------ */

/* Where the content goes in the current state, and how big it is. Returns 0 for a plain floating window. */
static int layout_target(const struct window *w, int *x, int *y, int *cw, int *ch)
{
	const struct srv *s = w->srv;
	struct rect k = s->work;
	if (w->fullscreen) { *x = 0; *y = 0; *cw = screen_w(s); *ch = screen_h(s); return 1; }
	if (w->maximized) {                     /* "Maximise style" in Settings: the whole work area, or a small gap around it */
		int g = s->look.max_gap ? LOOK_MAX_GAP : 0;
		if (look_autohide(&s->look)) k.h = screen_h(s) - k.y;   /* auto-hide: down to the bottom edge, under the pill or bar */
		*x = k.x + g; *y = k.y + g; *cw = k.w - 2 * g; *ch = k.h - 2 * g;
		return 1;
	}
	if (w->snap) {
		int lw = snap_left_w(s, 1);
		*x = w->snap == SNAP_LEFT ? k.x : k.x + lw;
		*y = k.y;
		*cw = w->snap == SNAP_LEFT ? lw : k.w - lw;
		*ch = k.h;
		return 1;
	}
	return 0;
}

static int in_state(const struct window *w) { return w->maximized || w->fullscreen || w->snap; }

/* Remember where a floating window is, before it changes state. */
static void save_restore(struct window *w)
{
	if (in_state(w) || w->restore_set) return;
	struct rect g = w->xs ? xdgs_geometry(w->xs) : (struct rect){ 0, 0, 0, 0 };
	w->rx = w->x; w->ry = w->y;
	w->restore_w = g.w; w->restore_h = g.h;
	w->restore_set = 1;
}

/* Ask the app for a size; before the first configure it is only remembered (the first configure carries it). */
static void request_size(struct window *w, int cw, int ch)
{
	if (w->xs && w->xs->sent_first_configure) window_configure(w, cw, ch);
	else { w->cfg_w = cw; w->cfg_h = ch; }
}

static void set_position(struct window *w, int x, int y)
{
	struct srv *s = w->srv;
	if (x == w->x && y == w->y) return;
	if (w->mapped) window_dismiss_popups(w);
	w->x = x; w->y = y;
	if (w->mapped) srv_damage_window(s, w);
}

void window_layout(struct window *w, int send_configure)
{
	int x, y, cw, ch;
	if (!layout_target(w, &x, &y, &cw, &ch)) return;
	set_position(w, x, y);
	if (send_configure) request_size(w, cw, ch);
	else { w->cfg_w = cw; w->cfg_h = ch; }
}

/* A floating window must keep enough of its top (its own top row, or the dots) on the screen to be grabbed. */
static void clamp_visible(const struct window *w, int *x, int *y, int cw, int cheight)
{
	const struct srv *s = w->srv;
	int lw = screen_w(s), lh = screen_h(s), grab = 40;
	(void)cheight;
	if (*x > lw - 80) *x = lw - 80;
	if (*x < 80 - cw) *x = 80 - cw;
	if (*y > lh - grab - 8) *y = lh - grab - 8;
	if (*y < s->work.y) *y = s->work.y;
}

/* The state flags are already cleared: put the window back where and how big it was. */
static void restore_geometry(struct window *w)
{
	if (w->restore_set) {
		int x = w->rx, y = w->ry;
		clamp_visible(w, &x, &y, w->restore_w, w->restore_h);
		set_position(w, x, y);
		request_size(w, w->restore_w, w->restore_h);
		w->restore_set = 0;
	} else {                                            /* (it opened maximised: centred at the size the app picks) */
		if (w->mapped) srv_damage_window(w->srv, w);
		w->place_pending = 1;
		request_size(w, 0, 0);
	}
	if (w->mapped) srv_damage_window(w->srv, w);
	srv_changed(w->srv);
	wm_log(w, "restore");
}

void window_restore(struct window *w)
{
	if (!in_state(w)) return;
	anim_window_change(w);
	w->maximized = w->fullscreen = 0;
	w->snap = SNAP_NONE;
	restore_geometry(w);
}

void window_set_maximized(struct window *w, int on)
{
	if (on && w->game) { window_set_fullscreen(w, 1); return; }   /* (nothing of ours over the game's own corners) */
	if (on) {
		if (w->maximized) return;
		anim_window_change(w);
		save_restore(w);
		w->maximized = 1;
		w->snap = SNAP_NONE;
		window_layout(w, 1);
	} else {
		if (!w->maximized) return;
		anim_window_change(w);
		w->maximized = 0;
		if (in_state(w)) window_layout(w, 1);
		else restore_geometry(w);
		if (w->mapped) srv_damage_window(w->srv, w);
		srv_changed(w->srv);
		return;
	}
	if (w->mapped) srv_damage_window(w->srv, w);
	srv_changed(w->srv);
	wm_log(w, "maximize");
}

void window_set_fullscreen(struct window *w, int on)
{
	if (on) {
		if (w->fullscreen) return;
		anim_window_change(w);
		save_restore(w);
		w->fullscreen = 1;
		window_layout(w, 1);
		if (w->mapped) window_raise(w);
		wm_log(w, "fullscreen");
	} else {
		if (!w->fullscreen) return;
		anim_window_change(w);
		w->fullscreen = 0;
		if (in_state(w)) window_layout(w, 1);
		else restore_geometry(w);
		if (w->mapped) srv_damage_window(w->srv, w);
		srv_changed(w->srv);
		return;
	}
	if (w->mapped) srv_damage_window(w->srv, w);
	srv_changed(w->srv);
}

/* A game's window that fills the area we leave to windows is meant to be the whole screen: until 2026-12-28 our dots lay on
   Terraria's inventory (a click there closed the game) and the dock on its Settings button. */
void window_game_check(struct window *w)
{
	if (!w->game || !w->mapped || w->fullscreen || w->snap || !w->xs) return;
	struct rect g = xdgs_geometry(w->xs), a = w->srv->work;
	if (w->maximized || (g.w >= a.w && g.h >= a.h)) window_set_fullscreen(w, 1);
}

/* Windows+Down on a game that has the whole screen: a window again, three quarters of the screen if it never was a smaller one. */
static void game_to_window(struct window *w)
{
	struct rect a = w->srv->work;
	if (!w->restore_set || w->restore_w <= 0 || (w->restore_w >= a.w && w->restore_h >= a.h)) {
		w->restore_w = a.w * 3 / 4; w->restore_h = a.h * 3 / 4;
		w->rx = a.x + (a.w - w->restore_w) / 2; w->ry = a.y + (a.h - w->restore_h) / 2;
		w->restore_set = 1;
	}
	window_restore(w);
}

void window_snap(struct window *w, int side)
{
	if (w->fullscreen) return;
	if (w->snap == side && !w->maximized) return;
	/* A seam dragged earlier only counts while there is a window on the other side to share the screen with. */
	if (!has_snapped(w->srv, side == SNAP_LEFT ? SNAP_RIGHT : SNAP_LEFT, w)) w->srv->wm.split = 0;
	anim_window_change(w);
	save_restore(w);
	w->maximized = 0;
	w->snap = side;
	window_layout(w, 1);
	if (w->mapped) srv_damage_window(w->srv, w);
	srv_changed(w->srv);
	wm_log(w, "snap");
}

/* ---- minimise, activate, close ------------------------------------------------------------- */

void window_minimize(struct window *w)
{
	struct srv *s = w->srv;
	if (!w->mapped || w->minimized) return;
	window_dismiss_popups(w);
	anim_window_minimise(w);
	w->minimized = 1;
	srv_damage_window(s, w);
	if (w->linked) {                          /* to the bottom of the stack: the next window to switch to is the one above */
		wl_list_remove(&w->link);
		wl_list_insert(s->windows.prev, &w->link);
	}
	wm_window_gone(s, w);
	int was_active = s->active == w;
	if (was_active) s->active = NULL;
	if (was_active || !w->xw) window_configure(w, w->cfg_w, w->cfg_h);   /* no longer the active one; suspended (not X11) */
	if (was_active) {
		struct window *next = NULL, *c;
		wl_list_for_each(c, &s->windows, link) if (c->mapped && c->surf && !c->minimized) { next = c; break; }
		if (next) seat_focus_window(s, next);
		else seat_set_kb_focus(s, NULL);
	}
	seat_repick(s, seat_now());
	srv_changed(s);
	wm_log(w, "minimize");
}

/* ---- minimised windows let their picture go ----------------------------------------------------------------------------------
   Our own apps let
   theirs go when they are told they are suspended (vwin.c); vcomp lets its copy go too and keeps a small one for the shell's
   previews (panel_thumb_make). Brought back, the window comes up when the app's new picture has come (WAKE_MS at most: then
   with the small copy stretched until it comes). Only our own apps: an app of others need not draw again when it is shown. */
#define WAKE_MS 400

void window_thumb_free(struct window *w)
{
	if (w->thumb && w->srv->gpu) gpu_texture_free(w->thumb);
	w->thumb = 0;
	w->thumb_w = w->thumb_h = 0;
}

static int can_let_go(const struct window *w)
{
	const struct surface *sf = w->surf;
	return w->mapped && w->minimized && !w->wake_at && w->res && !w->xw && sf && sf->shm && !sf->dbuf && !sf->pix && sf->tex &&
	       w->srv->gpu && wl_resource_get_version(w->res) >= XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION && srv_client_ours(sf->client);
}

static void activate_now(struct window *w);

/* Every round (srv_tick): a minimised window's picture is let go (also a picture the app sent before it heard it was
   minimised); one being brought back comes up; the small copy goes once the full picture is back. */
void wm_wake_tick(struct srv *s, uint32_t now)
{
	struct window *w, *tmp;
	wl_list_for_each_safe(w, tmp, &s->windows, link) {
		if (w->wake_at) {
			if (w->mapped && w->surf && !w->surf->tex && (int32_t)(now - w->wake_at) < 0) continue;   /* its picture is not here yet */
			w->wake_at = 0;
			if (w->mapped && w->surf && w->minimized) activate_now(w);
		} else if (can_let_go(w)) {
			panel_thumb_make(s, w);
			if (w->thumb) surface_let_go_texture(w->surf);      /* (no small copy: the full one stays) */
		} else if (w->thumb && !w->minimized && w->surf && w->surf->tex) window_thumb_free(w);
	}
}

long wm_wake_next_ms(struct srv *s, uint32_t now)
{
	long best = -1;
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->wake_at) continue;
		long d = (int32_t)(w->wake_at - now);
		if (d < 0) d = 0;
		if (best < 0 || d < best) best = d;
	}
	return best;
}

void window_activate(struct window *w)
{
	struct srv *s = w->srv;
	if (!w->mapped || !w->surf) return;
	if (w->wake_at) return;                          /* already being brought back */
	if (w->minimized && w->thumb && !w->surf->tex && !w->xw) {
		/* Its picture was let go: the app is told it is no longer suspended (and thawed, apps.c) and draws it again. */
		w->wake_at = seat_now() + WAKE_MS;
		if (!w->wake_at) w->wake_at = 1;
		window_configure(w, w->cfg_w, w->cfg_h);
		srv_changed(s);
		return;
	}
	activate_now(w);
}

static void activate_now(struct window *w)
{
	struct srv *s = w->srv;
	int was_min = w->minimized;
	if (w->minimized) {
		w->minimized = 0;
		if (w->linked) { wl_list_remove(&w->link); wl_list_insert(&s->windows, &w->link); }
		srv_damage_window(s, w);
		anim_window_restore(w);
		if (!w->surf->entered) surface_send_enter(s, w->surf);
	}
	window_raise(w);
	if (was_min && s->active == w && !w->xw) window_configure(w, w->cfg_w, w->cfg_h);   /* (focus would not configure it): not suspended */
	seat_focus_window(s, w);
	seat_repick(s, seat_now());
	srv_changed(s);
	wm_log(w, "activate");
}

/* The close button, Alt+F4 and the shell's close all end up here. The app is asked to close the window (and pinged). If it
   has not answered within 5 seconds (a game: 20), it is ended. */
void window_close(struct window *w)
{
	if (w->xw) {                                      /* an X11 window: asked through the X server */
		xwl_close(w);
		w->close_at = seat_now() + (w->game ? 20000 : 5000);   /* (a game may be saving its world and answer late) */
		if (!w->close_at) w->close_at = 1;
		return;
	}
	struct wl_client *c = w->res ? wl_resource_get_client(w->res) : NULL;
	if (!c) return;
	apps_closing(c);                                  /* a frozen app is thawed so it can close */
	window_send_close(w);
	xdg_ping_client(w->srv, c, 1);
	w->close_at = seat_now() + 5000;
	if (!w->close_at) w->close_at = 1;
}

/* End the app of a window that did not answer after it was asked to close. */
void window_end_app(struct window *w)
{
	if (w->xw) { xwl_end_app(w); return; }
	struct wl_client *c = w->res ? wl_resource_get_client(w->res) : NULL;
	if (!c) return;
	struct srv *s = w->srv;
	pid_t pid = 0;
	uid_t uid;
	gid_t gid;
	wl_client_get_credentials(c, &pid, &uid, &gid);
	fprintf(stderr, "vcomp: ending an app (process %d): asked to close, it did not answer within 5 s\n", (int)pid);
	dbg("ending app pid %d: it did not answer within 5 s of being asked to close \"%.60s\"", (int)pid, w->title);
	if (pid > 1 && pid != getpid() && kill(pid, SIGKILL))
		fprintf(stderr, "vcomp: cannot end process %d: %s; cutting its connection instead\n", (int)pid, strerror(errno));
	srv_client_destroy(s, c);                         /* its windows go now, not when the process has been cleaned up (w is gone) */
	srv_changed(s);
}

/* ---- pointer: where it is, and what it does ------------------------------------------------- */

struct hit wm_hit(struct srv *s, double lx, double ly)
{
	struct hit h = { .zone = Z_NONE };
	if (panel_hit(s, lx, ly, &h)) return h;                  /* the desktop shell is above everything */
	struct popup *p;
	wl_list_for_each(p, &s->popups, link) {                 /* topmost first */
		if (!p->mapped || !p->surf || !p->xs) continue;
		struct rect g = xdgs_geometry(p->xs);
		int gx, gy;
		popup_global_origin(p, &gx, &gy);
		if (lx >= gx && ly >= gy && lx < gx + g.w && ly < gy + g.h) {
			int ox, oy;
			surface_origin(s, p->surf, &ox, &oy);
			h.zone = Z_CONTENT; h.surf = p->surf; h.win = surface_window(p->surf);
			h.sx = lx - ox; h.sy = ly - oy;
			double tx, ty;
			struct surface *t = sub_pick(s, p->surf, lx, ly, &tx, &ty);       /* a subsurface of the popup may be under the pointer */
			if (t) { h.surf = t; h.sx = tx; h.sy = ty; }
			return h;
		}
	}
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->mapped || w->minimized || !w->surf || !w->xs) continue;
		struct rect f = window_frame_rect(w), c = f;
		int fixed = w->max_w > 0 && w->max_h > 0 && w->min_w == w->max_w && w->min_h == w->max_h;
		int resizable = !in_state(w) && !fixed;
		int m = resizable ? FR_RESIZE_MARGIN : 0;
		if (lx < f.x - m || ly < f.y - m || lx >= f.x + f.w + m || ly >= f.y + f.h + m) continue;
		h.win = w;
		if (w->snap && !w->maximized && !w->fullscreen) {            /* the seam of two snapped windows: a strip on each side of it */
			struct window *sl, *sr;
			if (snap_pair(s, &sl, &sr) && ((w == sl && lx >= f.x + f.w - DIV_HALF) || (w == sr && lx < f.x + DIV_HALF))) {
				h.zone = Z_DIVIDER;
				return h;
			}
		}
		if (window_has_dots(w)) {                                  /* the dots are over the app's corner: ours */
			struct rect br[3];
			button_rects(w, br);
			for (int i = 0; i < 3; i++)
				if (lx >= br[i].x && ly >= br[i].y && lx < br[i].x + br[i].w && ly < br[i].y + br[i].h) { h.zone = Z_BTN_MIN + i; return h; }
		}
		if (lx >= c.x && ly >= c.y && lx < c.x + c.w && ly < c.y + c.h) {
			int ox, oy;
			surface_origin(s, w->surf, &ox, &oy);
			h.zone = Z_CONTENT; h.surf = w->surf; h.sx = lx - ox; h.sy = ly - oy;
			double tx, ty;
			struct surface *t = sub_pick(s, w->surf, lx, ly, &tx, &ty);       /* the topmost part of the window that takes input here */
			if (t) { h.surf = t; h.sx = tx; h.sy = ty; }
			return h;
		}
		if (!resizable) { h.zone = Z_NONE; return h; }
		int left = lx < f.x, right = lx >= f.x + f.w;            /* just outside its edges: resizing */
		int top = ly < f.y, bottom = ly >= f.y + f.h;
		if ((left || right) && !(top || bottom)) {
			if (ly < f.y + FR_RESIZE_CORNER) top = 1;
			else if (ly >= f.y + f.h - FR_RESIZE_CORNER) bottom = 1;
		} else if ((top || bottom) && !(left || right)) {
			if (lx < f.x + FR_RESIZE_CORNER) left = 1;
			else if (lx >= f.x + f.w - FR_RESIZE_CORNER) right = 1;
		}
		h.zone = Z_RESIZE;
		h.edges = (top ? 1u : 0) | (bottom ? 2u : 0) | (left ? 4u : 0) | (right ? 8u : 0);
		return h;
	}
	return h;
}

static int cursor_for_edges(uint32_t e)
{
	int t = e & 1, b = e & 2, l = e & 4, r = e & 8;
	if ((t && l) || (b && r)) return CUR_NWSE;
	if ((t && r) || (b && l)) return CUR_NESW;
	if (l || r) return CUR_EW;
	if (t || b) return CUR_NS;
	return CUR_ARROW;
}

int srv_cursor_kind(const struct srv *s)
{
	if (hold_locked(s)) return CUR_NONE;
	if (s->seat.cursor_off && s->seat.ptr_focus && !s->seat.wm_grab && s->wm.cursor == CUR_ARROW) return CUR_NONE;
	return s->wm.cursor;
}

void wm_hover(struct srv *s, const struct hit *h)
{
	struct wm *m = &s->wm;
	if (m->mode != WM_IDLE) return;
	struct window *w = h->zone >= Z_TITLE ? h->win : NULL;
	int zone = h->zone >= Z_BTN_MIN && h->zone <= Z_BTN_CLOSE ? h->zone : Z_NONE;
	if (w != m->hover_win || zone != m->btn_hover) {
		damage_button(s, m->hover_win, m->btn_hover);
		m->hover_win = w;
		m->btn_hover = zone;
		damage_button(s, w, zone);
		srv_changed(s);
	}
	int kind = h->zone == Z_RESIZE ? cursor_for_edges(h->edges) : h->zone == Z_DIVIDER ? CUR_EW : CUR_ARROW;
	if (kind != m->cursor) { m->cursor = kind; srv_changed(s); }
}

static void begin_grab(struct srv *s, struct window *w, enum wm_mode mode, unsigned button)
{
	struct wm *m = &s->wm;
	struct seat *st = &s->seat;
	window_dismiss_popups(w);
	m->mode = mode;
	m->grab = w;
	m->gx = st->px; m->gy = st->py;
	struct rect c = window_content_rect(w);
	m->ox = c.x; m->oy = c.y; m->ow = c.w; m->oh = c.h;
	m->moved = 0;
	m->snap_cand = 0;
	st->wm_grab = button;
	st->buttons_down = 0;
	seat_pointer_leave(s);                      /* an app that was under the pointer is told it left */
}

static void end_grab(struct srv *s)
{
	struct wm *m = &s->wm;
	m->mode = WM_IDLE;
	m->grab = NULL;
	m->btn_down = Z_NONE;
	s->seat.wm_grab = 0;
}

/* While the seam is dragged each app is asked for its new width, one configure at a time (like resize_pump). */
static void divider_pump(struct srv *s)
{
	if (s->wm.mode != WM_DIVIDER) return;
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->mapped || w->minimized || !w->snap || !w->xs) continue;
		if (w->xs->nserials || !w->xs->sent_first_configure) continue;     /* the last configure has not been answered yet */
		int x, y, cw, ch;
		if (layout_target(w, &x, &y, &cw, &ch) && (cw != w->cfg_w || ch != w->cfg_h)) window_configure(w, cw, ch);
	}
}

/* Move the seam so the left window is `want` wide, as far as both windows' size limits allow. */
static void divider_move(struct srv *s, int want)
{
	struct window *l, *r;
	if (!snap_pair(s, &l, &r)) return;
	int kw = s->work.w;
	int lo = MAX(MAX(l->min_w, FR_MIN_W), kw - (r->max_w > 0 ? r->max_w : kw));
	int hi = MIN(l->max_w > 0 ? l->max_w : kw, kw - MAX(r->min_w, FR_MIN_W));
	if (lo > hi) return;                                  /* the two cannot share this screen: leave it */
	want = MIN(MAX(want, lo), hi);
	if (want == snap_left_w(s, 1)) return;
	s->wm.split = want;
	divider_pump(s);
}

/* The seam drag is over (or the window that held it is gone): the apps get their final size, without "resizing". */
static void divider_done(struct srv *s, const struct window *gone)
{
	struct window *o;
	wl_list_for_each(o, &s->windows, link)
		if (o != gone && o->snap && o->resizing) {
			o->resizing = 0;
			if (o->mapped) window_layout(o, 1);
		}
}

static void divider_press(struct srv *s, struct window *w, unsigned code)
{
	struct wm *m = &s->wm;
	struct window *l, *r;
	if (code != BTN_LEFT || !snap_pair(s, &l, &r)) { begin_grab(s, w, WM_IDLE, code); return; }
	uint32_t now = seat_now();
	int dbl = m->last_click_win == w && now - m->last_click_ms < 400 &&
	          fabs(s->seat.px - m->last_click_x) <= 4 && fabs(s->seat.py - m->last_click_y) <= 4;
	if (dbl) {                                            /* a double click puts the seam back in the middle */
		m->last_click_win = NULL;
		begin_grab(s, w, WM_IDLE, code);
		if (m->split) {
			m->split = 0;
			anim_window_change(l);
			anim_window_change(r);
			window_layout(l, 1);
			window_layout(r, 1);
		}
		return;
	}
	m->last_click_win = w; m->last_click_ms = now;
	m->last_click_x = s->seat.px; m->last_click_y = s->seat.py;
	begin_grab(s, w, WM_DIVIDER, code);
	m->split0 = snap_left_w(s, 1);
	m->cursor = CUR_EW;
	l->resizing = r->resizing = 1;
}

static void toggle_maximize(struct window *w)
{
	if (w->maximized || w->snap) window_restore(w);
	else window_set_maximized(w, 1);
}

int wm_pointer_press(struct srv *s, const struct hit *h, unsigned code)
{
	struct wm *m = &s->wm;
	struct window *w = h->win;
	if (!w || h->zone == Z_NONE || h->zone == Z_CONTENT) return 0;
	if (h->zone == Z_DIVIDER) { divider_press(s, w, code); srv_changed(s); return 1; }
	if (s->active != w || w->minimized) window_activate(w);
	if (code != BTN_LEFT) { begin_grab(s, w, WM_IDLE, code); return 1; }          /* other buttons: taken, nothing happens */
	switch (h->zone) {
	case Z_TITLE: {
		uint32_t now = seat_now();
		int dbl = m->last_click_win == w && now - m->last_click_ms < 400 &&
		          fabs(s->seat.px - m->last_click_x) <= 4 && fabs(s->seat.py - m->last_click_y) <= 4;
		if (dbl) {
			m->last_click_win = NULL;
			begin_grab(s, w, WM_IDLE, code);
			toggle_maximize(w);
		} else {
			m->last_click_win = w; m->last_click_ms = now;
			m->last_click_x = s->seat.px; m->last_click_y = s->seat.py;
			begin_grab(s, w, WM_PRESS_TITLE, code);
		}
		break;
	}
	case Z_BTN_MIN: case Z_BTN_MAX: case Z_BTN_CLOSE:
		/* The title-bar buttons act the moment they are pressed; the grab only takes the release. */
		begin_grab(s, w, WM_IDLE, code);
		if (h->zone == Z_BTN_MIN) window_minimize(w);
		else if (h->zone == Z_BTN_MAX) toggle_maximize(w);
		else window_close(w);
		break;
	case Z_RESIZE:
		wm_start_resize(s, w, h->edges);
		if (m->mode != WM_RESIZE) return 0;
		break;
	default:
		return 0;
	}
	srv_changed(s);
	return 1;
}

void wm_start_move(struct srv *s, struct window *w)
{
	struct wm *m = &s->wm;
	if (m->mode != WM_IDLE || !w->mapped || w->minimized || w->fullscreen) return;
	begin_grab(s, w, WM_MOVE, s->seat.last_button ? s->seat.last_button : BTN_LEFT);
	/* From where the button was pressed: an app may ask only once the pointer has gone a few pixels (a drag that starts on
	   a button of its top row, vui.c top_drag), and the window then catches up with the pointer. */
	m->gx = s->seat.press_x; m->gy = s->seat.press_y;
	if (in_state(w)) {
		/* A maximised or snapped window grabbed by the app's own top row: once the pointer has gone a few pixels it gets
		   its old size back under the pointer, as with our title bar. */
		m->mode = WM_PRESS_TITLE;
		if (hypot(s->seat.px - m->gx, s->seat.py - m->gy) >= 4) wm_pointer_motion(s, s->seat.px, s->seat.py);
		return;
	}
	m->moved = 1;
}

void wm_start_resize(struct srv *s, struct window *w, uint32_t edges)
{
	struct wm *m = &s->wm;
	if (m->mode != WM_IDLE || !w->mapped || w->minimized || in_state(w) || !edges) return;
	int fixed = w->max_w > 0 && w->max_h > 0 && w->min_w == w->max_w && w->min_h == w->max_h;
	if (fixed) return;
	begin_grab(s, w, WM_RESIZE, s->seat.last_button ? s->seat.last_button : BTN_LEFT);
	m->edges = edges;
	m->want_w = m->ow; m->want_h = m->oh;
	m->cursor = cursor_for_edges(edges);
	w->resizing = 1;
	request_size(w, m->ow, m->oh);              /* announces the "resizing" state to the app */
	srv_changed(s);
}

static void clamp_move(const struct srv *s, struct window *w, int *x, int *y)
{
	(void)s;
	struct rect c = window_content_rect(w);
	clamp_visible(w, x, y, c.w, c.h);
}

static void update_snap_candidate(struct srv *s, double lx, double ly)
{
	struct wm *m = &s->wm;
	int cand = 0;
	if (ly < 1) cand = 3;
	else if (lx < 1) cand = 1;
	else if (lx >= screen_w(s) - 2) cand = 2;
	if (cand != m->snap_cand) {
		damage_overlays(s);
		m->snap_cand = cand;
		damage_overlays(s);
		srv_changed(s);
	}
}

/* The pointer grabs a snapped or maximised window by its title bar: it gets its old size back,
   under the pointer, and the move goes on from there. */
static void unsnap_for_drag(struct srv *s, struct window *w, double lx, double ly)
{
	struct wm *m = &s->wm;
	if (!in_state(w)) return;
	struct rect f = window_frame_rect(w);
	double frac = f.w > 0 ? (lx - f.x) / f.w : 0.5;
	int known = w->restore_set;
	/* (not known: it opened maximised; the app picks its own size, guessed here so the pointer stays on its top) */
	int rw = known ? w->restore_w : s->work.w * 5 / 8, rh = known ? w->restore_h : s->work.h * 5 / 8;
	w->maximized = w->fullscreen = 0;
	w->snap = SNAP_NONE;
	w->restore_set = 0;
	int dy = (int)(ly - f.y);                                    /* the pointer keeps its place on the window's top */
	if (dy > rh / 2) dy = rh / 2;
	int x = (int)(lx - frac * rw), y = (int)ly - dy;
	srv_damage_window(s, w);
	clamp_move(s, w, &x, &y);
	w->x = x; w->y = y;
	if (known) request_size(w, rw, rh);
	else request_size(w, 0, 0);                                  /* no size remembered: the app picks its own */
	m->ox = x; m->oy = y; m->ow = rw; m->oh = rh;
	m->gx = lx; m->gy = ly;
	srv_damage_window(s, w);
}

static void resize_pump(struct window *w)
{
	struct srv *s = w->srv;
	struct wm *m = &s->wm;
	if (m->mode != WM_RESIZE || m->grab != w || !w->xs) return;
	if (w->xs->nserials || !w->xs->sent_first_configure) return;      /* the last configure has not been answered yet */
	if (m->want_w == w->cfg_w && m->want_h == w->cfg_h) return;
	window_configure(w, m->want_w, m->want_h);
}

void wm_after_ack(struct window *w) { resize_pump(w); divider_pump(w->srv); }

/* The app committed a picture of a mapped window. While it is being resized from its left or top edge the
   opposite edge stays put, whatever size the app has actually reached; the frame is repainted if it changed. */
void wm_commit(struct window *w)
{
	struct srv *s = w->srv;
	struct wm *m = &s->wm;
	if (!w->mapped || w->minimized || !w->xs) return;
	if (m->mode == WM_RESIZE && m->grab == w && (m->edges & 5)) {
		struct rect c = window_content_rect(w);
		int nx = m->edges & 4 ? m->ox + m->ow - c.w : w->x;
		int ny = m->edges & 1 ? m->oy + m->oh - c.h : w->y;
		w->x = nx; w->y = ny;
	}
	if (w->place_pending && !in_state(w)) {            /* put back after opening maximised: centred, at the app's own size */
		struct rect g = xdgs_geometry(w->xs);
		if (g.w > 0 && g.h > 0 && (g.w < s->work.w || g.h < s->work.h)) {
			w->place_pending = 0;
			set_position(w, s->work.x + (s->work.w - g.w) / 2, s->work.y + (s->work.h - g.h) / 2);
		}
	}
		if (m->mode == WM_DIVIDER && w->snap == SNAP_RIGHT)            /* the right window's right edge stays put, whatever width the app has reached */
		w->x = s->work.x + s->work.w - window_content_rect(w).w;
	struct rect now = window_frame_phys(s, w);
	if (now.x != w->shown.x || now.y != w->shown.y || now.w != w->shown.w || now.h != w->shown.h) {
		srv_damage_window(s, w);
		wm_log(w, "frame");
	}
}

int wm_pointer_motion(struct srv *s, double lx, double ly)
{
	struct wm *m = &s->wm;
	struct window *w = m->grab;
	if (m->mode == WM_IDLE || !w) return 0;
	switch (m->mode) {
	case WM_PRESS_TITLE: {
		if (hypot(lx - m->gx, ly - m->gy) < 4) return 1;
		m->mode = WM_MOVE;
		m->moved = 1;
		unsnap_for_drag(s, w, lx, ly);
	}
	/* fall through */
	case WM_MOVE: {
		int x = m->ox + (int)lround(lx - m->gx), y = m->oy + (int)lround(ly - m->gy);
		clamp_move(s, w, &x, &y);
		if (x != w->x || y != w->y) set_position(w, x, y);
		update_snap_candidate(s, lx, ly);
		return 1;
	}
	case WM_RESIZE: {
		int dx = (int)lround(lx - m->gx), dy = (int)lround(ly - m->gy);
		int nw = m->ow, nh = m->oh;
		if (m->edges & 8) nw = m->ow + dx;
		if (m->edges & 4) nw = m->ow - dx;
		if (m->edges & 2) nh = m->oh + dy;
		if (m->edges & 1) nh = m->oh - dy;
		int minw = MAX(w->min_w, FR_MIN_W), minh = MAX(w->min_h, FR_MIN_H);
		int maxw = w->max_w > 0 ? w->max_w : 16384, maxh = w->max_h > 0 ? w->max_h : 16384;
		nw = MIN(MAX(nw, minw), MAX(maxw, minw));
		nh = MIN(MAX(nh, minh), MAX(maxh, minh));
		m->want_w = nw; m->want_h = nh;           /* the window follows when the app has really changed its size (wm_commit) */
		resize_pump(w);
		return 1;
	}
	case WM_DIVIDER:
		divider_move(s, m->split0 + (int)lround(lx - m->gx));
		return 1;
	case WM_PRESS_BTN: {
		struct hit h = wm_hit(s, lx, ly);
		int over = h.win == w ? h.zone : Z_NONE;
		if (over != m->btn_hover) {
			damage_button(s, w, m->btn_hover);
			m->btn_hover = over;
			damage_button(s, w, over);
		}
		return 1;
	}
	default:
		return 1;
	}
}

void wm_pointer_release(struct srv *s)
{
	struct wm *m = &s->wm;
	struct window *w = m->grab;
	if (w) {
		switch (m->mode) {
		case WM_PRESS_BTN: {
			int zone = m->btn_down, over = m->btn_hover == zone;
			damage_button(s, w, zone);
			m->btn_down = Z_NONE;
			if (over) {
				if (zone == Z_BTN_MIN) window_minimize(w);
				else if (zone == Z_BTN_MAX) toggle_maximize(w);
				else if (zone == Z_BTN_CLOSE) window_close(w);
			}
			break;
		}
		case WM_MOVE:
			if (m->snap_cand) {
				int cand = m->snap_cand;
				damage_overlays(s);
				m->snap_cand = 0;
				if (cand == 3) window_set_maximized(w, 1);
				else window_snap(w, cand);
			}
			break;
		case WM_RESIZE:
			w->resizing = 0;
			window_configure(w, m->want_w, m->want_h);          /* the last size, without the "resizing" state */
			break;
		case WM_DIVIDER:
			divider_done(s, NULL);
			break;
		default:
			break;
		}
	}
	end_grab(s);
	m->cursor = CUR_ARROW;
	m->hover_win = NULL;
	m->btn_hover = Z_NONE;
	seat_repick(s, seat_now());
	srv_changed(s);
	if (w && w->mapped) wm_log(w, "release");
}

void wm_window_gone(struct srv *s, struct window *w)
{
	struct wm *m = &s->wm;
	if (m->grab == w) {
		w->resizing = 0;
		if (m->mode == WM_DIVIDER) divider_done(s, w);
		damage_overlays(s);
		m->snap_cand = 0;
		if (s->seat.wm_grab) s->seat.suppress_release = 1;   /* the button that began it is still down: its release is nobody's
		                                                         (it used to go to whatever window was underneath) */
		end_grab(s);
		m->cursor = CUR_ARROW;
	}
	if (m->hover_win == w) { m->hover_win = NULL; m->btn_hover = Z_NONE; }
	if (m->last_click_win == w) m->last_click_win = NULL;
	for (int i = 0; i < m->alt_n; i++)
		if (m->alt_list[i] == w) {
			damage_overlays(s);
			memmove(&m->alt_list[i], &m->alt_list[i + 1], (size_t)(m->alt_n - i - 1) * sizeof m->alt_list[0]);
			m->alt_n--;
			if (m->alt_sel > i || m->alt_sel >= m->alt_n) m->alt_sel = m->alt_sel > 0 ? m->alt_sel - 1 : 0;
			if (m->alt_n == 0) m->alt_active = 0;
			damage_overlays(s);
		}
}

/* ---- keyboard shortcuts ------------------------------------------------------------------------ */

static int held(const struct srv *s, unsigned code)
{
	for (int i = 0; i < s->seat.nkeys; i++) if (s->seat.keys[i] == code) return 1;
	return 0;
}

/* Windows key + drag moves a window from anywhere in it (the look redesign, 2026-12-15: an app without a top row of its own
   has no strip to grab any more). Not a popup, an X11 menu or a full-screen window. The Windows key is then not a tap: it
   does not open the start menu when it is let go. Turns the press into one on the window's top (move, double click). */
int wm_super_drag(struct srv *s, struct hit *h)
{
	if (h->zone != Z_CONTENT || !h->win || !h->surf || h->win->x11_or || h->win->fullscreen) return 0;
	if (!held(s, KEY_LEFTMETA) && !held(s, KEY_RIGHTMETA)) return 0;
	if (surface_root(h->surf)->pop) return 0;
	s->shell.super_clean = 0;
	h->zone = Z_TITLE;
	return 1;
}

static void consume_add(struct wm *m, unsigned code)
{
	for (int i = 0; i < m->nconsumed; i++) if (m->consumed[i] == code) return;
	if (m->nconsumed < (int)(sizeof m->consumed / sizeof m->consumed[0])) m->consumed[m->nconsumed++] = code;
}

static int consume_take(struct wm *m, unsigned code)
{
	for (int i = 0; i < m->nconsumed; i++)
		if (m->consumed[i] == code) { m->consumed[i] = m->consumed[--m->nconsumed]; return 1; }
	return 0;
}

static void alt_open(struct srv *s, int dir)
{
	struct wm *m = &s->wm;
	m->alt_n = 0;
	struct window *w;
	wl_list_for_each(w, &s->windows, link)
		if (w->mapped && w->surf && !w->x11_or && m->alt_n < (int)(sizeof m->alt_list / sizeof m->alt_list[0])) m->alt_list[m->alt_n++] = w;
	if (m->alt_n == 0) return;
	m->alt_active = 1;
	m->alt_sel = m->alt_n > 1 ? (dir > 0 ? 1 : m->alt_n - 1) : 0;
	damage_overlays(s);
	srv_changed(s);
}

static void alt_step(struct srv *s, int dir)
{
	struct wm *m = &s->wm;
	if (m->alt_n == 0) return;
	damage_overlays(s);
	m->alt_sel = (m->alt_sel + dir + m->alt_n) % m->alt_n;
	damage_overlays(s);
	srv_changed(s);
}

static void alt_close(struct srv *s, int commit)
{
	struct wm *m = &s->wm;
	struct window *pick = commit && m->alt_sel < m->alt_n ? m->alt_list[m->alt_sel] : NULL;
	damage_overlays(s);
	m->alt_active = 0;
	m->alt_n = 0;
	if (pick && (pick != s->active || pick->minimized)) window_activate(pick);
	srv_changed(s);
}


/* Ctrl+Shift+Esc: Activity's window to the front, or Activity started through vinit (at most once in 3 seconds, while it starts). */
#define ACTIVITY_APP "activity"
static void activity_hotkey(struct srv *s)
{
	static uint32_t asked_at;
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->mapped || !w->res) continue;
		char id[64];
		apps_client_id(wl_resource_get_client(w->res), id, sizeof id);
		if (!strcmp(id, ACTIVITY_APP)) { window_activate(w); return; }
	}
	uint32_t now = seat_now();
	if (asked_at && now - asked_at < 3000) return;
	if (srv_launch_app(s, ACTIVITY_APP) == 0) asked_at = now;
}
int wm_key(struct srv *s, unsigned code, int pressed)
{
	struct wm *m = &s->wm;
	/* The Windows key pressed and let go on its own tells the shell (the home menu); the key still goes to the app. */
	if (code == KEY_LEFTMETA || code == KEY_RIGHTMETA) {
		if (pressed) s->shell.super_clean = 1;
		else if (s->shell.super_clean) { s->shell.super_clean = 0; shell_super_key(s); }
	} else if (pressed) {
		s->shell.super_clean = 0;
	}
	if (!pressed) {
		if (consume_take(m, code)) return 1;
		if (code == KEY_LEFTALT && m->alt_active) alt_close(s, 1);       /* the app still gets the release of its Alt */
		return 0;
	}
	int alt = held(s, KEY_LEFTALT);
	int meta = held(s, KEY_LEFTMETA) || held(s, KEY_RIGHTMETA);
	int shift = held(s, KEY_LEFTSHIFT) || held(s, KEY_RIGHTSHIFT);
	if (m->alt_active) {                                  /* the list is open: it takes the keys */
		if (code == KEY_TAB) alt_step(s, shift ? -1 : 1);
		else if (code == KEY_RIGHT) alt_step(s, 1);
		else if (code == KEY_LEFT) alt_step(s, -1);
		else if (code == KEY_ESC) alt_close(s, 0);
		consume_add(m, code);
		return 1;
	}
	/* Windows+L (lock) and Ctrl+Alt+F1/F2 (rescue terminal) belong to vpower, which watches the keyboards itself so they work even
	   when this program is stuck. They go to no app. */
	int ctrl = held(s, KEY_LEFTCTRL) || held(s, KEY_RIGHTCTRL);
	if (meta && !alt && !ctrl && code == KEY_L) { consume_add(m, code); return 1; }
	if (ctrl && alt && (code == KEY_F1 || code == KEY_F2)) { consume_add(m, code); return 1; }
	/* Windows+Shift+S: choose an area to take a picture of; the Snipping app does the choosing. */
	if (meta && shift && !alt && !ctrl && code == KEY_S) { capture_hotkey(s); consume_add(m, code); return 1; }
	/* Ctrl+Shift+Esc: Activity, the task manager; brought to the front when it is open already. */
	if (ctrl && shift && !alt && !meta && code == KEY_ESC) { activity_hotkey(s); consume_add(m, code); return 1; }
	if (alt && !meta && code == KEY_TAB) {
		alt_open(s, shift ? -1 : 1);
		if (m->alt_active) { consume_add(m, code); return 1; }
		return 0;
	}
	if (alt && code == KEY_F4) {
		if (s->active) window_close(s->active);
		consume_add(m, code);
		return 1;
	}
	if (meta && !alt && (code == KEY_LEFT || code == KEY_RIGHT || code == KEY_UP || code == KEY_DOWN)) {
		struct window *w = s->active;
		if (w && w->mapped && !w->minimized && w->fullscreen && w->game && code == KEY_DOWN) game_to_window(w);
		else if (w && w->mapped && !w->minimized && !w->fullscreen) {
			if (code == KEY_LEFT) { if (w->snap == SNAP_RIGHT) window_restore(w); else window_snap(w, SNAP_LEFT); }
			else if (code == KEY_RIGHT) { if (w->snap == SNAP_LEFT) window_restore(w); else window_snap(w, SNAP_RIGHT); }
			else if (code == KEY_UP) window_set_maximized(w, 1);
			else {
				if (in_state(w)) window_restore(w);
				else window_minimize(w);
			}
		}
		consume_add(m, code);
		return 1;
	}
	return 0;
}

/* The area for maximised and snapped windows changed (the shell keeps a strip free): move them. */
void wm_work_changed(struct srv *s)
{
	struct window *w;
	wl_list_for_each(w, &s->windows, link)
		if (w->mapped && !w->fullscreen && (w->maximized || w->snap)) {
			window_layout(w, 1);
			if (!w->minimized) srv_damage_window(s, w);
		}
	damage_overlays(s);
	srv_changed(s);
}

/* ---- new windows ------------------------------------------------------------------------------ */

/* Before the first configure: an app's main window opens maximised, so it is drawn once at its full size. Not a dialog (it has a
   parent), and not a window that cannot grow that big (its largest size is smaller than the screen). */
void window_open_maximised(struct window *w)
{
	struct srv *s = w->srv;
	if (!s->look.openmax || w->has_parent || w->maximized || w->fullscreen || w->snap || w->x11_or) return;
	if ((w->max_w > 0 && w->max_w < s->work.w) || (w->max_h > 0 && w->max_h < s->work.h)) return;
	w->maximized = 1;
	window_layout(w, 0);
	wm_log(w, "open maximised");
}

void window_place_new(struct window *w)
{
	struct srv *s = w->srv;
	int x, y, cw, ch;
	if (layout_target(w, &x, &y, &cw, &ch)) { w->x = x; w->y = y; return; }
	struct rect g = xdgs_geometry(w->xs);
	int lw = screen_w(s), lh = screen_h(s);
	int fw = g.w, fh = g.h;
	int step = 40, n = s->cascade++ % 8;
	int fx = (lw - fw) / 2 + n * step, fy = (lh - fh) / 2 + n * step;
	if (fx + fw > lw) fx = lw - fw;
	if (fy + fh > lh) fy = lh - fh;
	if (fx < 0) fx = 0;
	if (fy < 0) fy = 0;
	w->x = fx;
	w->y = fy;
}

/* ---- set-up ------------------------------------------------------------------------------------ */

/* A window has just appeared. */
void wm_window_mapped(struct window *w) { wm_log(w, "map"); }

void wm_init(struct srv *s, const char *font_dir)
{
	s->work = (struct rect){ 0, 0, screen_w(s), screen_h(s) };
	s->wm.cursor = CUR_ARROW;
	s->wm.text = text_open(font_dir ? font_dir : "/usr/share/fonts/inter");
	if (!s->wm.text) fprintf(stderr, "vcomp: no font: title bars will have no text\n");
}

void wm_finish(struct srv *s)
{
	text_close(s->wm.text);
	s->wm.text = NULL;
}
