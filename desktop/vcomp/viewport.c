/* wp_viewporter: an app says "show only this part of my picture" and/or "show it at this size". Browsers need it on a screen
   with a 2x scale: Firefox draws the page at the real pixel size (2x) and uses a viewport to tell us the smaller size it should
   have on the screen (it does not use the buffer scale for that). The settings are part of the surface's pending state and
   count from the next commit (srv.c checks them there and applies them). The surface keeps the draw-size code in one place:
   surface_logical_size() in srv_priv.h. */
#include "srv_priv.h"
#include "viewporter-server-protocol.h"
#include <stdlib.h>

static void viewport_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void viewport_set_source(struct wl_client *c, struct wl_resource *r, wl_fixed_t x, wl_fixed_t y, wl_fixed_t w, wl_fixed_t h)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(r);
	if (!s) { wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE, "the surface of this viewport is gone"); return; }
	if (x == wl_fixed_from_int(-1) && y == wl_fixed_from_int(-1) && w == wl_fixed_from_int(-1) && h == wl_fixed_from_int(-1)) {
		s->p.vp.has_src = 0;
		return;
	}
	if (x < 0 || y < 0 || w <= 0 || h <= 0) {
		wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "bad source rectangle %f,%f %fx%f",
		                       wl_fixed_to_double(x), wl_fixed_to_double(y), wl_fixed_to_double(w), wl_fixed_to_double(h));
		return;
	}
	s->p.vp.has_src = 1;
	s->p.vp.sx = wl_fixed_to_double(x); s->p.vp.sy = wl_fixed_to_double(y);
	s->p.vp.sw = wl_fixed_to_double(w); s->p.vp.sh = wl_fixed_to_double(h);
}

static void viewport_set_destination(struct wl_client *c, struct wl_resource *r, int32_t w, int32_t h)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(r);
	if (!s) { wl_resource_post_error(r, WP_VIEWPORT_ERROR_NO_SURFACE, "the surface of this viewport is gone"); return; }
	if (w == -1 && h == -1) {
		s->p.vp.has_dst = 0;
		return;
	}
	if (w <= 0 || h <= 0) {
		wl_resource_post_error(r, WP_VIEWPORT_ERROR_BAD_VALUE, "bad destination size %dx%d", w, h);
		return;
	}
	s->p.vp.has_dst = 1;
	s->p.vp.dw = w; s->p.vp.dh = h;
}

static const struct wp_viewport_interface viewport_impl = { viewport_destroy_req, viewport_set_source, viewport_set_destination };

/* The app destroyed its viewport: from the next commit the surface is shown whole again. */
static void viewport_resource_destroy(struct wl_resource *res)
{
	struct surface *s = wl_resource_get_user_data(res);
	if (!s) return;
	s->viewport = NULL;
	s->p.vp = (struct vport){ 0 };
}

/* The surface is gone: its viewport stays around (the app destroys it) but every request on it is an error. */
void viewport_surface_gone(struct surface *sf)
{
	if (!sf->viewport) return;
	wl_resource_set_user_data(sf->viewport, NULL);
	sf->viewport = NULL;
}

static void viewporter_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void viewporter_get_viewport(struct wl_client *c, struct wl_resource *r, uint32_t id, struct wl_resource *surface)
{
	struct surface *s = wl_resource_get_user_data(surface);
	if (s->viewport) {
		wl_resource_post_error(r, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS, "the surface already has a viewport");
		return;
	}
	struct wl_resource *v = wl_resource_create(c, &wp_viewport_interface, wl_resource_get_version(r), id);
	if (!v) { wl_client_post_no_memory(c); return; }
	wl_resource_set_implementation(v, &viewport_impl, s, viewport_resource_destroy);
	s->viewport = v;
}

static const struct wp_viewporter_interface viewporter_impl = { viewporter_destroy_req, viewporter_get_viewport };

static void viewporter_bind(struct wl_client *c, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(c, &wp_viewporter_interface, version > 1 ? 1 : (int)version, id);
	if (!r) { wl_client_post_no_memory(c); return; }
	wl_resource_set_implementation(r, &viewporter_impl, data, NULL);
}

int viewport_init(struct srv *s)
{
	return wl_global_create(s->display, &wp_viewporter_interface, 1, s, viewporter_bind) ? 0 : -1;
}
