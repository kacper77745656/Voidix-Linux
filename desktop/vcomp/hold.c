/* hold.c: a game takes the mouse (2026-12-25).

   zwp_relative_pointer_manager_v1 (protocol/relative-pointer-unstable-v1.xml): how far the mouse moved, also when the pointer
   cannot go any further. zwp_pointer_constraints_v1 (protocol/pointer-constraints-unstable-v1.xml): the pointer stays where it
   is (a lock: looking around in a 3D game) or inside the window (a confinement: maps that scroll at the edge).

   Without these a game's view stops turning when the pointer reaches the edge of the screen. X11 games get both through
   Xwayland, which also makes them out of the X11 ways (grabs, putting the pointer back in the middle again and again).

   A hold is in force only while its window is the active one, has the keyboard and is under the pointer. So the way out is
   always there: the Windows key, Alt+Tab, a window that opens and the lock screen all take the keyboard away, and the pointer is
   free at once. A game that is given the keyboard back has its hold again. While the pointer is locked it is not shown. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "relative-pointer-unstable-v1-server-protocol.h"
#include "pointer-constraints-unstable-v1-server-protocol.h"
#include <math.h>
#include <stdlib.h>

struct hold {
	struct wl_list link;                    /* seat.holds */
	struct srv *srv;
	struct wl_resource *res;                /* zwp_locked_pointer_v1 or zwp_confined_pointer_v1 */
	struct surface *sf;                     /* NULL: the surface is gone, or a one-time hold has ended. It never comes back */
	int confine, once;
	struct rgn *rgn, *next;                 /* where it holds (NULL: the whole surface): in force, and from the next commit on */
	int next_set;
	double hint_x, hint_y, next_x, next_y;  /* a lock: where the app says its own pointer is (surface coordinates) */
	int hint, next_hint;
};

static void destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void unlink_resource(struct wl_resource *r) { wl_list_remove(wl_resource_get_link(r)); }

#define FOR_CLIENT(res, list, cl) wl_resource_for_each(res, list) if (wl_resource_get_client(res) == (cl))

/* ---- how far the mouse moved -------------------------------------------------------------------------------------------- */

static const struct zwp_relative_pointer_v1_interface relative_impl = { destroy_req };

static void get_relative(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *pointer)
{
	(void)pointer;                                             /* (there is one seat) */
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *r = wl_resource_create(c, &zwp_relative_pointer_v1_interface, wl_resource_get_version(res), id);
	if (!r) { wl_client_post_no_memory(c); return; }
	wl_resource_set_implementation(r, &relative_impl, s, unlink_resource);
	wl_list_insert(&s->seat.relatives, wl_resource_get_link(r));
}

static const struct zwp_relative_pointer_manager_v1_interface relative_manager_impl = { destroy_req, get_relative };

/* The movement that is being handled goes to the app of this surface, before the pointer's new place and in the same frame.
   1 if anything was sent. dx, dy are in the surface's coordinates; ux, uy are the mouse's own steps, which no scale changes. */
int hold_send_delta(struct srv *s, struct surface *sf)
{
	struct seat *st = &s->seat;
	if (!st->delta.on || !sf) return 0;
	double k = surface_units(sf);
	struct wl_resource *r;
	int n = 0;
	FOR_CLIENT(r, &st->relatives, sf->client) {
		zwp_relative_pointer_v1_send_relative_motion(r, (uint32_t)(st->delta.us >> 32), (uint32_t)st->delta.us,
			wl_fixed_from_double(st->delta.dx * k), wl_fixed_from_double(st->delta.dy * k),
			wl_fixed_from_double(st->delta.ux), wl_fixed_from_double(st->delta.uy));
		n++;
	}
	return n > 0;
}

/* ---- when a hold is in force --------------------------------------------------------------------------------------------- */

static int inside(const struct hold *h, double lx, double ly)
{
	int ox, oy, w, hh, k = surface_units(h->sf);
	surface_origin(h->srv, h->sf, &ox, &oy);
	surface_logical_size(h->sf, &w, &hh);
	double x = lx - ox, y = ly - oy;
	if (x < 0 || y < 0 || x >= w || y >= hh) return 0;
	int px = (int)floor(x * k), py = (int)floor(y * k);
	return rgn_contains(h->sf->input, px, py) && rgn_contains(h->rgn, px, py);
}

static int may_hold(const struct hold *h)
{
	const struct srv *s = h->srv;
	const struct seat *st = &s->seat;
	struct window *w = h->sf ? surface_window(h->sf) : NULL;
	return w && !s->screen_away && !st->wm_grab && s->active == w && st->ptr_focus == h->sf && st->kb_focus && surface_window(st->kb_focus) == w;
}

static void hold_end(struct hold *h, int tell)
{
	struct srv *s = h->srv;
	struct seat *st = &s->seat;
	st->hold = NULL;
	if (tell && h->confine) zwp_confined_pointer_v1_send_unconfined(h->res);
	else if (tell) zwp_locked_pointer_v1_send_unlocked(h->res);
	/* The app drew its own pointer while the real one stood still: the real one goes on from there. */
	if (!h->confine && h->hint && h->sf) {
		int ox, oy, k = surface_units(h->sf);
		surface_origin(s, h->sf, &ox, &oy);
		double x = ox + h->hint_x / k, y = oy + h->hint_y / k;
		if (inside(h, x, y)) { st->px = x; st->py = y; st->warped = 1; }
	}
	if (tell && h->once) h->sf = NULL;
	srv_changed(s);                                            /* the pointer is shown again, and vcomp moves it */
}

/* Something changed that decides who holds the pointer: the focus, a window, a commit. */
void hold_check(struct srv *s)
{
	struct seat *st = &s->seat;
	if (st->hold) {
		if (may_hold(st->hold)) return;
		hold_end(st->hold, 1);
	}
	struct hold *h;
	wl_list_for_each(h, &st->holds, link) {
		if (!may_hold(h) || !inside(h, st->px, st->py)) continue;
		st->hold = h;
		if (h->confine) zwp_confined_pointer_v1_send_confined(h->res); else zwp_locked_pointer_v1_send_locked(h->res);
		srv_changed(s);
		return;
	}
}

int hold_locked(const struct srv *s) { return s->seat.hold && !s->seat.hold->confine; }

/* The mouse moved by dx, dy (logical pixels; ux, uy without acceleration) and the pointer would go to x, y. 1: it stays where it
   is. 0: it goes to x, y, which are changed when it has to stay inside. srv_pointer_motion comes next and tells the apps. */
int srv_pointer_delta(struct srv *s, double dx, double dy, double ux, double uy, uint64_t us, double *x, double *y)
{
	struct seat *st = &s->seat;
	st->delta.on = 1;
	st->delta.dx = dx; st->delta.dy = dy; st->delta.ux = ux; st->delta.uy = uy; st->delta.us = us;
	struct hold *h = st->hold;
	if (!h) return 0;
	if (!h->confine) return 1;
	int ox, oy, w, hh, k = surface_units(h->sf);
	surface_origin(s, h->sf, &ox, &oy);
	surface_logical_size(h->sf, &w, &hh);
	double x0 = ox, y0 = oy, x1 = ox + w, y1 = oy + hh;
	if (h->rgn && h->rgn->n == 1 && h->rgn->op[0].add) {       /* one rectangle, as nearly always: right up to its edges */
		const struct rect *r = &h->rgn->op[0].r;
		x0 = fmax(x0, ox + (double)r->x / k); x1 = fmin(x1, ox + (double)(r->x + r->w) / k);
		y0 = fmax(y0, oy + (double)r->y / k); y1 = fmin(y1, oy + (double)(r->y + r->h) / k);
	}
	double nx = fmax(x0, fmin(*x, x1 - 1.0 / k)), ny = fmax(y0, fmin(*y, y1 - 1.0 / k));
	if (inside(h, nx, ny)) { *x = nx; *y = ny; }
	else if (inside(h, nx, st->py)) { *x = nx; *y = st->py; }  /* along the edge of a region with corners */
	else if (inside(h, st->px, ny)) { *x = st->px; *y = ny; }
	else { *x = st->px; *y = st->py; }
	return 0;
}

/* The pointer was put somewhere else (the end of a lock): 1 once, with the place. */
int srv_pointer_warped(struct srv *s, double *x, double *y)
{
	if (!s->seat.warped) return 0;
	s->seat.warped = 0;
	*x = s->seat.px; *y = s->seat.py;
	return 1;
}

/* ---- the apps' requests --------------------------------------------------------------------------------------------------- */

static void set_hint(struct wl_client *c, struct wl_resource *res, wl_fixed_t x, wl_fixed_t y)
{
	(void)c;
	struct hold *h = wl_resource_get_user_data(res);
	h->next_x = wl_fixed_to_double(x); h->next_y = wl_fixed_to_double(y);
	h->next_hint = 1;
}

static void set_region(struct wl_client *c, struct wl_resource *res, struct wl_resource *region)
{
	struct hold *h = wl_resource_get_user_data(res);
	struct rgn *copy = NULL;
	if (region && !(copy = rgn_copy(region_of(region)))) { wl_client_post_no_memory(c); return; }
	free(h->next);
	h->next = copy;
	h->next_set = 1;
}

static const struct zwp_locked_pointer_v1_interface locked_impl = { destroy_req, set_hint, set_region };
static const struct zwp_confined_pointer_v1_interface confined_impl = { destroy_req, set_region };

static void hold_free(struct wl_resource *res)
{
	struct hold *h = wl_resource_get_user_data(res);
	struct srv *s = h->srv;
	wl_list_remove(&h->link);
	if (s->seat.hold == h) hold_end(h, 0);
	free(h->rgn);
	free(h->next);
	free(h);
}

/* A surface was committed: what its holds were given since the last commit is in force. */
void hold_commit(struct surface *sf)
{
	struct seat *st = &sf->srv->seat;
	struct hold *h;
	int changed = 0;
	wl_list_for_each(h, &st->holds, link) {
		if (h->sf != sf) continue;
		if (h->next_hint) { h->hint_x = h->next_x; h->hint_y = h->next_y; h->hint = 1; h->next_hint = 0; }
		if (h->next_set) {
			free(h->rgn);
			h->rgn = h->next;
			h->next = NULL;
			h->next_set = 0;
			changed = 1;
		}
		if (h != st->hold) changed = 1;                    /* (its first picture may only have come now) */
	}
	if (changed) hold_check(sf->srv);
}

void hold_surface_gone(struct srv *s, struct surface *sf)
{
	struct hold *h;
	wl_list_for_each(h, &s->seat.holds, link) {
		if (h->sf != sf) continue;
		h->sf = NULL;
		if (s->seat.hold == h) hold_end(h, 1);
	}
}

static void new_hold(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *surface, struct wl_resource *region, uint32_t lifetime, int confine)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct surface *sf = wl_resource_get_user_data(surface);
	struct hold *h;
	wl_list_for_each(h, &s->seat.holds, link)
		if (h->sf == sf) {
			wl_resource_post_error(res, ZWP_POINTER_CONSTRAINTS_V1_ERROR_ALREADY_CONSTRAINED, "this surface holds the pointer already");
			return;
		}
	h = calloc(1, sizeof *h);
	if (h) h->res = wl_resource_create(c, confine ? &zwp_confined_pointer_v1_interface : &zwp_locked_pointer_v1_interface, wl_resource_get_version(res), id);
	if (!h || !h->res || (region && !(h->rgn = rgn_copy(region_of(region))))) {
		if (h && h->res) wl_resource_destroy(h->res);
		free(h);
		wl_client_post_no_memory(c);
		return;
	}
	h->srv = s;
	h->sf = sf;
	h->confine = confine;
	h->once = lifetime == ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT;
	wl_resource_set_implementation(h->res, confine ? (const void *)&confined_impl : (const void *)&locked_impl, h, hold_free);
	wl_list_insert(&s->seat.holds, &h->link);
	hold_check(s);
	srv_flush(s);
}

static void lock_pointer(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *surface, struct wl_resource *pointer,
                         struct wl_resource *region, uint32_t lifetime)
{ (void)pointer; new_hold(c, res, id, surface, region, lifetime, 0); }

static void confine_pointer(struct wl_client *c, struct wl_resource *res, uint32_t id, struct wl_resource *surface, struct wl_resource *pointer,
                            struct wl_resource *region, uint32_t lifetime)
{ (void)pointer; new_hold(c, res, id, surface, region, lifetime, 1); }

static const struct zwp_pointer_constraints_v1_interface constraints_impl = { destroy_req, lock_pointer, confine_pointer };

static void relative_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &zwp_relative_pointer_manager_v1_interface, (int)version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &relative_manager_impl, data, NULL);
}

static void constraints_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &zwp_pointer_constraints_v1_interface, (int)version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &constraints_impl, data, NULL);
}

int hold_init(struct srv *s)
{
	wl_list_init(&s->seat.relatives);
	wl_list_init(&s->seat.holds);
	return wl_global_create(s->display, &zwp_relative_pointer_manager_v1_interface, 1, s, relative_bind) &&
	       wl_global_create(s->display, &zwp_pointer_constraints_v1_interface, 1, s, constraints_bind) ? 0 : -1;
}
