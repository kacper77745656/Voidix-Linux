/* Subsurfaces: a surface drawn at a place inside another one (wl_subcompositor, wl_subsurface). GTK and Firefox draw
   their windows this way (the web page is a subsurface of the window). A subsurface is "synchronized" by default: its
   commits are kept until the parent commits, so a window and its parts always change together. Also here: finding which
   surface of such a tree is under the pointer, and drawing the tree. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <math.h>
#include <stdlib.h>

/* ---- the tree ----------------------------------------------------------------------------------- */

void sub_surface_init(struct surface *sf)
{
	wl_list_init(&sf->stack);
	sf->self.surf = sf;
	wl_list_insert(&sf->stack, &sf->self.link);
}

int sub_effectively_sync(const struct surface *sf)
{
	for (int i = 0; sf->sub && i < 64; i++) {
		if (sf->sub->sync || !sf->sub->parent) return 1;
		sf = sf->sub->parent;
	}
	return 0;
}

/* Damage the surface and everything below it in the tree. */
static void damage_tree(struct srv *s, struct surface *sf)
{
	srv_damage_phys(s, surface_phys_rect(s, sf));
	struct subsurf *e;
	wl_list_for_each(e, &sf->stack, link)
		if (e != &sf->self && e->surf) damage_tree(s, e->surf);
}

void sub_after_commit(struct surface *sf)
{
	struct srv *s = sf->srv;
	struct subsurf *e, *tmp;
	wl_list_for_each_safe(e, tmp, &sf->stack, link) {
		if (e == &sf->self || !e->surf) continue;
		if (e->pend_set) {
			e->pend_set = 0;
			if (e->pend_x != e->x || e->pend_y != e->y) {
				damage_tree(s, e->surf);
				e->x = e->pend_x;
				e->y = e->pend_y;
				damage_tree(s, e->surf);
				srv_changed(s);
			}
		}
		if (e->surf->has_cache) surface_apply_cache(e->surf);
	}
}

/* The surface is going away: its subsurfaces lose their parent, and it leaves its own parent. */
void sub_surface_gone(struct surface *sf)
{
	struct subsurf *e, *tmp;
	wl_list_for_each_safe(e, tmp, &sf->stack, link) {
		if (e == &sf->self) continue;
		wl_list_remove(&e->link);
		wl_list_init(&e->link);
		e->parent = NULL;
	}
	if (sf->sub) {
		struct subsurf *sub = sf->sub;
		wl_list_remove(&sub->link);
		wl_list_init(&sub->link);
		sub->surf = NULL;                   /* the wl_subsurface object stays, doing nothing */
		sub->parent = NULL;
		sf->sub = NULL;
	}
	surface_drop_cache(sf);
}

/* ---- drawing and picking ----------------------------------------------------------------------- */

void sub_render(struct srv *s, struct surface *root, struct rect only, int corner, float alpha)
{
	struct subsurf *e;
	wl_list_for_each(e, &root->stack, link) {                       /* bottom first */
		if (e == &root->self) srv_render_surface(s, root, only, corner, alpha);
		else if (e->surf) sub_render(s, e->surf, only, corner, alpha);
	}
}

struct surface *sub_pick(struct srv *s, struct surface *root, double lx, double ly, double *sx, double *sy)
{
	struct subsurf *e;
	wl_list_for_each_reverse(e, &root->stack, link) {               /* topmost first */
		if (e != &root->self) {
			struct surface *r = e->surf ? sub_pick(s, e->surf, lx, ly, sx, sy) : NULL;
			if (r) return r;
			continue;
		}
		if (!surface_has_picture(root) || !surface_visible(root)) continue;
		int ox, oy;
		surface_origin(s, root, &ox, &oy);
		double x = lx - ox, y = ly - oy;
		int w, h;
		surface_logical_size(root, &w, &h);
		if (x < 0 || y < 0 || x >= w || y >= h) continue;
		int k = surface_units(root);                  /* (an input region is in the client's surface coordinates) */
		if (!rgn_contains(root->input, (int)floor(x * k), (int)floor(y * k))) continue;
		*sx = x; *sy = y;
		return root;
	}
	return NULL;
}

/* ---- wl_subsurface ----------------------------------------------------------------------------- */

static const struct wl_subsurface_interface subsurface_impl;

static struct subsurf *sub_of(struct wl_resource *res) { return wl_resource_get_user_data(res); }

static void sub_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void sub_set_position(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y)
{
	(void)c;
	struct subsurf *sub = sub_of(res);
	if (!sub->surf) return;
	sub->pend_x = x; sub->pend_y = y; sub->pend_set = 1;      /* takes effect when the parent commits */
}

/* The sibling must be the parent or another subsurface of the same parent. */
static struct subsurf *sibling_entry(struct subsurf *sub, struct wl_resource *sibling_res)
{
	struct surface *sib = wl_resource_get_user_data(sibling_res);
	if (!sub->parent) return NULL;
	if (sib == sub->parent) return &sib->self;
	if (sib != sub->surf && sib->sub && sib->sub->parent == sub->parent) return sib->sub;
	return NULL;
}

static void sub_place(struct wl_resource *res, struct wl_resource *sibling_res, int above)
{
	struct subsurf *sub = sub_of(res);
	if (!sub->surf || !sub->parent) return;
	struct subsurf *t = sibling_entry(sub, sibling_res);
	if (!t) { wl_resource_post_error(res, WL_SUBSURFACE_ERROR_BAD_SURFACE, "the sibling is not the parent or a subsurface of it"); return; }
	wl_list_remove(&sub->link);
	if (above) wl_list_insert(&t->link, &sub->link);
	else wl_list_insert(t->link.prev, &sub->link);
	srv_damage_phys(sub->surf->srv, surface_phys_rect(sub->surf->srv, sub->surf));
	srv_changed(sub->surf->srv);
}

static void sub_place_above(struct wl_client *c, struct wl_resource *res, struct wl_resource *sib) { (void)c; sub_place(res, sib, 1); }
static void sub_place_below(struct wl_client *c, struct wl_resource *res, struct wl_resource *sib) { (void)c; sub_place(res, sib, 0); }

static void sub_set_sync(struct wl_client *c, struct wl_resource *res)
{
	(void)c;
	struct subsurf *sub = sub_of(res);
	sub->sync = 1;
}

static void sub_set_desync(struct wl_client *c, struct wl_resource *res)
{
	(void)c;
	struct subsurf *sub = sub_of(res);
	sub->sync = 0;
	if (sub->surf && sub->surf->has_cache && !sub_effectively_sync(sub->surf)) surface_apply_cache(sub->surf);
}

static const struct wl_subsurface_interface subsurface_impl = {
	.destroy = sub_destroy_req,
	.set_position = sub_set_position,
	.place_above = sub_place_above,
	.place_below = sub_place_below,
	.set_sync = sub_set_sync,
	.set_desync = sub_set_desync,
};

static void subsurface_resource_destroy(struct wl_resource *res)
{
	struct subsurf *sub = sub_of(res);
	struct surface *sf = sub->surf;
	if (sf) {                               /* the surface stays, but is no longer shown */
		struct srv *s = sf->srv;
		damage_tree(s, sf);
		wl_list_remove(&sub->link);
		sf->sub = NULL;
		surface_drop_cache(sf);
		srv_changed(s);
	}
	free(sub);
}

/* ---- wl_subcompositor -------------------------------------------------------------------------- */

static void subcomp_destroy(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

/* How deep subsurfaces may be nested. GTK and Firefox use one or two levels. Without a limit an app could build a chain
   so long that drawing it (one function call per level) overruns the stack, or, past the 64 levels the loop below looks at,
   close a chain into a ring: both end the whole desktop (review 2026-11). */
#define SUB_MAX_DEPTH 16

static int is_ancestor(const struct surface *anc, const struct surface *sf)
{
	for (int i = 0; sf && i < 64; i++) {
		if (sf == anc) return 1;
		sf = sf->sub ? sf->sub->parent : NULL;
	}
	return 0;
}

/* How many levels are above this surface (0: it is nobody's subsurface). */
static int levels_above(const struct surface *sf)
{
	int d = 0;
	while (sf->sub && sf->sub->parent && d <= SUB_MAX_DEPTH) { sf = sf->sub->parent; d++; }
	return d;
}

/* How many levels of subsurfaces hang below this surface (0: none). Every tree is at most SUB_MAX_DEPTH deep, so this ends. */
static int levels_below(const struct surface *sf, int budget)
{
	int best = 0;
	const struct subsurf *e;
	if (budget <= 0) return 0;
	wl_list_for_each(e, &sf->stack, link) {
		if (e == &sf->self || !e->surf) continue;
		int h = 1 + levels_below(e->surf, budget - 1);
		if (h > best) best = h;
	}
	return best;
}

static void subcomp_get_subsurface(struct wl_client *client, struct wl_resource *res, uint32_t id,
                                   struct wl_resource *surface, struct wl_resource *parent)
{
	struct surface *sf = wl_resource_get_user_data(surface), *par = wl_resource_get_user_data(parent);
	if (sf == par) { wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "a surface cannot be its own parent"); return; }
	if (sf->sub || sf->role != ROLE_NONE || sf->xs || sf->panel) {
		wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_SURFACE, "the surface already has a role");
		return;
	}
	if (is_ancestor(sf, par)) { wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_PARENT, "the parent is a subsurface of the surface"); return; }
	if (levels_above(par) + 1 + levels_below(sf, SUB_MAX_DEPTH + 1) > SUB_MAX_DEPTH) {
		wl_resource_post_error(res, WL_SUBCOMPOSITOR_ERROR_BAD_PARENT, "subsurfaces nested more than %d deep", SUB_MAX_DEPTH);
		return;
	}
	struct subsurf *sub = calloc(1, sizeof *sub);
	if (!sub) { wl_client_post_no_memory(client); return; }
	sub->res = wl_resource_create(client, &wl_subsurface_interface, wl_resource_get_version(res), id);
	if (!sub->res) { free(sub); wl_client_post_no_memory(client); return; }
	sub->surf = sf;
	sub->parent = par;
	sub->sync = 1;
	wl_list_insert(par->stack.prev, &sub->link);       /* on top of its siblings */
	sf->sub = sub;
	wl_resource_set_implementation(sub->res, &subsurface_impl, sub, subsurface_resource_destroy);
}

static const struct wl_subcompositor_interface subcomp_impl = { subcomp_destroy, subcomp_get_subsurface };

static void subcomp_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_subcompositor_interface, version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &subcomp_impl, data, NULL);
}

int sub_init(struct srv *s)
{
	s->subcomp_global = wl_global_create(s->display, &wl_subcompositor_interface, 1, s, subcomp_bind);
	return s->subcomp_global ? 0 : -1;
}
