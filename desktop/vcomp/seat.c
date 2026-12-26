/* seat.c: the seat (pointer and keyboard), which window gets the pointer and
   the keyboard focus, and the clipboard.

   Focus: click to focus (the window under the pointer when a button is
   pressed gets the keyboard and comes to the top). New windows get the focus
   when they appear. The pointer goes to whatever is under it, except while a
   button is held: then it stays with the window where the press began.

   Clipboard: the app that has the keyboard focus may set it, and only that
   app is offered the contents, so an app in the background cannot read what
   you copied. Apps get a UK or US keyboard map (keymap_gb.c, keymap_us.c) and work out the letters themselves. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "keymap.h"
#include "keyboard.h"
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))

/* ---- helpers ------------------------------------------------------------------------- */

static struct window *window_of(struct surface *sf) { return sf ? surface_window(sf) : NULL; }

/* Which app surface is under a point (logical), and the point in that surface's coordinates. The title bar,
   border and resize edges of a window belong to the compositor (wm_hit), so they give NULL. */
struct surface *seat_pick(struct srv *s, double lx, double ly, double *sx, double *sy)
{
	struct hit h = wm_hit(s, lx, ly);
	if (h.zone != Z_CONTENT) return NULL;
	if (sx) *sx = h.sx;
	if (sy) *sy = h.sy;
	return h.surf;
}

#define FOR_CLIENT(res, list, cl) wl_resource_for_each(res, list) if (wl_resource_get_client(res) == (cl))

static void ptr_frame(struct wl_resource *r)
{
	if (wl_resource_get_version(r) >= WL_POINTER_FRAME_SINCE_VERSION) wl_pointer_send_frame(r);
}

static void set_ptr_focus(struct srv *s, struct surface *sf, double sx, double sy)
{
	struct seat *st = &s->seat;
	if (st->ptr_focus == sf) return;
	struct wl_resource *r;
	if (st->ptr_focus) {
		uint32_t serial = srv_next_serial(s);
		FOR_CLIENT(r, &st->pointers, st->ptr_focus->client) {
			wl_pointer_send_leave(r, serial, st->ptr_focus->res);
			ptr_frame(r);
		}
	}
	st->ptr_focus = sf;
	st->cursor_off = 0;                                     /* the app says it again when the pointer comes back */
	if (sf) {
		uint32_t serial = srv_next_serial(s);
		FOR_CLIENT(r, &st->pointers, sf->client) {
			wl_pointer_send_enter(r, serial, sf->res, wl_fixed_from_double(sx * surface_units(sf)), wl_fixed_from_double(sy * surface_units(sf)));
			ptr_frame(r);
		}
	}
	hold_check(s);
	srv_changed(s);
}

void seat_pointer_leave(struct srv *s) { drop_cancel(s); set_ptr_focus(s, NULL, 0, 0); }

void seat_repick(struct srv *s, uint32_t time_ms)
{
	(void)time_ms;
	struct seat *st = &s->seat;
	if (st->buttons_down > 0 && st->ptr_focus) return;      /* a button is held: stays where it began */
	double sx = 0, sy = 0;
	struct surface *under = seat_pick(s, st->px, st->py, &sx, &sy);
	set_ptr_focus(s, under, sx, sy);
	srv_flush(s);
}

/* ---- keyboard focus ------------------------------------------------------------------------ */

static void send_selection_to(struct srv *s, struct wl_client *client);

static void send_modifiers(struct srv *s, struct wl_resource *r)
{
	wl_keyboard_send_modifiers(r, srv_next_serial(s), s->seat.mods_depressed, 0, s->seat.mods_locked, 0);
}

static void keyboard_enter(struct srv *s, struct wl_resource *r, struct surface *sf)
{
	struct seat *st = &s->seat;
	struct wl_array keys;
	wl_array_init(&keys);
	uint32_t *k = wl_array_add(&keys, (size_t)st->nkeys * sizeof *k + 0);
	if (k && st->nkeys) memcpy(k, st->keys, (size_t)st->nkeys * sizeof *k);
	wl_keyboard_send_enter(r, srv_next_serial(s), sf->res, &keys);
	wl_array_release(&keys);
	send_modifiers(s, r);
}

void seat_set_kb_focus(struct srv *s, struct surface *sf)
{
	struct seat *st = &s->seat;
	if (st->kb_focus == sf) return;
	drop_cancel(s);
	struct surface *old = st->kb_focus;
	struct wl_resource *r;
	if (old) {
		uint32_t serial = srv_next_serial(s);
		FOR_CLIENT(r, &st->keyboards, old->client) wl_keyboard_send_leave(r, serial, old->res);
	}
	st->kb_focus = sf;
	if (sf) FOR_CLIENT(r, &st->keyboards, sf->client) keyboard_enter(s, r, sf);
	/* The clipboard follows the focus: the app that lost it is told there is nothing, the new one gets the contents. */
	if (old && (!sf || sf->client != old->client)) {
		struct wl_resource *d;
		FOR_CLIENT(d, &st->data_devices, old->client) wl_data_device_send_selection(d, NULL);
	}
	if (sf && (!old || sf->client != old->client)) send_selection_to(s, sf->client);
	hold_check(s);
	srv_flush(s);
	srv_changed(s);
}

/* Give a window the keyboard focus and the top place; its "activated" state follows. */
void seat_focus_window(struct srv *s, struct window *w)
{
	struct window *prev = s->active;
	if (w && w->x11_or) return;                                 /* an X11 menu or tip never becomes the active window */
	if (prev == w && s->seat.kb_focus == (w ? w->surf : NULL)) return;
	if (prev && prev != w && prev->mapped) window_dismiss_popups(prev);   /* menus and tips of the window that loses the focus close:
	                                                               nothing of an app stays floating over the window that has it */
	panel_dismiss(s);                                           /* a menu of the shell that had the keyboard loses it */
	s->active = w;
	if (prev && prev != w) window_focus_changed(prev);          /* the title bars change colour */
	if (w) window_focus_changed(w);
	if (prev && prev != w && prev->mapped) window_configure(prev, prev->cfg_w, prev->cfg_h);
	if (w) {
		window_raise(w);
		window_configure(w, w->cfg_w, w->cfg_h);
		seat_set_kb_focus(s, w->surf);
	} else {
		seat_set_kb_focus(s, NULL);
	}
	xwl_focus(s, w);                                            /* the X server's own focus follows */
	srv_flush(s);
}

void srv_set_active(struct srv *s, int active)
{
	struct seat *st = &s->seat;
	s->screen_away = !active;
	if (!active) {
		panel_dismiss(s);
		for (int guard = 0; st->nkeys > 0 && guard < SRV_MAX_KEYS + 1; guard++) srv_key(s, st->keys[0], 0, 0);
		seat_set_kb_focus(s, NULL);
		seat_pointer_leave(s);
	} else {
		/* Callbacks waiting while the screen was away have not missed a frame. */
		struct surface *sf;
		uint32_t now = seat_now();
		wl_list_for_each(sf, &s->surfaces, link) {
			if (!wl_list_empty(&sf->frames)) {
				sf->frames_since = now;
				sf->frames_warned = 0;
			}
		}
		seat_set_kb_focus(s, s->active ? s->active->surf : NULL);
		seat_repick(s, 0);
	}
	srv_flush(s);
	srv_changed(s);
}

int srv_has_keyboard_focus(const struct srv *s) { return s->seat.kb_focus != NULL; }

/* ---- input from vcomp ------------------------------------------------------------------------ */

static void to_surface(struct srv *s, struct surface *sf, double lx, double ly, double *sx, double *sy)
{
	int ox, oy;
	surface_origin(s, sf, &ox, &oy);
	*sx = lx - ox;
	*sy = ly - oy;
}

void srv_pointer_motion(struct srv *s, double lx, double ly, uint32_t time_ms)
{
	struct seat *st = &s->seat;
	struct wl_resource *r;
	if (st->delta.on && hold_locked(s)) {                   /* a game has the mouse: only how far it moved */
		struct surface *f = st->ptr_focus;
		if (hold_send_delta(s, f)) FOR_CLIENT(r, &st->pointers, f->client) ptr_frame(r);
		st->delta.on = 0;
		srv_flush(s);
		return;
	}
	st->px = lx; st->py = ly;
	shell_pointer_at(s, lx, ly);
	if (st->wm_grab) {                                      /* moving, resizing or pressing a title-bar button */
		st->delta.on = 0;
		wm_pointer_motion(s, lx, ly);
		srv_flush(s);
		return;
	}
	double sx = 0, sy = 0;
	struct surface *under;
	if (st->buttons_down > 0 && st->ptr_focus) {
		if (st->drop_from) drop_pick(s, 0);
		under = st->ptr_focus;
		to_surface(s, under, lx, ly, &sx, &sy);
	} else {
		struct hit h = wm_hit(s, lx, ly);
		wm_hover(s, &h);
		under = h.zone == Z_CONTENT ? h.surf : NULL;
		if (under) { sx = h.sx; sy = h.sy; }
		set_ptr_focus(s, under, sx, sy);
	}
	hold_send_delta(s, under);
	st->delta.on = 0;
	hold_check(s);                                          /* (into the part of the window that a hold asked for) */
	if (under) {
		FOR_CLIENT(r, &st->pointers, under->client) {
			wl_pointer_send_motion(r, time_ms, wl_fixed_from_double(sx * surface_units(under)), wl_fixed_from_double(sy * surface_units(under)));
			ptr_frame(r);
		}
	}
	srv_flush(s);
}

void srv_pointer_button(struct srv *s, unsigned code, int pressed, uint32_t time_ms)
{
	struct seat *st = &s->seat;
	if (st->wm_grab) {                                      /* the compositor has the pointer: only its own button ends it */
		if (!pressed && code == st->wm_grab) {
			wm_pointer_release(s);
			struct hit h = wm_hit(s, st->px, st->py);
			wm_hover(s, &h);
			srv_flush(s);
		}
		return;
	}
	if (pressed) {
		drop_cancel(s);
		st->last_button = code;
		st->press_x = st->px; st->press_y = st->py;
		struct hit h = { .zone = Z_NONE };
		if (st->buttons_down == 0) {
			h = wm_hit(s, st->px, st->py);
			struct surface *under = h.zone == Z_CONTENT ? h.surf : NULL;
			set_ptr_focus(s, under, h.sx, h.sy);
		}
		struct surface *target = st->ptr_focus;
		/* A press outside the shell, while one of its panels has the grab, tells the panel and goes no further. */
		if (st->buttons_down == 0 && panel_click_outside(s, target)) {
			st->suppress_release = 1;
			srv_flush(s);
			return;
		}
		/* A press outside the app that has a popup open closes the popups, and goes no further. */
		if (popup_grab_active(s)) {
			struct surface *kf = st->kb_focus;
			if (!target || !kf || target->client != kf->client) {
				popup_dismiss_grabs(s);
				st->suppress_release = 1;
				srv_flush(s);
				return;
			}
		}
		if (st->buttons_down == 0 && code == BTN_LEFT) wm_super_drag(s, &h);      /* Windows key + drag: moves the window */
		if (st->buttons_down == 0 && h.zone != Z_CONTENT && h.zone != Z_NONE) {   /* dots, edges, Windows key + drag: ours */
			if (wm_pointer_press(s, &h, code)) { srv_flush(s); return; }
		}
		if (st->buttons_down == 0) {
			struct window *w = window_of(target);
			struct surface *root = target ? surface_root(target) : NULL;
			if (w && w != s->active) seat_focus_window(s, w);
			else if (w && root->pop == NULL && st->kb_focus != root && !popup_grab_active(s)) seat_set_kb_focus(s, root);
		}
		st->buttons_down++;
	} else {
		if (st->suppress_release) {
			if (st->buttons_down == 0) { st->suppress_release = 0; return; }
		}
		if (code == BTN_LEFT && st->drop_from) drop_pick(s, 1);
		if (st->buttons_down > 0) st->buttons_down--;
	}
	struct surface *target = st->ptr_focus;
	if (target && pressed) xdg_ping_client(s, target->client, 0);     /* clicking in it: is it answering? */
	if (target) {
		uint32_t serial = srv_next_serial(s);
		struct wl_resource *r;
		if (code == BTN_LEFT) st->left_serial = pressed ? serial : 0;
		FOR_CLIENT(r, &st->pointers, target->client) {
			wl_pointer_send_button(r, serial, time_ms, code, pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
			ptr_frame(r);
		}
	}
	if (!pressed && st->buttons_down == 0) seat_repick(s, time_ms);   /* the grab is over: the pointer may be over something else now */
	srv_flush(s);
}

/* Is this client still connected? (A client remembered between events may have gone in the meantime.) */
static int client_alive(struct srv *s, struct wl_client *c)
{
	struct wl_client *x;
	wl_client_for_each(x, wl_display_get_client_list(s->display)) if (x == c) return 1;
	return 0;
}

/* Scrolling: wheel clicks, or two fingers on the touchpad. A finger scroll is a sequence that ends with a stop per axis
   (fingers lifted); the stop always goes to the app that got the scroll, even if the pointer has moved to another app in
   between, so no app is left thinking a scroll is still going on. Each sequence is written to /run/vcomp-debug.log. */
void srv_pointer_axis(struct srv *s, double h, double v, int wheel, int stop, uint32_t time_ms)
{
	struct seat *st = &s->seat;
	static struct wl_client *seq_client;                     /* the app the current finger scroll went to */
	static int seq_on, seq_n;
	static double seq_v, seq_h;
	static uint32_t last_ms;
	struct surface *t = st->ptr_focus;
	struct wl_client *to = t ? t->client : NULL;
	if (!wheel && t) {                                       /* two fingers: this app may want less of it (its .app file: scroll = F) */
		struct window *sw = surface_window(t);
		if (sw && sw->scroll_touchpad > 0 && sw->scroll_touchpad < 1.0) { h *= sw->scroll_touchpad; v *= sw->scroll_touchpad; }
	}
	int moving = h != 0 || v != 0;

	if (moving && (!seq_on || time_ms - last_ms > 1000)) {   /* a new scroll starts */
		struct window *w = t ? surface_window(t) : NULL;
		pid_t pid = 0; uid_t u; gid_t g;
		if (to) wl_client_get_credentials(to, &pid, &u, &g);
		dbg("scroll starts (%s): %s", wheel ? "wheel" : "fingers",
		    !t ? "NOT SENT: no window has the pointer" : w ? w->title : "to a surface that is not a window");
		if (t) dbg("  ... to app pid %d", (int)pid);
		seq_on = 1; seq_n = 0; seq_v = seq_h = 0;
		seq_client = wheel ? NULL : to;
	}
	if (moving) { seq_n++; seq_v += v; seq_h += h; last_ms = time_ms; }
	if (moving && !wheel && seq_client && to != seq_client) {
		dbg("  the pointer moved to another app during the scroll; the rest goes to the new one, the stop to both");
		seq_client = to;
	}

	struct wl_client *targets[2] = { to, NULL };
	if (stop && seq_client && seq_client != to && client_alive(s, seq_client)) targets[1] = seq_client;
	for (int ti = 0; ti < 2; ti++) {
		if (!targets[ti]) continue;
		struct wl_resource *r;
		FOR_CLIENT(r, &st->pointers, targets[ti]) {
			int ver = wl_resource_get_version(r);
			int sent = 0;
			if (moving && ti == 0) {
				if (ver >= WL_POINTER_AXIS_SOURCE_SINCE_VERSION)
					wl_pointer_send_axis_source(r, wheel ? WL_POINTER_AXIS_SOURCE_WHEEL : WL_POINTER_AXIS_SOURCE_FINGER);
				double k = wheel ? 10.0 : 1.0;                  /* a wheel click is worth 10 units, as other compositors do */
				if (v != 0) {
					wl_pointer_send_axis(r, time_ms, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(v * k));
					if (wheel && ver >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION && (int)lround(v)) wl_pointer_send_axis_discrete(r, WL_POINTER_AXIS_VERTICAL_SCROLL, (int)lround(v));
				}
				if (h != 0) {
					wl_pointer_send_axis(r, time_ms, WL_POINTER_AXIS_HORIZONTAL_SCROLL, wl_fixed_from_double(h * k));
					if (wheel && ver >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION && (int)lround(h)) wl_pointer_send_axis_discrete(r, WL_POINTER_AXIS_HORIZONTAL_SCROLL, (int)lround(h));
				}
				sent = 1;
			}
			if (stop && ver >= WL_POINTER_AXIS_STOP_SINCE_VERSION) {
				if (!sent && ver >= WL_POINTER_AXIS_SOURCE_SINCE_VERSION) wl_pointer_send_axis_source(r, WL_POINTER_AXIS_SOURCE_FINGER);
				if (stop & 1) wl_pointer_send_axis_stop(r, time_ms, WL_POINTER_AXIS_VERTICAL_SCROLL);
				if (stop & 2) wl_pointer_send_axis_stop(r, time_ms, WL_POINTER_AXIS_HORIZONTAL_SCROLL);
				sent = 1;
			}
			if (sent) ptr_frame(r);
		}
	}
	if (stop && seq_on && !wheel) {
		dbg("scroll ends: %d steps, %.0f down, %.0f right%s", seq_n, seq_v, seq_h, targets[0] || targets[1] ? "" : " (the stop went nowhere: no app)");
		seq_on = 0; seq_client = NULL;
	}
	srv_flush(s);
}

/* The usual X11 layout of modifier bits, so a real keymap can be added later. */
static uint32_t mod_bit(unsigned code)
{
	switch (code) {
	case KEY_LEFTSHIFT: case KEY_RIGHTSHIFT: return 1;
	case KEY_LEFTCTRL: case KEY_RIGHTCTRL: return 4;
	case KEY_LEFTALT: return 8;
	case KEY_LEFTMETA: case KEY_RIGHTMETA: return 64;
	case KEY_RIGHTALT: return 128;
	}
	return 0;
}

int srv_key(struct srv *s, unsigned code, int pressed, uint32_t time_ms)
{
	struct seat *st = &s->seat;
	uint32_t before = st->mods_depressed | st->mods_locked;
	int have = -1;
	for (int i = 0; i < st->nkeys; i++) if (st->keys[i] == code) have = i;
	if (pressed && have < 0 && st->nkeys < SRV_MAX_KEYS) st->keys[st->nkeys++] = code;
	if (!pressed && have >= 0) st->keys[have] = st->keys[--st->nkeys];
	/* Modifiers held: a bit stays set while any key of that kind is down. */
	uint32_t dep = 0;
	for (int i = 0; i < st->nkeys; i++) dep |= mod_bit(st->keys[i]);
	st->mods_depressed = dep;
	if (pressed && code == KEY_CAPSLOCK) st->mods_locked ^= 2;
	if (pressed && code == KEY_NUMLOCK) st->mods_locked ^= 16;
	int mods_changed = before != (st->mods_depressed | st->mods_locked);
	if (pressed && code == KEY_ESC) drop_cancel(s);
	if (wm_key(s, code, pressed)) { srv_flush(s); return 1; }      /* a window-management shortcut: the app does not see it */
	struct surface *f = st->kb_focus;
	if (!f) return 0;
	if (pressed) xdg_ping_client(s, f->client, 0);                 /* typing into it: is it answering? */
	uint32_t serial = srv_next_serial(s);
	struct wl_resource *r;
	FOR_CLIENT(r, &st->keyboards, f->client) {
		wl_keyboard_send_key(r, serial, time_ms, code, pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
		if (mods_changed) send_modifiers(s, r);
	}
	srv_flush(s);
	return 1;
}

/* ---- wl_pointer, wl_keyboard, wl_seat ------------------------------------------------------------ */

static void pointer_set_cursor(struct wl_client *c, struct wl_resource *r, uint32_t serial, struct wl_resource *surf, int32_t x, int32_t y)
{
	/* The compositor's own arrow is always used, except that an app may ask for none over its own window: games draw their own
	   pointer, and there would be two. */
	(void)serial; (void)x; (void)y;
	struct srv *s = wl_resource_get_user_data(r);
	struct seat *st = &s->seat;
	if (!st->ptr_focus || st->ptr_focus->client != c || st->cursor_off == !surf) return;
	st->cursor_off = !surf;
	srv_changed(s);
}

static void release_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static const struct wl_pointer_interface pointer_impl = { pointer_set_cursor, release_req };
static const struct wl_keyboard_interface keyboard_impl = { release_req };

static void unlink_resource(struct wl_resource *r) { wl_list_remove(wl_resource_get_link(r)); }

static void seat_get_pointer(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *r = wl_resource_create(client, &wl_pointer_interface, MIN(wl_resource_get_version(res), 7), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &pointer_impl, s, unlink_resource);
	wl_list_insert(&s->seat.pointers, wl_resource_get_link(r));
	struct surface *f = s->seat.ptr_focus;
	if (f && f->client == client) {
		double sx, sy;
		to_surface(s, f, s->seat.px, s->seat.py, &sx, &sy);
		wl_pointer_send_enter(r, srv_next_serial(s), f->res, wl_fixed_from_double(sx * surface_units(f)), wl_fixed_from_double(sy * surface_units(f)));
		ptr_frame(r);
	}
}

static void seat_get_keyboard(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *r = wl_resource_create(client, &wl_keyboard_interface, MIN(wl_resource_get_version(res), 7), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &keyboard_impl, s, unlink_resource);
	wl_list_insert(&s->seat.keyboards, wl_resource_get_link(r));
	int us = keyboard_us();                 /* looked up for each app, as the installer stick can change it */
	wl_keyboard_send_keymap(r, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, s->seat.keymap_fd[us], s->seat.keymap_size[us]);
	/* Key repeat: 30 per second after 400 ms. */
	if (wl_resource_get_version(r) >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) wl_keyboard_send_repeat_info(r, 30, 400);
	struct surface *f = s->seat.kb_focus;
	if (f && f->client == client) keyboard_enter(s, r, f);
}

static void seat_get_touch(struct wl_client *c, struct wl_resource *res, uint32_t id)
{
	(void)c; (void)id;
	wl_resource_post_error(res, WL_SEAT_ERROR_MISSING_CAPABILITY, "this seat has no touch screen (touch is off)");
}

static const struct wl_seat_interface seat_impl = { seat_get_pointer, seat_get_keyboard, seat_get_touch, release_req };

static void seat_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_seat_interface, MIN(version, 7), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &seat_impl, data, NULL);
	wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
	if (wl_resource_get_version(r) >= WL_SEAT_NAME_SINCE_VERSION) wl_seat_send_name(r, "seat0");
}

/* ---- the clipboard ------------------------------------------------------------------------------ */

static void offer_accept(struct wl_client *c, struct wl_resource *r, uint32_t serial, const char *mime) { (void)c; (void)r; (void)serial; (void)mime; }
static void offer_finish(struct wl_client *c, struct wl_resource *r) { (void)c; (void)r; }
static void offer_set_actions(struct wl_client *c, struct wl_resource *r, uint32_t a, uint32_t p) { (void)c; (void)r; (void)a; (void)p; }

/* ---- a picture held by the compositor (the Snipping app's screenshot): written to the reader's pipe a piece at a time ---- */

#define MAX_WJOBS 16
struct wjob {
	struct wl_list link;
	struct srv *s;
	int fd;
	struct blob *blob;
	size_t off;
	struct wl_event_source *src;
};

static void blob_unref(struct blob *b)
{
	if (b && --b->ref <= 0) { free(b->p); free(b); }
}

static void wjob_done(struct wjob *j)
{
	if (j->src) wl_event_source_remove(j->src);
	wl_list_remove(&j->link);
	close(j->fd);
	blob_unref(j->blob);
	free(j);
}

static int wjob_writable(int fd, uint32_t mask, void *data)
{
	struct wjob *j = data;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) { wjob_done(j); return 0; }
	while (j->off < j->blob->n) {
		ssize_t r = write(fd, j->blob->p + j->off, j->blob->n - j->off);
		if (r < 0) {
			if (errno == EINTR) continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;      /* the reader has not caught up: wait */
			break;                                                       /* it closed its end, or something is wrong: stop */
		}
		j->off += (size_t)r;
	}
	wjob_done(j);
	return 0;
}

static void write_blob(struct srv *s, struct blob *b, int fd)
{
	if (wl_list_length(&s->blob_jobs) >= MAX_WJOBS) return;
	int out = dup(fd);
	if (out < 0) return;
	struct stat st;
	if (fstat(out, &st) == 0 && S_ISREG(st.st_mode)) {                   /* a file (epoll cannot watch it): it never blocks */
		size_t off = 0;
		while (off < b->n) {
			ssize_t r = write(out, b->p + off, b->n - off);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) break;
			off += (size_t)r;
		}
		close(out);
		return;
	}
	int fl = fcntl(out, F_GETFL);
	if (fl >= 0) fcntl(out, F_SETFL, fl | O_NONBLOCK);
	struct wjob *j = calloc(1, sizeof *j);
	if (!j) { close(out); return; }
	j->s = s; j->fd = out; j->blob = b; b->ref++;
	wl_list_insert(&s->blob_jobs, &j->link);
	j->src = wl_event_loop_add_fd(s->loop, out, WL_EVENT_WRITABLE, wjob_writable, j);
	if (!j->src) wjob_done(j);
}

static void offer_receive(struct wl_client *client, struct wl_resource *res, const char *mime, int32_t fd)
{
	struct data_offer *o = wl_resource_get_user_data(res);
	struct srv *s = o->src ? o->src->srv : NULL;
	/* Only the app that has the keyboard focus may read the clipboard. */
	if (o->src && s && s->seat.kb_focus && s->seat.kb_focus->client == client && s->seat.selection == o->src) {
		for (int i = 0; i < o->src->nmime; i++)
			if (!strcmp(o->src->mime[i], mime)) {
				if (o->src->blob) write_blob(s, o->src->blob, fd);
				else if (o->src->res) wl_data_source_send_send(o->src->res, mime, fd);
				else if (o->src->send) o->src->send(o->src, mime, fd);   /* an X11 app's clipboard (xwayland.c) */
				break;
			}
	}
	close(fd);
}

static void offer_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static const struct wl_data_offer_interface offer_impl = { offer_accept, offer_receive, offer_destroy_req, offer_finish, offer_set_actions };

static void offer_resource_destroy(struct wl_resource *res)
{
	struct data_offer *o = wl_resource_get_user_data(res);
	if (o->src) wl_list_remove(&o->link);
	free(o);
}

static void source_offer(struct wl_client *c, struct wl_resource *res, const char *mime)
{
	(void)c;
	struct data_source *src = wl_resource_get_user_data(res);
	if (src->nmime >= SRV_MAX_MIMES || strlen(mime) > 255) return;
	char *copy = strdup(mime);
	if (copy) src->mime[src->nmime++] = copy;
}

static void source_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void source_set_actions(struct wl_client *c, struct wl_resource *r, uint32_t a) { (void)c; (void)r; (void)a; }

static const struct wl_data_source_interface source_impl = { source_offer, source_destroy_req, source_set_actions };

static void source_resource_destroy(struct wl_resource *res)
{
	struct data_source *src = wl_resource_get_user_data(res);
	struct srv *s = src->srv;
	struct data_offer *o, *tmp;
	wl_list_for_each_safe(o, tmp, &src->offers, link) { wl_list_remove(&o->link); wl_list_init(&o->link); o->src = NULL; }
	if (s->seat.selection == src) {
		s->seat.selection = NULL;
		if (s->seat.kb_focus) send_selection_to(s, s->seat.kb_focus->client);
		xwl_selection_changed(s);
	}
	for (int i = 0; i < src->nmime; i++) free(src->mime[i]);
	free(src);
}

static void send_selection_to(struct srv *s, struct wl_client *client)
{
	struct seat *st = &s->seat;
	struct wl_resource *dev;
	FOR_CLIENT(dev, &st->data_devices, client) {
		struct data_source *src = st->selection;
		if (!src) { wl_data_device_send_selection(dev, NULL); continue; }
		struct data_offer *o = calloc(1, sizeof *o);
		if (!o) { wl_client_post_no_memory(client); return; }
		o->res = wl_resource_create(client, &wl_data_offer_interface, wl_resource_get_version(dev), 0);
		if (!o->res) { free(o); wl_client_post_no_memory(client); return; }
		o->src = src;
		wl_list_insert(&src->offers, &o->link);
		wl_resource_set_implementation(o->res, &offer_impl, o, offer_resource_destroy);
		wl_data_device_send_data_offer(dev, o->res);
		for (int i = 0; i < src->nmime; i++) wl_data_offer_send_offer(o->res, src->mime[i]);
		wl_data_device_send_selection(dev, o->res);
	}
}

/* A source is no longer the clipboard: an app's source is told so; the compositor's own is freed. */
static void retire_source(struct data_source *old)
{
	if (old->res) { wl_data_source_send_cancelled(old->res); return; }
	struct data_offer *o, *tmp;
	wl_list_for_each_safe(o, tmp, &old->offers, link) { wl_list_remove(&o->link); wl_list_init(&o->link); o->src = NULL; }
	if (old->gone) old->gone(old);
	for (int i = 0; i < old->nmime; i++) free(old->mime[i]);
	blob_unref(old->blob);
	free(old);
}

/* A source the compositor made for an X11 app becomes the clipboard, or (NULL) the clipboard is emptied (xwayland.c). */
void seat_set_source(struct srv *s, struct data_source *src)
{
	struct seat *st = &s->seat;
	if (src) wl_list_init(&src->offers);
	struct data_source *old = st->selection;
	st->selection = src;
	if (old) retire_source(old);
	if (st->kb_focus) { send_selection_to(s, st->kb_focus->client); srv_flush(s); }
}

/* Bytes for a reader of the clipboard (an X11 app's data, xwayland.c), written a piece at a time as the reader takes them. */
void seat_write_data(struct srv *s, const unsigned char *p, size_t n, int fd)
{
	struct blob *b = calloc(1, sizeof *b);
	unsigned char *copy = malloc(n ? n : 1);
	if (!b || !copy) { free(b); free(copy); return; }
	if (n) memcpy(copy, p, n);
	b->p = copy; b->n = n; b->ref = 1;
	write_blob(s, b, fd);
	blob_unref(b);
}

/* Put a PNG picture on the clipboard as the compositor's own (the app that made it may quit). */
int seat_set_png(struct srv *s, const unsigned char *png, size_t n)
{
	struct seat *st = &s->seat;
	struct data_source *src = calloc(1, sizeof *src);
	struct blob *b = calloc(1, sizeof *b);
	char *mime = strdup("image/png");
	unsigned char *copy = malloc(n);
	if (!src || !b || !mime || !copy) { free(src); free(b); free(mime); free(copy); return -1; }
	memcpy(copy, png, n);
	b->p = copy; b->n = n; b->ref = 1;
	src->srv = s; src->blob = b;
	wl_list_init(&src->offers);
	src->mime[0] = mime; src->nmime = 1;
	struct data_source *old = st->selection;
	st->selection = src;
	if (old) retire_source(old);
	if (st->kb_focus) { send_selection_to(s, st->kb_focus->client); srv_flush(s); }
	xwl_selection_changed(s);
	return 0;
}

static void device_start_drag(struct wl_client *c, struct wl_resource *r, struct wl_resource *source, struct wl_resource *origin, struct wl_resource *icon, uint32_t serial)
{
	(void)c; (void)r; (void)origin; (void)icon; (void)serial;
	if (source) wl_data_source_send_cancelled(source);          /* drag and drop is not supported yet */
}

static void device_set_selection(struct wl_client *client, struct wl_resource *res, struct wl_resource *source_res, uint32_t serial)
{
	(void)serial;
	struct srv *s = wl_resource_get_user_data(res);
	struct seat *st = &s->seat;
	struct data_source *src = source_res ? wl_resource_get_user_data(source_res) : NULL;
	/* Only the app that has the keyboard focus may change the clipboard. */
	if (!st->kb_focus || st->kb_focus->client != client) {
		if (src) wl_data_source_send_cancelled(src->res);
		return;
	}
	if (st->selection == src) return;
	struct data_source *old = st->selection;
	st->selection = src;
	if (old) retire_source(old);
	send_selection_to(s, client);
	xwl_selection_changed(s);
	srv_flush(s);
}

static const struct wl_data_device_interface device_impl = { device_start_drag, device_set_selection, release_req };

static void mgr_create_source(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct data_source *src = calloc(1, sizeof *src);
	if (!src) { wl_client_post_no_memory(client); return; }
	src->srv = s;
	src->client = client;
	wl_list_init(&src->offers);
	src->res = wl_resource_create(client, &wl_data_source_interface, wl_resource_get_version(res), id);
	if (!src->res) { free(src); wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(src->res, &source_impl, src, source_resource_destroy);
}

static void mgr_get_device(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *seat)
{
	(void)seat;
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *r = wl_resource_create(client, &wl_data_device_interface, wl_resource_get_version(res), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &device_impl, s, unlink_resource);
	wl_list_insert(&s->seat.data_devices, wl_resource_get_link(r));
	if (s->seat.kb_focus && s->seat.kb_focus->client == client) send_selection_to(s, client);
}

static const struct wl_data_device_manager_interface mgr_impl = { mgr_create_source, mgr_get_device, NULL };

static void mgr_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_data_device_manager_interface, MIN(version, 3), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &mgr_impl, data, NULL);
}

/* ---- setup and teardown ----------------------------------------------------------------------------- */

int seat_init(struct srv *s)
{
	struct seat *st = &s->seat;
	if (drop_init(s)) return -1;
	wl_list_init(&st->pointers);
	wl_list_init(&st->keyboards);
	wl_list_init(&st->data_devices);
	wl_list_init(&s->blob_jobs);
	st->px = s->out.width / s->out.scale / 2.0;
	st->py = s->out.height / s->out.scale / 2.0;
	char *map = malloc(vcomp_keymap_size + 200);
	if (!map) return -1;
	int bad = 0;
	for (int us = 0; us < 2; us++) {
		if (us) st->keymap_size[us] = (uint32_t)vcomp_keymap_us(map);
		else memcpy(map, vcomp_keymap, st->keymap_size[us] = (uint32_t)vcomp_keymap_size);
		st->keymap_fd[us] = memfd_create("vcomp-keymap", MFD_CLOEXEC);
		bad |= st->keymap_fd[us] < 0 || write(st->keymap_fd[us], map, st->keymap_size[us]) != (ssize_t)st->keymap_size[us];
	}
	free(map);
	if (bad) return -1;
	if (!wl_global_create(s->display, &wl_seat_interface, 7, s, seat_bind)) return -1;
	if (!wl_global_create(s->display, &wl_data_device_manager_interface, 3, s, mgr_bind)) return -1;
	return 0;
}

void seat_finish(struct srv *s)
{
	struct wjob *j, *tmp;
	wl_list_for_each_safe(j, tmp, &s->blob_jobs, link) wjob_done(j);
	if (s->seat.selection && !s->seat.selection->res) { retire_source(s->seat.selection); s->seat.selection = NULL; }
	for (int us = 0; us < 2; us++) if (s->seat.keymap_fd[us] >= 0) close(s->seat.keymap_fd[us]);
}

/* A surface is being destroyed: nothing may point at it any more. */
void seat_surface_gone(struct srv *s, struct surface *sf)
{
	struct seat *st = &s->seat;
	hold_surface_gone(s, sf);
	if (st->pinch == sf) srv_pinch_end(s, 1, seat_now());
	if (st->ptr_focus == sf) { drop_cancel(s); st->ptr_focus = NULL; st->buttons_down = 0; }
	if (st->kb_focus == sf) st->kb_focus = NULL;
}
