/* srv.c: the Wayland server core: the display and its socket, wl_output,
   wl_compositor, surfaces (state, shared-memory pictures, damage, frame
   callbacks) and drawing the windows into vcomp's picture.

   Every picture an app commits is copied at once into memory of our own and
   the app's buffer is released straight away. So drawing never touches app
   memory (an app that shrinks its shared memory file cannot crash us, see
   wl_shm_buffer_begin_access), and the app can reuse its buffer at once. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))

static int rect_eq(struct rect a, struct rect b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

uint32_t srv_next_serial(struct srv *s) { return wl_display_next_serial(s->display); }

uint32_t seat_now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

void srv_changed(struct srv *s) { if (s->hooks.changed) s->hooks.changed(s->hooks.ctx); }

void srv_damage_phys(struct srv *s, struct rect r)
{
	if (!rect_empty(r) && s->hooks.damage) s->hooks.damage(s->hooks.ctx, r);
}

/* ---- where a surface is on the screen ---------------------------------- */

int surface_visible(const struct surface *sf)
{
	return sf->pix && ((sf->win && sf->win->mapped && !sf->win->minimized) || (sf->pop && sf->pop->mapped) || (sf->panel && sf->panel->visible));
}

/* Logical position of the surface's top-left corner (windows and popups
   are placed by their geometry, which may start inside the surface). */
void surface_origin(const struct srv *s, const struct surface *sf, int *ox, int *oy)
{
	(void)s;
	*ox = *oy = 0;
	if (sf->panel) {
		*ox = sf->panel->x;
		*oy = sf->panel->y;
	} else if (sf->win && sf->xs) {
		struct rect g = xdgs_geometry(sf->xs);
		*ox = sf->win->x - g.x;
		*oy = sf->win->y - g.y;
	} else if (sf->pop && sf->xs) {
		struct rect g = xdgs_geometry(sf->xs);
		int gx, gy;
		popup_global_origin(sf->pop, &gx, &gy);
		*ox = gx - g.x;
		*oy = gy - g.y;
	}
}

struct rect surface_phys_rect(const struct srv *s, const struct surface *sf)
{
	if (!surface_visible(sf)) return (struct rect){ 0, 0, 0, 0 };
	int ox, oy, os = s->out.scale, bs = sf->scale;
	surface_origin(s, sf, &ox, &oy);
	return (struct rect){ ox * os, oy * os, (int)(((long)sf->bw * os + bs - 1) / bs), (int)(((long)sf->bh * os + bs - 1) / bs) };
}

void srv_damage_surface_all(struct srv *s, const struct surface *sf)
{
	srv_damage_phys(s, surface_phys_rect(s, sf));
}

/* A rectangle in buffer pixels, as a rectangle on the screen. */
static struct rect buf_to_phys(const struct srv *s, const struct surface *sf, struct rect b, struct rect origin_phys)
{
	long os = s->out.scale, bs = sf->scale;
	long x0 = b.x * os / bs, y0 = b.y * os / bs;
	long x1 = ((long)(b.x + b.w) * os + bs - 1) / bs, y1 = ((long)(b.y + b.h) * os + bs - 1) / bs;
	return (struct rect){ origin_phys.x + (int)x0, origin_phys.y + (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
}

/* ---- drawing -------------------------------------------------------------- */

static uint32_t blend(uint32_t d, uint32_t sp)   /* sp: premultiplied ARGB over d */
{
	uint32_t a = sp >> 24;
	if (a == 255) return sp;
	if (a == 0) return d;
	uint32_t ia = 255 - a, out = 0;
	for (int sh = 0; sh <= 16; sh += 8) {
		uint32_t c = ((sp >> sh) & 255) + ((((d >> sh) & 255) * ia + 127) / 255);
		out |= (c > 255 ? 255 : c) << sh;
	}
	return out;
}

/* Draw a surface's picture, but only inside `only` (physical pixels): a window's picture is cut to its geometry.
   `corner` (physical pixels, 0: none) rounds the bottom corners of `only`, blending with what is already there. */
void srv_paint_surface(struct srv *s, struct canvas *cv, const struct surface *sf, struct rect r, struct rect only, int corner)
{
	struct rect pr = surface_phys_rect(s, sf);
	struct rect c = rect_clip(r, cv->w, cv->h);
	int x0 = c.x > pr.x ? c.x : pr.x, y0 = c.y > pr.y ? c.y : pr.y;
	int x1 = c.x + c.w < pr.x + pr.w ? c.x + c.w : pr.x + pr.w;
	int y1 = c.y + c.h < pr.y + pr.h ? c.y + c.h : pr.y + pr.h;
	if (x0 < only.x) x0 = only.x;
	if (y0 < only.y) y0 = only.y;
	if (x1 > only.x + only.w) x1 = only.x + only.w;
	if (y1 > only.y + only.h) y1 = only.y + only.h;
	if (x1 <= x0 || y1 <= y0) return;
	if (corner > only.w / 2) corner = only.w / 2;
	if (corner > only.h) corner = only.h;
	if (corner > 64) corner = 64;
	long os = s->out.scale, bs = sf->scale;
	int n = x1 - x0;
	int direct = bs == os;
	int *xmap = NULL;
	if (!direct) {
		if ((size_t)n > s->xmap_cap) {
			int *m = realloc(s->xmap, (size_t)n * sizeof *m);
			if (!m) return;
			s->xmap = m; s->xmap_cap = n;
		}
		xmap = s->xmap;
		for (int i = 0; i < n; i++) {
			long sx = (long)(x0 + i - pr.x) * bs / os;
			xmap[i] = sx >= sf->bw ? sf->bw - 1 : (int)sx;
		}
	}
	for (int y = y0; y < y1; y++) {
		long sy = (long)(y - pr.y) * bs / os;
		if (sy >= sf->bh) sy = sf->bh - 1;
		const uint32_t *src = sf->pix + (size_t)sy * sf->bw;
		uint32_t *dst = cv->pix + (size_t)y * cv->w + x0;
		int round_row = corner > 0 && y >= only.y + only.h - corner;
		uint32_t keep_l[64], keep_r[64];
		int l0 = 0, l1 = 0, r0 = 0, r1 = 0;
		if (round_row) {                                  /* the pixels under the corners, to blend with afterwards */
			l0 = x0 > only.x ? x0 : only.x; l1 = x1 < only.x + corner ? x1 : only.x + corner;
			r0 = x0 > only.x + only.w - corner ? x0 : only.x + only.w - corner; r1 = x1 < only.x + only.w ? x1 : only.x + only.w;
			for (int x = l0; x < l1; x++) keep_l[x - only.x] = dst[x - x0];
			for (int x = r0; x < r1; x++) keep_r[x - (only.x + only.w - corner)] = dst[x - x0];
		}
		if (direct && !sf->has_alpha) {
			memcpy(dst, src + (x0 - pr.x), (size_t)n * 4);
		} else if (direct) {
			src += x0 - pr.x;
			for (int i = 0; i < n; i++) dst[i] = blend(dst[i], src[i]);
		} else if (!sf->has_alpha) {
			for (int i = 0; i < n; i++) dst[i] = src[xmap[i]];
		} else {
			for (int i = 0; i < n; i++) dst[i] = blend(dst[i], src[xmap[i]]);
		}
		if (round_row) {
			int jj = only.y + only.h - 1 - y;
			for (int x = l0; x < l1; x++)
				dst[x - x0] = draw_mix(keep_l[x - only.x], dst[x - x0] & 0xffffff, draw_corner_alpha(x - only.x, jj, corner));
			for (int x = r0; x < r1; x++)
				dst[x - x0] = draw_mix(keep_r[x - (only.x + only.w - corner)], dst[x - x0] & 0xffffff, draw_corner_alpha(only.x + only.w - 1 - x, jj, corner));
		}
	}
}

void srv_paint_window_plain(struct srv *s, struct canvas *cv, struct window *w, struct rect r)
{
	wm_paint_window(s, cv, w, r);                          /* border, title bar and the body behind the picture */
	struct rect cp = window_content_rect(w);
	struct rect only = { cp.x * s->out.scale, cp.y * s->out.scale, cp.w * s->out.scale, cp.h * s->out.scale };
	srv_paint_surface(s, cv, w->surf, r, only, window_corner_phys(s, w));
}

void srv_paint_stack(struct srv *s, struct canvas *cv, struct rect r, const struct window *stop)
{
	struct window *w;
	wl_list_for_each_reverse(w, &s->windows, link) {          /* bottom first */
		if (!w->mapped || !w->surf || w->minimized || !w->surf->pix) continue;
		if (w->an.active && !s->plain_paint) anim_paint_window(s, cv, w, r);
		else srv_paint_window_plain(s, cv, w, r);
		if (w == stop) break;
	}
}

void srv_paint(struct srv *s, struct canvas *cv, struct rect r)
{
	srv_paint_stack(s, cv, r, NULL);
	anim_paint_ghosts(s, cv, r);                              /* windows that are going away, fading out on top */
	struct popup *p;
	wl_list_for_each_reverse(p, &s->popups, link)
		if (p->mapped && p->surf) srv_paint_surface(s, cv, p->surf, r, surface_phys_rect(s, p->surf), 0);
	panel_paint(s, cv, r);                                    /* the desktop shell: above windows and their menus */
	wm_paint_overlays(s, cv, r);
}

/* ---- frame callbacks ------------------------------------------------------ */

static void frame_cb_destroy(struct wl_resource *res)
{
	struct frame_cb *cb = wl_resource_get_user_data(res);
	wl_list_remove(&cb->link);
	free(cb);
}

void srv_frame_done(struct srv *s, uint32_t time_ms)
{
	struct surface *sf;
	wl_list_for_each(sf, &s->surfaces, link) {
		if (!surface_visible(sf)) continue;
		struct frame_cb *cb, *tmp;
		wl_list_for_each_safe(cb, tmp, &sf->frames, link) {
			wl_callback_send_done(cb->res, time_ms);
			wl_resource_destroy(cb->res);
		}
	}
	wl_display_flush_clients(s->display);
}

int srv_wants_frame(const struct srv *s)
{
	const struct surface *sf;
	wl_list_for_each(sf, &s->surfaces, link)
		if (surface_visible(sf) && !wl_list_empty(&sf->frames)) return 1;
	return 0;
}

/* ---- wl_region (kept only so apps can create one; the shapes are not used) */

static void region_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void region_add_req(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }

static const struct wl_region_interface region_impl = { region_destroy_req, region_add_req, region_add_req };

/* ---- wl_surface ------------------------------------------------------------ */

static void pending_buffer_destroyed(struct wl_listener *l, void *data)
{
	(void)data;
	struct surface *s = wl_container_of(l, s, p.buffer_destroy);
	wl_list_remove(&l->link);
	wl_list_init(&l->link);
	s->p.listening = 0;
	s->p.buffer = NULL;      /* the app destroyed it before the commit: the commit shows nothing new */
	s->p.has_buffer = 0;
}

static void drop_pending_buffer(struct surface *s)
{
	if (s->p.listening) {
		wl_list_remove(&s->p.buffer_destroy.link);
		wl_list_init(&s->p.buffer_destroy.link);
		s->p.listening = 0;
	}
	s->p.buffer = NULL;
}

static void surface_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void surface_attach(struct wl_client *c, struct wl_resource *res, struct wl_resource *buffer, int32_t x, int32_t y)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(res);
	if (wl_resource_get_version(res) >= 5 && (x || y)) {
		wl_resource_post_error(res, WL_SURFACE_ERROR_INVALID_OFFSET, "attach with an offset needs wl_surface.offset");
		return;
	}
	drop_pending_buffer(s);
	s->p.has_buffer = 1;
	s->p.buffer = buffer;
	if (buffer) {
		s->p.buffer_destroy.notify = pending_buffer_destroyed;
		wl_resource_add_destroy_listener(buffer, &s->p.buffer_destroy);
		s->p.listening = 1;
	}
}

static void add_damage(struct surface *s, int32_t x, int32_t y, int32_t w, int32_t h, int in_buffer)
{
	if (w <= 0 || h <= 0 || s->p.dmg_full) return;
	if (s->p.ndmg == SRV_MAX_DMG) { s->p.dmg_full = 1; return; }
	s->p.dmg[s->p.ndmg].r = (struct rect){ x, y, w, h };
	s->p.dmg[s->p.ndmg].in_buffer = in_buffer;
	s->p.ndmg++;
}

static void surface_damage(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	add_damage(wl_resource_get_user_data(res), x, y, w, h, 0);
}

static void surface_damage_buffer(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h)
{
	(void)c;
	add_damage(wl_resource_get_user_data(res), x, y, w, h, 1);
}

static void surface_frame(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct surface *s = wl_resource_get_user_data(res);
	struct frame_cb *cb = calloc(1, sizeof *cb);
	if (!cb) { wl_client_post_no_memory(client); return; }
	cb->res = wl_resource_create(client, &wl_callback_interface, 1, id);
	if (!cb->res) { free(cb); wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(cb->res, NULL, cb, frame_cb_destroy);
	wl_list_insert(s->p.frames.prev, &cb->link);
}

static void surface_set_region(struct wl_client *c, struct wl_resource *res, struct wl_resource *region) { (void)c; (void)res; (void)region; }

static void surface_set_buffer_transform(struct wl_client *c, struct wl_resource *res, int32_t t)
{
	(void)c;
	if (t < 0 || t > 7) wl_resource_post_error(res, WL_SURFACE_ERROR_INVALID_TRANSFORM, "invalid buffer transform %d", t);
	/* Rotated pictures are not supported yet: shown as they come. */
}

static void surface_set_buffer_scale(struct wl_client *c, struct wl_resource *res, int32_t scale)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(res);
	if (scale < 1 || scale > 8) { wl_resource_post_error(res, WL_SURFACE_ERROR_INVALID_SCALE, "invalid buffer scale %d", scale); return; }
	s->p.scale = scale;
}

static void surface_offset(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y) { (void)c; (void)res; (void)x; (void)y; }

/* Copy what changed of a shared-memory picture into our own copy. 0: done;
   -1: the app was sent an error (or we ran out of memory) and the commit stops. */
static int take_picture(struct surface *s, struct rect *out, int *nout, int *full)
{
	struct wl_shm_buffer *sb = wl_shm_buffer_get(s->p.buffer);
	if (!sb) { wl_resource_post_error(s->res, WL_DISPLAY_ERROR_INVALID_OBJECT, "only shared-memory buffers are supported"); return -1; }
	int w = wl_shm_buffer_get_width(sb), h = wl_shm_buffer_get_height(sb), stride = wl_shm_buffer_get_stride(sb);
	uint32_t fmt = wl_shm_buffer_get_format(sb);
	int scale = s->p.scale;
	if (w < 1 || h < 1 || w > SRV_MAX_SIZE || h > SRV_MAX_SIZE || (long)w * h > SRV_MAX_PIXELS) {
		wl_client_post_no_memory(s->client);
		return -1;
	}
	if (w % scale || h % scale) {
		wl_resource_post_error(s->res, WL_SURFACE_ERROR_INVALID_SIZE, "buffer size %dx%d is not a multiple of the scale %d", w, h, scale);
		return -1;
	}
	if (fmt != WL_SHM_FORMAT_ARGB8888 && fmt != WL_SHM_FORMAT_XRGB8888) {
		wl_resource_post_error(s->res, WL_DISPLAY_ERROR_INVALID_OBJECT, "unsupported picture format");
		return -1;
	}
	int resized = !s->pix || s->bw != w || s->bh != h;
	uint32_t *np = s->pix;
	if (resized) {
		np = malloc((size_t)w * h * 4);
		if (!np) { wl_client_post_no_memory(s->client); return -1; }
	}
	/* The damage, in buffer pixels. */
	struct rect list[SRV_MAX_DMG];
	int n = 0, all = resized || s->p.dmg_full;
	for (int i = 0; i < s->p.ndmg && !all; i++) {
		struct rect r = s->p.dmg[i].r;
		long x0 = r.x, y0 = r.y, x1 = (long)r.x + r.w, y1 = (long)r.y + r.h;
		if (!s->p.dmg[i].in_buffer) { x0 *= scale; y0 *= scale; x1 *= scale; y1 *= scale; }
		if (x0 < 0) x0 = 0;
		if (y0 < 0) y0 = 0;
		if (x1 > w) x1 = w;
		if (y1 > h) y1 = h;
		if (x1 > x0 && y1 > y0) list[n++] = (struct rect){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
	}
	if (!n && !all && s->p.ndmg == 0 && !s->pix) all = 1;
	wl_shm_buffer_begin_access(sb);
	const uint8_t *data = wl_shm_buffer_get_data(sb);
	if (all) {
		for (int y = 0; y < h; y++) memcpy(np + (size_t)y * w, data + (size_t)y * stride, (size_t)w * 4);
	} else {
		for (int i = 0; i < n; i++)
			for (int y = list[i].y; y < list[i].y + list[i].h; y++)
				memcpy(np + (size_t)y * w + list[i].x, data + (size_t)y * stride + (size_t)list[i].x * 4, (size_t)list[i].w * 4);
	}
	wl_shm_buffer_end_access(sb);   /* if the app cut its memory short, this tells it off (and the picture holds zeros) */
	if (resized) {
		free(s->pix);
		s->pix = np;
		s->bw = w; s->bh = h;
	}
	s->has_alpha = fmt == WL_SHM_FORMAT_ARGB8888;
	if (all) { *full = 1; *nout = 0; }
	else { *full = 0; memcpy(out, list, (size_t)n * sizeof *list); *nout = n; }
	return 0;
}

static void surface_commit(struct wl_client *client, struct wl_resource *res)
{
	(void)client;
	struct surface *s = wl_resource_get_user_data(res);
	struct srv *srv = s->srv;
	if (xdg_precommit(s)) return;

	struct rect old = surface_phys_rect(srv, s);
	struct rect dmg[SRV_MAX_DMG];
	int ndmg = 0, full = 0, changed = 0;

	if (s->p.has_buffer) {
		if (!s->p.buffer) {
			if (s->pix) { free(s->pix); s->pix = NULL; s->bw = s->bh = 0; changed = 1; }
		} else {
			struct wl_resource *buf = s->p.buffer;
			if (take_picture(s, dmg, &ndmg, &full)) { drop_pending_buffer(s); s->p.has_buffer = 0; return; }
			wl_buffer_send_release(buf);
			changed = 1;
		}
		drop_pending_buffer(s);
		s->p.has_buffer = 0;
	} else if (s->p.scale != s->scale && s->pix && (s->bw % s->p.scale || s->bh % s->p.scale)) {
		wl_resource_post_error(res, WL_SURFACE_ERROR_INVALID_SIZE, "buffer size is not a multiple of the new scale");
		return;
	}
	if (s->p.scale != s->scale) { s->scale = s->p.scale; changed = full = 1; }
	s->p.ndmg = 0; s->p.dmg_full = 0;
	if (!wl_list_empty(&s->p.frames)) {
		wl_list_insert_list(s->frames.prev, &s->p.frames);
		wl_list_init(&s->p.frames);
	}

	xdg_postcommit(s, s->pix != NULL);
	panel_postcommit(s);

	struct rect neu = surface_phys_rect(srv, s);
	if (!rect_eq(old, neu)) {
		srv_damage_phys(srv, old);
		srv_damage_phys(srv, neu);
	} else if (changed && !rect_empty(neu)) {
		if (full) srv_damage_phys(srv, neu);
		else for (int i = 0; i < ndmg; i++) srv_damage_phys(srv, buf_to_phys(srv, s, dmg[i], neu));
	}
	if (surface_visible(s) && !s->entered) surface_send_enter(srv, s);
	srv_changed(srv);
}

static const struct wl_surface_interface surface_impl = {
	.destroy = surface_destroy_req,
	.attach = surface_attach,
	.damage = surface_damage,
	.frame = surface_frame,
	.set_opaque_region = surface_set_region,
	.set_input_region = surface_set_region,
	.commit = surface_commit,
	.set_buffer_transform = surface_set_buffer_transform,
	.set_buffer_scale = surface_set_buffer_scale,
	.damage_buffer = surface_damage_buffer,
	.offset = surface_offset,
};

void surface_send_enter(struct srv *s, struct surface *sf)
{
	struct wl_resource *o;
	wl_resource_for_each(o, &s->outputs)
		if (wl_resource_get_client(o) == sf->client) wl_surface_send_enter(sf->res, o);
	sf->entered = 1;
}

static void surface_resource_destroy(struct wl_resource *res)
{
	struct surface *s = wl_resource_get_user_data(res);
	struct srv *srv = s->srv;
	struct rect was = surface_phys_rect(srv, s);
	seat_surface_gone(srv, s);
	xdg_surface_gone(s);
	panel_surface_gone(s);
	srv_damage_phys(srv, was);
	struct frame_cb *cb, *tmp;
	wl_list_for_each_safe(cb, tmp, &s->frames, link) wl_resource_destroy(cb->res);
	wl_list_for_each_safe(cb, tmp, &s->p.frames, link) wl_resource_destroy(cb->res);
	drop_pending_buffer(s);
	free(s->pix);
	wl_list_remove(&s->link);
	free(s);
	srv_changed(srv);
}

/* ---- wl_compositor --------------------------------------------------------- */

static void compositor_create_surface(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *srv = wl_resource_get_user_data(res);
	struct surface *s = calloc(1, sizeof *s);
	if (!s) { wl_client_post_no_memory(client); return; }
	s->srv = srv;
	s->client = client;
	s->scale = s->p.scale = 1;
	wl_list_init(&s->frames);
	wl_list_init(&s->p.frames);
	wl_list_init(&s->p.buffer_destroy.link);
	s->res = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(res), id);
	if (!s->res) { free(s); wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(s->res, &surface_impl, s, surface_resource_destroy);
	wl_list_insert(&srv->surfaces, &s->link);
	if (wl_resource_get_version(s->res) >= WL_SURFACE_PREFERRED_BUFFER_SCALE_SINCE_VERSION) {
		wl_surface_send_preferred_buffer_scale(s->res, srv->out.scale);
		wl_surface_send_preferred_buffer_transform(s->res, WL_OUTPUT_TRANSFORM_NORMAL);
	}
}

static void compositor_create_region(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_region_interface, wl_resource_get_version(res), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &region_impl, NULL, NULL);
}

static const struct wl_compositor_interface compositor_impl = { compositor_create_surface, compositor_create_region, NULL };

static void compositor_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *r = wl_resource_create(client, &wl_compositor_interface, MIN(version, 6), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &compositor_impl, data, NULL);
}

/* ---- wl_output --------------------------------------------------------------- */

static void output_release(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_output_interface output_impl = { output_release };

static void output_unlink(struct wl_resource *r) { wl_list_remove(wl_resource_get_link(r)); }

static void output_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	struct wl_resource *r = wl_resource_create(client, &wl_output_interface, MIN(version, 4), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &output_impl, s, output_unlink);
	wl_list_insert(&s->outputs, wl_resource_get_link(r));
	wl_output_send_geometry(r, 0, 0, s->out.mm_w, s->out.mm_h, WL_OUTPUT_SUBPIXEL_UNKNOWN, "Voidix", "built-in display", WL_OUTPUT_TRANSFORM_NORMAL);
	wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, s->out.width, s->out.height, s->out.refresh_mhz);
	if (version >= 2) wl_output_send_scale(r, s->out.scale);
	if (version >= 4) {
		wl_output_send_name(r, s->out.name);
		wl_output_send_description(r, "Voidix built-in display");
	}
	if (version >= 2) wl_output_send_done(r);
	/* Windows of this app that are already on screen are on this output. */
	struct surface *sf;
	wl_list_for_each(sf, &s->surfaces, link)
		if (sf->client == client && surface_visible(sf)) wl_surface_send_enter(sf->res, r);
}

/* ---- the server ----------------------------------------------------------------- */

struct srv *srv_create(const struct srv_output *out, const struct srv_hooks *hooks, const char *socket_dir, const char *font_dir)
{
	struct srv *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	s->out = *out;
	s->hooks = *hooks;
	wl_list_init(&s->outputs);
	wl_list_init(&s->surfaces);
	wl_list_init(&s->windows);
	wl_list_init(&s->wmbases);
	s->ping_every_ms = 5000;
	s->ping_stuck_ms = 5000;
	s->shell_uid = 0;
	wl_list_init(&s->popups);
	s->display = wl_display_create();
	if (!s->display) { free(s); return NULL; }
	s->loop = wl_display_get_event_loop(s->display);

	const char *dir = socket_dir ? socket_dir : getenv("XDG_RUNTIME_DIR");
	if (!dir || !*dir) dir = "/run/vcomp";
	mkdir(dir, 0755);
	setenv("XDG_RUNTIME_DIR", dir, 1);
	const char *name = wl_display_add_socket_auto(s->display);
	if (!name) {
		fprintf(stderr, "vcomp: cannot create the Wayland socket in %s: %s\n", dir, strerror(errno));
		wl_display_destroy(s->display);
		free(s);
		return NULL;
	}
	snprintf(s->socket, sizeof s->socket, "%s", name);

	if (!wl_global_create(s->display, &wl_compositor_interface, 6, s, compositor_bind) ||
	    !wl_global_create(s->display, &wl_output_interface, 4, s, output_bind) ||
	    wl_display_init_shm(s->display) || xdg_init(s) || seat_init(s) || panel_init(s)) {
		fprintf(stderr, "vcomp: cannot set up the Wayland server\n");
		wl_display_destroy(s->display);
		free(s);
		return NULL;
	}
	wm_init(s, font_dir);
	anim_init(s);
	return s;
}

void srv_destroy(struct srv *s)
{
	if (!s) return;
	wl_display_destroy_clients(s->display);
	panel_finish(s);
	wm_finish(s);
	anim_finish(s);
	seat_finish(s);
	wl_display_destroy(s->display);
	free(s->xmap);
	free(s);
}

const char *srv_socket_name(const struct srv *s) { return s->socket; }
int srv_fd(struct srv *s) { return wl_event_loop_get_fd(s->loop); }

void srv_dispatch(struct srv *s)
{
	wl_event_loop_dispatch(s->loop, 0);
	wl_display_flush_clients(s->display);
}

void srv_flush(struct srv *s) { wl_display_flush_clients(s->display); }

int srv_window_count(const struct srv *s)
{
	int n = 0;
	const struct window *w;
	wl_list_for_each(w, &s->windows, link) if (w->mapped) n++;
	return n;
}

int srv_client_count(const struct srv *s)
{
	return wl_list_length(wl_display_get_client_list(s->display));
}
