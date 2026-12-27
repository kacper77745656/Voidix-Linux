/* panel.c: the desktop shell's side of the compositor (milestone 7, step 6).
   The shell (vshell) is an ordinary Wayland client that also binds the private global voidix_shell
   (desktop/protocol/voidix-shell-v1.xml). Through it:
   - its surfaces become panels (the pills, the home menu, the quick panel, the level bar, the notification
     cards): the compositor puts them where the shell says, draws them above all windows, fades and moves them
     when they show, hide or move (the same animation engine as for windows, anim.c) and gives them the pointer
     where they have visible pixels;
   - it learns about every window (to draw the pill) and can raise, minimise and close them;
   - it can reserve a strip at the bottom of the screen for maximised and snapped windows;
   - it is told when the Windows key is tapped, and when a window covers the whole screen;
   - a panel can grab the keyboard (for typing in the home menu); a click anywhere that is not a surface of
     the shell then goes to nobody and the panel is told it was dismissed.
   Only one client can use the shell global. Who that client may be is checked in step 7. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "voidix-shell-v1-server-protocol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- where a panel is -------------------------------------------------------------------------- */

static struct rect panel_phys(const struct panel *p, int dx, int dy)
{
	const struct srv *s = p->srv;
	if (!p->visible || !p->surf || !surface_has_picture(p->surf)) return (struct rect){ 0, 0, 0, 0 };
	struct rect r = surface_phys_rect(s, p->surf);          /* panels are "visible" to surface_visible while p->visible */
	r.x += dx * s->out.scale;
	r.y += dy * s->out.scale;
	return r;
}

/* Menus and cards have a shadow; the bar has none. */
void panel_damage(struct panel *p, struct rect r) { srv_damage_phys(p->srv, p->layer == VOIDIX_SHELL_LAYER_BAR ? r : shadow_rect(p->srv, r)); }

/* Repaint where the panel is drawn (call BEFORE it is made invisible, or when it has just become visible). */
static void panel_damage_now(struct panel *p)
{
	panel_damage(p, p->an_shown);
	p->an_shown = (struct rect){ 0, 0, 0, 0 };
	panel_damage(p, panel_phys(p, 0, 0));
}

/* ---- starting animations ------------------------------------------------------------------------- */

/* How far below (+) or above (-) its place a panel is when it is not there yet, or when it has just gone:
   rise comes up from below and goes back down, drop comes down from above and goes back up. */
static int effect_dy(uint32_t effect)
{
	return effect == VOIDIX_PANEL_EFFECT_RISE ? LOOK_GROUP : effect == VOIDIX_PANEL_EFFECT_DROP ? -LOOK_GROUP : 0;
}

/* Where the panel is drawn now relative to its place, from its running animation (0, 0 if none). */
static void current_offset(const struct panel *p, int *alpha, int *dx, int *dy)
{
	*alpha = 256; *dx = *dy = 0;
	if (p->an.active) anim_eval(&p->an, seat_now(), alpha, dx, dy);
}

static void begin_anim(struct panel *p, int a0, int a1, int dx0, int dy0, int dx1, int dy1, int ease_in)
{
	struct srv *s = p->srv;
	panel_damage(p, p->an_shown);
	p->an = (struct anim){ .active = 1, .t0 = seat_now(), .dur = s->anim_ms, .a0 = a0, .a1 = a1, .dx0 = dx0, .dx1 = dx1, .dy0 = dy0, .dy1 = dy1, .ease_in = ease_in };
	p->an_shown = panel_phys(p, dx0, dy0);
	panel_damage(p, p->an_shown);
}

/* A panel that has gone from the screen keeps no picture (review 2026-11): the compositor's copy of it and the copy in GPU memory
   are given back, and the shell commits a new picture before it shows the panel again (see `hide` in the protocol file). The
   home menu alone was 2.8 MB twice over, kept for as long as the desktop ran. */
static void panel_forget_picture(struct panel *p)
{
	if (p->surf && surface_has_picture(p->surf)) surface_release_picture(p->surf);
}

static void panel_show_now(struct panel *p, uint32_t effect)
{
	struct srv *s = p->srv;
	int a, dx, dy;
	if (p->shown) return;
	current_offset(p, &a, &dx, &dy);
	int was_visible = p->visible;
	p->shown = 1;
	p->hiding = 0;
	p->visible = 1;
	if (!s->anim_ms) {
		p->an.active = 0;
		panel_damage_now(p);
		srv_changed(s);
		return;
	}
	begin_anim(p, was_visible ? a : 0, 256, was_visible ? dx : 0, was_visible ? dy : effect_dy(effect), 0, 0, 0);
	srv_changed(s);
}

static void panel_hide_now(struct panel *p, uint32_t effect)
{
	struct srv *s = p->srv;
	if (!p->shown) return;
	p->shown = 0;
	if (!p->visible) return;
	if (!s->anim_ms || !p->surf || !surface_has_picture(p->surf)) {
		panel_damage_now(p);
		p->visible = 0;
		p->an.active = 0;
		panel_forget_picture(p);
		srv_changed(s);
		return;
	}
	int a, dx, dy;
	current_offset(p, &a, &dx, &dy);
	p->hiding = 1;
	begin_anim(p, a, 0, dx, dy, 0, dy + effect_dy(effect), 1);
	srv_changed(s);
}

/* ---- voidix_panel -------------------------------------------------------------------------------- */

static void panel_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void panel_set_position(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, uint32_t animate)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (!p) return;
	p->pend_set = 1; p->pend_x = x; p->pend_y = y; p->pend_animate = animate != 0;
	if (!p->surf || !surface_has_picture(p->surf)) { p->x = x; p->y = y; p->pend_set = 0; }     /* no picture yet: nothing to slide */
}

static void panel_show_req(struct wl_client *c, struct wl_resource *r, uint32_t effect)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (p) panel_show_now(p, effect);
}

static void panel_hide_req(struct wl_client *c, struct wl_resource *r, uint32_t effect)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (p) panel_hide_now(p, effect);
}

static void panel_grab_req(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (!p || !p->surf) return;
	struct srv *s = p->srv;
	s->shell.grab = p;
	seat_set_kb_focus(s, p->surf);
}

static void ungrab(struct srv *s, struct panel *p)
{
	if (s->shell.grab != p) return;
	s->shell.grab = NULL;
	seat_set_kb_focus(s, s->active && s->active->mapped && !s->active->minimized ? s->active->surf : NULL);
}

static void panel_ungrab_req(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (p) ungrab(p->srv, p);
}

/* The pill's previews (2026-11-24): live pictures of windows inside a panel (voidix-shell-v1 show_window). */
static void panel_show_window(struct wl_client *c, struct wl_resource *r, uint32_t slot, uint32_t id, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (!p || slot >= 8) return;
	if (w < 0 || h < 0 || w > 8192 || h > 8192) w = h = 0;
	p->win_slot[slot].id = id;
	p->win_slot[slot].x = x; p->win_slot[slot].y = y;
	p->win_slot[slot].w = w > 0 && h > 0 ? w : 0; p->win_slot[slot].h = h;
	if (p->visible) panel_damage_now(p);
}

static void panel_clear_windows(struct wl_client *c, struct wl_resource *r)
{
	(void)c;
	struct panel *p = wl_resource_get_user_data(r);
	if (!p) return;
	for (int i = 0; i < 8; i++) p->win_slot[i].w = 0;
	if (p->visible) panel_damage_now(p);
}

static const struct voidix_panel_interface panel_impl = {
	.destroy = panel_destroy_req, .set_position = panel_set_position, .show = panel_show_req, .hide = panel_hide_req,
	.grab = panel_grab_req, .ungrab = panel_ungrab_req, .show_window = panel_show_window, .clear_windows = panel_clear_windows,
};

static void panel_resource_destroy(struct wl_resource *res)
{
	struct panel *p = wl_resource_get_user_data(res);
	if (!p) return;
	struct srv *s = p->srv;
	if (s->shell.grab == p) ungrab(s, p);
	panel_damage(p, p->an_shown);
	panel_damage(p, panel_phys(p, 0, 0));
	wl_list_remove(&p->link);
	if (p->surf) { p->surf->panel = NULL; p->surf->role = ROLE_NONE; }
	p->visible = 0;
	free(p);
	srv_changed(s);
}

/* The surface was committed: a new position takes effect (sliding if asked and the panel is on the screen). */
void panel_postcommit(struct surface *sf)
{
	struct panel *p = sf->panel;
	if (!p || !p->pend_set) return;
	struct srv *s = p->srv;
	p->pend_set = 0;
	if (p->pend_x == p->x && p->pend_y == p->y) return;
	int ox = p->x, oy = p->y;
	int a, dx, dy;
	current_offset(p, &a, &dx, &dy);
	p->x = p->pend_x; p->y = p->pend_y;
	if (p->pend_animate && p->visible && !p->hiding && s->anim_ms) {
		int na = p->an.active ? a : 256;
		begin_anim(p, na, 256, dx + ox - p->x, dy + oy - p->y, 0, 0, 0);
	}
}

void panel_surface_gone(struct surface *sf)
{
	struct panel *p = sf->panel;
	if (!p) return;
	struct srv *s = p->srv;
	if (s->shell.grab == p) s->shell.grab = NULL;
	panel_damage(p, p->an_shown);
	p->an_shown = (struct rect){ 0, 0, 0, 0 };
	p->an.active = 0;
	p->surf = NULL;
	sf->panel = NULL;
	p->visible = 0;
}

/* ---- voidix_shell -------------------------------------------------------------------------------- */

static struct window *window_by_id(struct srv *s, uint32_t id)
{
	struct window *w;
	wl_list_for_each(w, &s->windows, link) if (w->id == id && w->mapped) return w;
	return NULL;
}

static void shell_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void shell_get_panel(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *surface, uint32_t layer)
{
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	struct surface *sf = wl_resource_get_user_data(surface);
	if (layer > 2) { wl_resource_post_error(res, VOIDIX_SHELL_ERROR_BAD_LAYER, "no such layer"); return; }
	if (sf->role != ROLE_NONE || sf->xs || sf->sub || surface_has_picture(sf) || sf->p.has_buffer) {
		wl_resource_post_error(res, VOIDIX_SHELL_ERROR_ROLE, "the surface already has a role or a picture");
		return;
	}
	struct panel *p = calloc(1, sizeof *p);
	if (!p) { wl_client_post_no_memory(client); return; }
	p->res = wl_resource_create(client, &voidix_panel_interface, wl_resource_get_version(res), id);
	if (!p->res) { free(p); wl_client_post_no_memory(client); return; }
	p->srv = s;
	p->surf = sf;
	p->layer = (int)layer;
	wl_resource_set_implementation(p->res, &panel_impl, p, panel_resource_destroy);
	sf->role = ROLE_PANEL;
	sf->panel = p;
	/* Bottom first: after the last panel whose layer is not above this one. */
	struct wl_list *at = &s->shell.panels;
	struct panel *q;
	wl_list_for_each_reverse(q, &s->shell.panels, link)
		if (q->layer <= p->layer) { at = &q->link; break; }
	wl_list_insert(at, &p->link);
}

static void shell_set_reserved(struct wl_client *c, struct wl_resource *res, uint32_t bottom)
{
	(void)c;
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	int h = s->out.height / s->out.scale;
	if (bottom > (uint32_t)h / 2) bottom = (uint32_t)h / 2;      /* never take more than half the screen */
	s->work = (struct rect){ 0, 0, s->out.width / s->out.scale, h - (int)bottom };
	dbg("shell: %u kept free at the bottom (the pill or bar): windows get %dx%d", bottom, s->work.w, s->work.h);
	wm_work_changed(s);
}

static void shell_activate_window(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
	(void)c;
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	struct window *w = window_by_id(s, id);
	if (w) window_activate(w);
}

static void shell_minimize_window(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
	(void)c;
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	struct window *w = window_by_id(s, id);
	if (w) window_minimize(w);
}

static void shell_close_window(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
	(void)c;
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	struct window *w = window_by_id(s, id);
	if (w) window_close(w);
}

static void shell_set_window_icon(struct wl_client *c, struct wl_resource *res, uint32_t id, int32_t x, int32_t y, int32_t w_, int32_t h)
{
	(void)c;
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	struct window *w = window_by_id(s, id);
	if (!w) return;
	if (w_ <= 0 || h <= 0 || w_ > 4096 || h > 4096 || x < -10000 || y < -10000 || x > 100000 || y > 100000) { w->icon = (struct rect){ 0, 0, 0, 0 }; return; }
	w->icon = (struct rect){ x, y, w_, h };
}

static void shell_set_reveal(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	if (w <= 0 || h <= 0 || w > 100000 || h > 100000) s->shell.reveal = (struct rect){ 0, 0, 0, 0 };
	else s->shell.reveal = (struct rect){ x, y, w, h };
	shell_pointer_at(s, s->seat.px, s->seat.py);
}

void shell_pointer_at(struct srv *s, double lx, double ly)
{
	struct rect r = s->shell.reveal;
	int in = !rect_empty(r) && lx >= r.x && ly >= r.y && lx < r.x + r.w && ly < r.y + r.h;
	if (in == s->shell.reveal_in || !s->shell.res) return;
	s->shell.reveal_in = in;
	if (wl_resource_get_version(s->shell.res) >= 3) voidix_shell_send_reveal(s->shell.res, (uint32_t)in);
}

static const struct voidix_shell_interface shell_impl = {
	.destroy = shell_destroy_req, .get_panel = shell_get_panel, .set_reserved = shell_set_reserved,
	.activate_window = shell_activate_window, .minimize_window = shell_minimize_window, .close_window = shell_close_window,
	.set_window_icon = shell_set_window_icon, .set_reveal = shell_set_reveal,
};

static void shell_resource_destroy(struct wl_resource *res)
{
	struct srv *s = wl_resource_get_user_data(res);
	if (!s || s->shell.res != res) return;
	s->shell.res = NULL;
	s->shell.client = NULL;
	s->shell.grab = NULL;
	s->shell.fs_sent = 0;
	s->shell.reveal = (struct rect){ 0, 0, 0, 0 };
	s->shell.reveal_in = 0;
	s->work = (struct rect){ 0, 0, s->out.width / s->out.scale, s->out.height / s->out.scale };   /* the whole screen again */
	wm_work_changed(s);
	struct window *w;
	wl_list_for_each(w, &s->windows, link) w->sent_valid = 0;
}

static void shell_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	struct wl_resource *r = wl_resource_create(client, &voidix_shell_interface, (int)(version < 3 ? version : 3), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	if (s->shell_uid >= 0) {
		pid_t pid;
		uid_t uid;
		gid_t gid;
		wl_client_get_credentials(client, &pid, &uid, &gid);
		if ((int)uid != s->shell_uid) {
			if (log_allowed()) fprintf(stderr, "vcomp: process %d (user %d) tried to be the desktop shell: refused\n", (int)pid, (int)uid);
			wl_resource_set_implementation(r, &shell_impl, NULL, NULL);
			wl_resource_post_error(r, VOIDIX_SHELL_ERROR_NOT_ALLOWED, "this client may not be the desktop shell");
			return;
		}
	}
	if (s->shell.res) {
		wl_resource_set_implementation(r, &shell_impl, NULL, NULL);
		wl_resource_post_error(r, VOIDIX_SHELL_ERROR_IN_USE, "the desktop shell is already running");
		return;
	}
	wl_resource_set_implementation(r, &shell_impl, s, shell_resource_destroy);
	s->shell.res = r;
	s->shell.client = client;
	voidix_shell_send_output(r, s->out.width / s->out.scale, s->out.height / s->out.scale, s->out.scale);
	struct window *w;
	wl_list_for_each(w, &s->windows, link) w->sent_valid = 0;
	s->shell.fs_sent = -1;                               /* tell it, whatever the value is */
	shell_sync(s);
}

int panel_init(struct srv *s)
{
	wl_list_init(&s->shell.panels);
	s->shell.global = wl_global_create(s->display, &voidix_shell_interface, 3, s, shell_bind);
	return s->shell.global ? 0 : -1;
}

void panel_finish(struct srv *s)
{
	(void)s;      /* clients (and with them the panels) are destroyed before this */
}

/* ---- telling the shell what the windows are doing ------------------------------------------------------ */

static uint32_t window_flags(const struct srv *s, const struct window *w)
{
	return (w->minimized ? VOIDIX_SHELL_WINDOW_FLAG_MINIMIZED : 0) | (s->active == w ? VOIDIX_SHELL_WINDOW_FLAG_ACTIVE : 0) |
	       (w->fullscreen ? VOIDIX_SHELL_WINDOW_FLAG_FULLSCREEN : 0) | (w->maximized ? VOIDIX_SHELL_WINDOW_FLAG_MAXIMIZED : 0);
}

/* Call once in every round of the main loop, after input and app requests were handled. */
void shell_sync(struct srv *s)
{
	struct shell *sh = &s->shell;
	if (!sh->res) return;
	struct window *w;
	wl_list_for_each_reverse(w, &s->windows, link) {                    /* bottom first, so the oldest are announced first */
		if (!w->mapped || !w->surf || !surface_has_picture(w->surf) || w->x11_or) continue;
		if (!w->id) w->id = ++sh->next_window_id;
		uint32_t fl = window_flags(s, w);
		const char *title = w->title, *app = w->app_id;
		if (w->sent_valid && w->sent_flags == fl && !strcmp(w->sent_title, title) && !strcmp(w->sent_app_id, app)) continue;
		voidix_shell_send_window(sh->res, w->id, app, title, fl);
		w->sent_valid = 1;
		w->sent_flags = fl;
		snprintf(w->sent_title, sizeof w->sent_title, "%s", title);
		snprintf(w->sent_app_id, sizeof w->sent_app_id, "%s", app);
	}
	/* Full screen: the topmost window that is on the screen covers it. */
	int fs = 0;
	wl_list_for_each(w, &s->windows, link)
		if (w->mapped && w->surf && surface_has_picture(w->surf) && !w->minimized) { fs = w->fullscreen; break; }
	if (fs != sh->fs_sent) {
		sh->fs_sent = fs;
		voidix_shell_send_fullscreen(sh->res, (uint32_t)fs);
	}
	srv_flush(s);
}

void shell_window_gone(struct srv *s, struct window *w)
{
	if (!s->shell.res || !w->id || !w->sent_valid) return;
	voidix_shell_send_window_closed(s->shell.res, w->id);
	w->sent_valid = 0;
}

void shell_super_key(struct srv *s)
{
	if (s->shell.res) voidix_shell_send_super_key(s->shell.res);
}

/* ---- the pointer ------------------------------------------------------------------------------------------ */

int panel_hit(struct srv *s, double lx, double ly, struct hit *h)
{
	struct panel *p;
	wl_list_for_each_reverse(p, &s->shell.panels, link) {                /* topmost first */
		if (!p->shown || !p->surf || !surface_has_picture(p->surf)) continue;
		const struct surface *sf = p->surf;
		int w, hh;
		surface_logical_size(sf, &w, &hh);
		if (lx < p->x || ly < p->y || lx >= p->x + w || ly >= p->y + hh) continue;
		double sx = lx - p->x, sy = ly - p->y;
		if (sf->has_alpha) {
			long bx = (long)(sx * sf->scale), by = (long)(sy * sf->scale);
			if (bx >= sf->bw) bx = sf->bw - 1;
			if (by >= sf->bh) by = sf->bh - 1;
			if (surface_clear_at(sf, bx, by)) continue;   /* a transparent pixel: the pointer goes through */
		}
		h->zone = Z_CONTENT;
		h->surf = p->surf;
		h->win = NULL;
		h->sx = sx; h->sy = sy;
		return 1;
	}
	return 0;
}

/* A button was pressed on `target` (NULL: nothing of an app). If a panel has the grab and the click is not
   on a surface of the shell, the grab ends (the keyboard goes back to the active window), the panel is told and the click is
   consumed. The grab ends HERE, not when the shell answers: the shell notes "not grabbed any more" when it is told `dismissed` and so never
   sent `ungrab`; the hidden panel kept the grab, every later click was eaten here and the keys went to the hidden panel, until
   something else moved the focus (the rescue terminal and back, a window opening or closing). tests/shell/click-outside.sh. */
int panel_click_outside(struct srv *s, const struct surface *target)
{
	struct panel *g = s->shell.grab;
	if (!g) return 0;
	if (target && s->shell.client && target->client == s->shell.client) return 0;
	ungrab(s, g);
	if (g->res) voidix_panel_send_dismissed(g->res);
	srv_flush(s);
	return 1;
}

/* The compositor moved the keyboard focus to a window: the grabbing panel loses its grab. */
void panel_dismiss(struct srv *s)
{
	struct panel *g = s->shell.grab;
	if (!g) return;
	s->shell.grab = NULL;
	if (g->res) voidix_panel_send_dismissed(g->res);
}

/* ---- drawing and animation ------------------------------------------------------------------------------------ */

/* Slot i of panel p: the window's picture (the app's own surfaces, without our title bar and border) scaled to fit the slot,
   centred, with round corners. Drawn through srv->xf, which shrinks every surface of the window's tree. */
static void render_window_slot(struct srv *s, struct panel *p, int i, float alpha)
{
	struct window *w = window_by_id(s, p->win_slot[i].id);
	if (!w || !w->surf) return;
	int os = s->out.scale;
	struct rect cp = window_content_rect(w);
	if (cp.w <= 0 || cp.h <= 0) return;
	struct rect slot = { (p->x + p->win_slot[i].x) * os, (p->y + p->win_slot[i].y) * os, p->win_slot[i].w * os, p->win_slot[i].h * os };
	float f = (float)slot.w / (float)cp.w;
	if ((float)slot.h / (float)cp.h < f) f = (float)slot.h / (float)cp.h;
	f /= (float)os;                                       /* from the window's physical pixels to the slot's */
	if (f > 1.0f) f = 1.0f;
	int dw = (int)((float)(cp.w * os) * f), dh = (int)((float)(cp.h * os) * f);
	s->xf = (struct xform){ .on = 1, .f = f, .ox = cp.x * os, .oy = cp.y * os,
	                        .tx = slot.x + (slot.w - dw) / 2, .ty = slot.y + (slot.h - dh) / 2, .rad = 6 * os,
	                        .clip = { slot.x + (slot.w - dw) / 2, slot.y + (slot.h - dh) / 2, dw, dh } };
	if (w->thumb && !surface_texture(s, w->surf)) {      /* minimised and let go (wm.c): its small copy */
		struct gpu_tex_draw d = {
			.tex = w->thumb, .dst = s->xf.clip, .u0 = 0, .v0 = 0, .u1 = 1, .v1 = 1, .mode = GPU_PREMUL, .alpha = alpha, .rgba = 1,
			.mask = s->xf.clip, .rad_tl = 6 * os, .rad_tr = 6 * os, .rad_br = 6 * os, .rad_bl = 6 * os, .smooth = 1,
		};
		s->xf.on = 0;
		gpu_draw_tex(s->gpu, &d);
		return;
	}
	struct rect only = { cp.x * os, cp.y * os, cp.w * os, cp.h * os };
	sub_render(s, w->surf, only, 0, alpha);
	s->xf.on = 0;
}

/* The small copy kept of a minimised window whose picture is let go: the window as render_window_slot draws it, at the largest size of vshell's preview
   cards (vshell/preview.c: CARD_W 232 less 20, THUMB_H 124), about 0.4 MB at scale 2. */
#define THUMB_MAX_W 212
#define THUMB_MAX_H 124
void panel_thumb_make(struct srv *s, struct window *w)
{
	if (!s->gpu || !w->surf) return;
	int os = s->out.scale;
	struct rect cp = window_content_rect(w);
	if (cp.w <= 0 || cp.h <= 0) return;
	float f = (float)THUMB_MAX_W / (float)cp.w;
	if ((float)THUMB_MAX_H / (float)cp.h < f) f = (float)THUMB_MAX_H / (float)cp.h;
	if (f > 1.0f) f = 1.0f;
	int tw = (int)((float)(cp.w * os) * f + 0.5f), th = (int)((float)(cp.h * os) * f + 0.5f);
	if (tw < 1 || th < 1) return;
	unsigned tex = gpu_picture_new(s->gpu, tw, th);
	if (!tex) return;
	if (gpu_target_picture(s->gpu, tex, (struct rect){ 0, 0, tw, th })) { gpu_texture_free(tex); return; }
	s->xf = (struct xform){ .on = 1, .f = f, .ox = cp.x * os, .oy = cp.y * os, .tx = 0, .ty = 0, .rad = 0, .clip = { 0, 0, tw, th } };
	struct rect only = { cp.x * os, cp.y * os, cp.w * os, cp.h * os };
	sub_render(s, w->surf, only, 0, 1.0f);
	s->xf.on = 0;
	gpu_target_screen(s->gpu);
	if (w->thumb) gpu_texture_free(w->thumb);
	w->thumb = tex;
	w->thumb_w = tw; w->thumb_h = th;
}

/* The bar has separate transparent icon surfaces above one full-width
   background. Only that background (or each standalone pill) needs blur. */
static int backdrop_radius(const struct srv *s, const struct panel *p, struct rect r)
{
	if (p->layer != VOIDIX_SHELL_LAYER_BAR) return LOOK_INSET * s->out.scale;
	if (s->look.opacity <= 0 || s->look.opacity >= 100) return -1;
	if (!s->look.bar) return r.h / 2;
	return r.w == s->out.width ? 0 : -1;
}

void srv_panel_clips(struct srv *s, struct region *clips)
{
	/* A small change underneath can affect adjacent samples. Never blur an
	   older frame's panel back into itself: a part that meets a panel takes
	   it in whole. The larger part can reach another panel. */
	int grew;
	do {
		grew = 0;
		struct panel *p;
		wl_list_for_each(p, &s->shell.panels, link) {
			if (!p->visible || !p->surf) continue;
			struct rect r = p->an.active ? p->an_shown : panel_phys(p, 0, 0);
			if (backdrop_radius(s, p, r) < 0) continue;
			r = rect_clip(r, s->out.width, s->out.height);
			for (int i = 0; i < clips->n; i++) {
				struct rect a = rect_intersect(clips->r[i], r);
				if (rect_empty(a) || (a.w == r.w && a.h == r.h)) continue;
				clips->r[i] = rect_union(clips->r[i], r);
				grew = 1;
			}
		}
		if (grew) region_merge_touching(clips);
	} while (grew);
}

/* Each panel is one picture (the shell's own), so a fade needs no off-screen picture: it is drawn with the opacity. */
void panel_render(struct srv *s)
{
	struct panel *p;
	wl_list_for_each(p, &s->shell.panels, link) {
		if (!p->visible || !p->surf || !surface_has_picture(p->surf)) continue;
		int a = 256, dx = 0, dy = 0;
		if (p->an.active) anim_eval(&p->an, s->anim_now, &a, &dx, &dy);
		if (a <= 0) continue;
		int ox = p->x, oy = p->y;
		p->x += dx; p->y += dy;
		float alpha = a >= 256 ? 1.0f : (float)a / 256.0f;
		struct rect box = surface_phys_rect(s, p->surf);
		int radius = backdrop_radius(s, p, box);
		if (p->layer != VOIDIX_SHELL_LAYER_BAR && !rect_empty(rect_intersect(shadow_rect(s, box), gpu_draw_area(s->gpu))))
			gpu_shadow(s->gpu, box, LOOK_SHADOW_DROP * s->out.scale, radius, LOOK_SHADOW * s->out.scale, 0.65f * alpha);
		if (radius >= 0) gpu_backdrop(s->gpu, box, radius, s->out.scale, alpha);
		srv_render_surface(s, p->surf, box, 0, alpha);
		for (int i = 0; i < 8; i++) if (p->win_slot[i].w) render_window_slot(s, p, i, alpha);
		p->x = ox; p->y = oy;
	}
}

/* A surface committed: if it is part of a window that a shown panel has a live picture of, that panel is drawn again. */
void panel_window_changed(struct srv *s, struct surface *sf)
{
	for (int i = 0; i < 64 && sf->sub && sf->sub->parent; i++) sf = sf->sub->parent;
	if (!sf->win || wl_list_empty(&s->shell.panels)) return;
	uint32_t id = sf->win->id;
	struct panel *p;
	wl_list_for_each(p, &s->shell.panels, link) {
		if (!p->visible) continue;
		for (int i = 0; i < 8; i++)
			if (p->win_slot[i].w && p->win_slot[i].id == id) { panel_damage_now(p); break; }
	}
}

int panel_animating(const struct srv *s)
{
	const struct panel *p;
	wl_list_for_each(p, &s->shell.panels, link) if (p->an.active) return 1;
	return 0;
}

void panel_animate(struct srv *s, uint32_t now)
{
	struct panel *p;
	wl_list_for_each(p, &s->shell.panels, link) {
		if (!p->an.active) continue;
		int a, dx, dy;
		int done = anim_eval(&p->an, now, &a, &dx, &dy);
		panel_damage(p, p->an_shown);
		if (done) {
			p->an.active = 0;
			p->an_shown = (struct rect){ 0, 0, 0, 0 };
			panel_damage(p, panel_phys(p, 0, 0));
			if (p->hiding) { p->hiding = 0; p->visible = 0; panel_forget_picture(p); }
			continue;
		}
		p->an_shown = panel_phys(p, dx, dy);
		panel_damage(p, p->an_shown);
	}
}
