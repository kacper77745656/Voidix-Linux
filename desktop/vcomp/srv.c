/* srv.c: the Wayland server core: the display and its socket, wl_output,
   wl_compositor, surfaces (state, shared-memory pictures, damage, frame
   callbacks) and drawing the windows into vcomp's picture.

   Every picture an app commits is copied at once into memory of our own and
   the app's buffer is released straight away. So drawing never touches app
   memory (an app that shrinks its shared memory file cannot crash us, see
   wl_shm_buffer_begin_access), and the app can reuse its buffer at once. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "viewporter-server-protocol.h"
#include <errno.h>
#include <math.h>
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

struct rect shadow_rect(const struct srv *s, struct rect r)
{
	if (rect_empty(r)) return r;
	int k = s->out.scale, m = LOOK_SHADOW * k;
	return (struct rect){ r.x - m, r.y - m, r.w + 2 * m, r.h + 2 * m + LOOK_SHADOW_DROP * k };
}

/* ---- where a surface is on the screen ---------------------------------- */

int surface_visible(const struct surface *sf)
{
	if (!surface_has_picture(sf)) return 0;
	if (sf->sub) return sf->sub->parent && surface_visible(sf->sub->parent);
	return (sf->win && sf->win->mapped && (!sf->win->minimized || sf->win->wake_at || sf->srv->xf.on)) || (sf->pop && sf->pop->mapped) ||
	       (sf->panel && sf->panel->visible);
}

/* Logical position of the surface's top-left corner (windows and popups
   are placed by their geometry, which may start inside the surface). */
void surface_origin(const struct srv *s, const struct surface *sf, int *ox, int *oy)
{
	*ox = *oy = 0;
	if (sf->sub) {                          /* inside its parent */
		if (sf->sub->parent) surface_origin(s, sf->sub->parent, ox, oy);
		*ox += sf->sub->x;
		*oy += sf->sub->y;
	} else if (sf->panel) {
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
	if (sf->vp.has_src || sf->vp.has_dst) {
		int lw, lh;
		surface_logical_size(sf, &lw, &lh);
		return (struct rect){ ox * os, oy * os, lw * os, lh * os };
	}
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
	if (sf->vp.has_src || sf->vp.has_dst) {
		double sx = sf->vp.has_src ? sf->vp.sx * bs : 0;
		double sy = sf->vp.has_src ? sf->vp.sy * bs : 0;
		double sw = sf->vp.has_src ? sf->vp.sw * bs : sf->bw;
		double sh = sf->vp.has_src ? sf->vp.sh * bs : sf->bh;
		if (sw <= 0 || sh <= 0) return (struct rect){ 0, 0, 0, 0 };
		/* Linear filtering can affect output pixels up to one source pixel away. */
		double ax = floor((b.x - 1.0 - sx) * origin_phys.w / sw) - 1;
		double ay = floor((b.y - 1.0 - sy) * origin_phys.h / sh) - 1;
		double bx = ceil((b.x + (double)b.w + 1.0 - sx) * origin_phys.w / sw) + 1;
		double by = ceil((b.y + (double)b.h + 1.0 - sy) * origin_phys.h / sh) + 1;
		int x0 = ax <= 0 ? 0 : ax >= origin_phys.w ? origin_phys.w : (int)ax;
		int y0 = ay <= 0 ? 0 : ay >= origin_phys.h ? origin_phys.h : (int)ay;
		int x1 = bx <= 0 ? 0 : bx >= origin_phys.w ? origin_phys.w : (int)bx;
		int y1 = by <= 0 ? 0 : by >= origin_phys.h ? origin_phys.h : (int)by;
		if (x1 <= x0 || y1 <= y0) return (struct rect){ 0, 0, 0, 0 };
		return (struct rect){ origin_phys.x + x0, origin_phys.y + y0, x1 - x0, y1 - y0 };
	}
	long x0 = b.x * os / bs, y0 = b.y * os / bs;
	long x1 = ((long)(b.x + b.w) * os + bs - 1) / bs, y1 = ((long)(b.y + b.h) * os + bs - 1) / bs;
	return (struct rect){ origin_phys.x + (int)x0, origin_phys.y + (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
}

/* ---- drawing -------------------------------------------------------------- */

void srv_set_gpu(struct srv *s, struct gpu *g)
{
	s->gpu = g;
	if (g && !s->dmabuf_global) dmabuf_init(s);
}

/* The surface's picture in GPU memory, brought up to date (made the first time, or when the picture changed size; else only
   the rows that changed are sent). 0 if there is no picture. */
unsigned surface_texture(struct srv *s, struct surface *sf)
{
	if (sf->dbuf) return s->gpu ? sf->dbuf->tex : 0;
	if (!sf->shm || !s->gpu || sf->bw < 1 || sf->bh < 1) return 0;
	if (!sf->pix) return sf->tex;                   /* sent at the commit (take_picture) */
	if (!sf->tex || sf->tex_w != sf->bw || sf->tex_h != sf->bh) {
		if (sf->tex) gpu_texture_free(sf->tex);
		sf->tex = gpu_texture_new(sf->bw, sf->bh, sf->pix);
		sf->tex_w = sf->bw;
		sf->tex_h = sf->bh;
	} else if (sf->dirty_y1 > sf->dirty_y0) {
		int y0 = sf->dirty_y0 < 0 ? 0 : sf->dirty_y0, y1 = sf->dirty_y1 > sf->bh ? sf->bh : sf->dirty_y1;
		if (y1 > y0) gpu_texture_update_rows(sf->tex, sf->bw, y0, y1 - y0, sf->pix + (size_t)y0 * sf->bw);
	}
	sf->dirty_y0 = sf->dirty_y1 = 0;
	return sf->tex;
}

static void surface_free_texture(struct surface *sf)
{
	if (sf->tex && sf->srv->gpu) gpu_texture_free(sf->tex);
	sf->tex = 0;
	sf->tex_w = sf->tex_h = 0;
	sf->dirty_y0 = sf->dirty_y1 = 0;
	sf->ring_y = sf->ring_h = sf->ring_off = 0;
}

/* A minimised window's picture let go (wm.c): the picture keeps its size; the next commit is taken whole (take_picture). */
void surface_let_go_texture(struct surface *sf)
{
	if (sf->shm && !sf->pix && !sf->dbuf) surface_free_texture(sf);
}

/* gpu_draw_tex, through the scaling of srv->xf when it is on (the pill's previews): the rectangle moves and shrinks, the part
   of the picture stays. */
static void draw_tex_xf(struct srv *s, struct gpu_tex_draw *d)
{
	const struct xform *x = &s->xf;
	if (x->on) {
		float x0 = (float)x->tx + (float)(d->dst.x - x->ox) * x->f, y0 = (float)x->ty + (float)(d->dst.y - x->oy) * x->f;
		float x1 = (float)x->tx + (float)(d->dst.x + d->dst.w - x->ox) * x->f, y1 = (float)x->ty + (float)(d->dst.y + d->dst.h - x->oy) * x->f;
		d->dst = (struct rect){ (int)(x0 + 0.5f), (int)(y0 + 0.5f), (int)(x1 + 0.5f) - (int)(x0 + 0.5f), (int)(y1 + 0.5f) - (int)(y0 + 0.5f) };
		d->mask = x->clip;
		d->rad_tl = d->rad_tr = d->rad_br = d->rad_bl = x->rad;
		d->smooth = 1;
	}
	gpu_draw_tex(s->gpu, d);
}

/* A window being brought back whose app has not sent its new picture yet (wm.c, wake_at): its small copy, stretched over
   the window, rather than nothing. */
static void draw_thumb_stretched(struct srv *s, struct window *w, struct rect only, float alpha)
{
	int os = s->out.scale;
	struct rect c = window_content_rect(w);
	c = (struct rect){ c.x * os, c.y * os, c.w * os, c.h * os };
	int x0 = c.x > only.x ? c.x : only.x, y0 = c.y > only.y ? c.y : only.y;
	int x1 = c.x + c.w < only.x + only.w ? c.x + c.w : only.x + only.w, y1 = c.y + c.h < only.y + only.h ? c.y + c.h : only.y + only.h;
	if (x1 <= x0 || y1 <= y0) return;
	struct gpu_tex_draw d = {
		.tex = w->thumb, .dst = { x0, y0, x1 - x0, y1 - y0 },
		.u0 = (float)(x0 - c.x) / (float)c.w, .u1 = (float)(x1 - c.x) / (float)c.w,
		.v0 = (float)(y0 - c.y) / (float)c.h, .v1 = (float)(y1 - c.y) / (float)c.h,
		.mode = GPU_PREMUL, .alpha = alpha, .rgba = 1, .smooth = 1,
	};
	draw_tex_xf(s, &d);
}

void srv_render_surface(struct srv *s, struct surface *sf, struct rect only, int corner, float alpha)
{
	struct rect pr = surface_phys_rect(s, sf);
	int x0 = pr.x > only.x ? pr.x : only.x, y0 = pr.y > only.y ? pr.y : only.y;
	int x1 = pr.x + pr.w < only.x + only.w ? pr.x + pr.w : only.x + only.w;
	int y1 = pr.y + pr.h < only.y + only.h ? pr.y + pr.h : only.y + only.h;
	if (x1 <= x0 || y1 <= y0) return;
	/* Not where drawing lands now: nothing to draw (desktop review item 7). A preview in the pill (s->xf) lands in its card,
	   not where the window is. */
	struct rect at = s->xf.on ? s->xf.clip : (struct rect){ x0, y0, x1 - x0, y1 - y0 };
	if (rect_empty(rect_intersect(at, gpu_draw_area(s->gpu)))) return;
	unsigned tex = surface_texture(s, sf);
	if (!tex) {
		if (sf->win && sf->win->thumb && !sf->win->minimized) draw_thumb_stretched(s, sf->win, only, alpha);
		return;
	}
	if (corner > only.w / 2) corner = only.w / 2;
	if (corner > only.h) corner = only.h;
	if (corner > 64) corner = 64;
	/* Which part of the picture goes there: the picture's pixel for a screen pixel x is (x - pr.x) * bs / os (nearest). */
	float k = (float)sf->scale / (float)s->out.scale;
	struct gpu_tex_draw d = {
		.tex = tex, .dst = { x0, y0, x1 - x0, y1 - y0 },
		.u0 = (float)(x0 - pr.x) * k / (float)sf->bw, .u1 = (float)(x1 - pr.x) * k / (float)sf->bw,
		.v0 = (float)(y0 - pr.y) * k / (float)sf->bh, .v1 = (float)(y1 - pr.y) * k / (float)sf->bh,
		.mode = sf->has_alpha ? GPU_PREMUL : GPU_OPAQUE, .alpha = alpha, .rgba = sf->dbuf != NULL,
	};
	if ((sf->vp.has_src || sf->vp.has_dst) && pr.w > 0 && pr.h > 0) {
		/* Cropped and/or stretched (wp_viewport): the part of the picture the viewport names fills the whole rectangle pr. */
		double sx = 0, sy = 0, sw = (double)sf->bw / sf->scale, sh = (double)sf->bh / sf->scale;
		if (sf->vp.has_src) { sx = sf->vp.sx; sy = sf->vp.sy; sw = sf->vp.sw; sh = sf->vp.sh; }
		double bx = sx * sf->scale, by = sy * sf->scale, bwid = sw * sf->scale, bhei = sh * sf->scale;
		d.u0 = (float)((bx + (x0 - pr.x) * bwid / pr.w) / sf->bw);
		d.u1 = (float)((bx + (x1 - pr.x) * bwid / pr.w) / sf->bw);
		d.v0 = (float)((by + (y0 - pr.y) * bhei / pr.h) / sf->bh);
		d.v1 = (float)((by + (y1 - pr.y) * bhei / pr.h) / sf->bh);
	}
	if (corner > 0) { d.mask = only; d.rad_tl = d.rad_tr = d.rad_br = d.rad_bl = corner; }     /* all four (no title strip above) */
	if (sf->ring_h > 0 && !sf->vp.has_src && !sf->vp.has_dst && !sf->dbuf) {
		/* Scrolling on the GPU (scroll.c): the band's rows lie turned round in the texture; drawn in up to 4 pieces, each a
		   run of rows that lie together. Screen row y shows buffer row (y - pr.y) * k. */
		int run[4][3], nr = surface_tex_runs(sf, 0, sf->bh, run);
		for (int i = 0; i < nr; i++) {
			int sy0 = pr.y + (int)((float)run[i][0] / k + 0.5f), sy1 = pr.y + (int)((float)(run[i][0] + run[i][1]) / k + 0.5f);
			if (sy0 < y0) sy0 = y0;
			if (sy1 > y1) sy1 = y1;
			if (sy1 <= sy0) continue;
			struct gpu_tex_draw p = d;
			float b0 = (float)(sy0 - pr.y) * k, b1 = (float)(sy1 - pr.y) * k;          /* buffer rows */
			p.dst = (struct rect){ x0, sy0, x1 - x0, sy1 - sy0 };
			p.v0 = ((float)run[i][2] + (b0 - (float)run[i][0])) / (float)sf->bh;
			p.v1 = ((float)run[i][2] + (b1 - (float)run[i][0])) / (float)sf->bh;
			draw_tex_xf(s, &p);
		}
		return;
	}
	draw_tex_xf(s, &d);
}

void srv_render_window_plain(struct srv *s, struct window *w)
{
	wm_render_window(s, w);                                /* the body behind the picture, where it may not cover */
	struct rect cp = window_content_rect(w);
	struct rect only = { cp.x * s->out.scale, cp.y * s->out.scale, cp.w * s->out.scale, cp.h * s->out.scale };
	sub_render(s, w->surf, only, window_corner_phys(s, w), 1.0f);
	wm_render_dots(s, w);                                  /* the window buttons over its corner (apps without a top row) */
}

/* The same with its shadow, as it stands on the screen. */
static void render_window(struct srv *s, struct window *w)
{
	wm_render_shadow(s, w, window_frame_phys(s, w), 1.0f);
	srv_render_window_plain(s, w);
}

/* Skipping what cannot be seen. The topmost window that hides everything
   under it inside `clip` (physical pixels, the part of the screen this frame draws): shown as it is (not minimised, no
   animation), its picture opaque (no alpha channel, or the app's opaque region covering the clip, 2026-11-22), the clip clear
   of the round corners the picture is cut to, and the picture covering the clip. NULL: none;
   then everything is drawn as before. */
struct window *srv_cover(struct srv *s, struct rect clip, struct rect holes[4], int *nholes)
{
	if (nholes) *nholes = 0;
	if (!s->gpu || rect_empty(clip)) return NULL;
	struct window *w;
	int sc = s->out.scale;
	wl_list_for_each(w, &s->windows, link) {                  /* top first */
		if (!w->mapped || !w->surf || w->minimized || !surface_has_picture(w->surf) || w->an.active) continue;
		struct surface *sf = w->surf;
		if (!surface_texture(s, sf)) continue;
		struct rect c = window_content_rect(w), pr = surface_phys_rect(s, sf);
		c = (struct rect){ c.x * sc, c.y * sc, c.w * sc, c.h * sc };
		int x0 = c.x > pr.x ? c.x : pr.x, y0 = c.y > pr.y ? c.y : pr.y;
		int x1 = c.x + c.w < pr.x + pr.w ? c.x + c.w : pr.x + pr.w, y1 = c.y + c.h < pr.y + pr.h ? c.y + c.h : pr.y + pr.h;
		if (!(x0 <= clip.x && y0 <= clip.y && x1 >= clip.x + clip.w && y1 >= clip.y + clip.h)) continue;
		/* Round corners cut the picture at its four corners (srv_render_surface): what lies under them shows. The
		   window still hides the rest of the clip: the parts of the clip in the corner squares are "holes", where the
		   caller draws what is under the window (2026-11-22, the measuring log of kit m15t: a floating Activity sends whole
		   rows down to its bottom edge, so every frame's part touched a corner and the whole wallpaper was drawn under it).
		   Without room for holes (holes NULL), a clip that touches a corner is not hidden. */
		int r = window_corner_phys(s, w), nh = 0;
		struct rect hl[4];
		if (r > 0) {
			struct rect sq[4] = { { c.x, c.y, r, r }, { c.x + c.w - r, c.y, r, r },
			                      { c.x, c.y + c.h - r, r, r }, { c.x + c.w - r, c.y + c.h - r, r, r } };
			for (int k = 0; k < 4; k++) {
				struct rect h = rect_intersect(clip, sq[k]);
				if (!rect_empty(h)) hl[nh++] = h;
			}
			if (nh && !holes) continue;
		}
		/* A picture with an alpha channel hides what is under it only where the app says it is solid (its opaque region, in
		   surface units: the clip's part of the surface, rounded outwards). */
		int lx0 = (clip.x - pr.x) / sc, ly0 = (clip.y - pr.y) / sc;
		int lx1 = (clip.x + clip.w - pr.x + sc - 1) / sc, ly1 = (clip.y + clip.h - pr.y + sc - 1) / sc;
		if (sf->has_alpha && !rgn_covers(sf->opaque, (struct rect){ lx0, ly0, lx1 - lx0, ly1 - ly0 })) continue;
		for (int k = 0; k < nh; k++) holes[k] = hl[k];
		if (nholes) *nholes = nh;
		return w;
	}
	return NULL;
}

/* Covered windows. A window that other windows hide completely
   is not seen: its app is told so and gets no frame callbacks until a part of it shows again (see COVER_SUSPEND_MS). Our own
   apps draw only when something changes and are left as they were. Hidden: every pixel of the app's part of the
   window (its content rectangle; vcomp's title bar is drawn by us) lies under the solid part of windows above it that are
   shown as they are (not minimised, no animation; see window_solid). A window shown live in a panel (the shell's previews)
   is not hidden. */

/* r[0..n) less h, into r (room for cap). The new count, or -1 if it does not fit (then: not hidden). */
static int rects_less(struct rect *r, int n, int cap, struct rect h)
{
	struct rect out[32];
	int m = 0;
	if (cap > 32) cap = 32;
	for (int i = 0; i < n; i++) {
		struct rect a = r[i], in = rect_intersect(a, h);
		if (rect_empty(in)) { if (m >= cap) return -1; out[m++] = a; continue; }
		struct rect part[4] = {
			{ a.x, a.y, a.w, in.y - a.y },                                   /* above */
			{ a.x, in.y + in.h, a.w, a.y + a.h - in.y - in.h },             /* below */
			{ a.x, in.y, in.x - a.x, in.h },                                 /* left */
			{ in.x + in.w, in.y, a.x + a.w - in.x - in.w, in.h },           /* right */
		};
		for (int k = 0; k < 4; k++) {
			if (rect_empty(part[k])) continue;
			if (m >= cap) return -1;
			out[m++] = part[k];
		}
	}
	for (int i = 0; i < m; i++) r[i] = out[i];
	return m;
}

/* sol[0..n) less the four corner squares (r wide) of rectangle c: the round corners let what is under them show. */
static int corners_less(struct rect *sol, int n, struct rect c, int r)
{
	if (r <= 0) return n;
	struct rect sq[4] = { { c.x, c.y, r, r }, { c.x + c.w - r, c.y, r, r }, { c.x, c.y + c.h - r, r, r }, { c.x + c.w - r, c.y + c.h - r, r, r } };
	for (int k = 0; k < 4 && n > 0; k++) n = rects_less(sol, n, 8, sq[k]);
	return n;
}

/* The solid part of window o (physical pixels): up to 8 rectangles in sol. Their count (0: none counts). Our frame is drawn
   solid (wm_render_window): the border's box under the whole window (title bar, border and the app's part), or, maximised,
   the title bar and the body behind the picture; only its round corners let what is under it show. So, without the app's
   own top row, the whole frame less the corner squares (2026-12-06: counted from the app's picture alone, two windows
   snapped side by side left a 2-pixel seam of their borders, and a window under both of them was not hidden). A window
   that draws its own top row ("titlebar = app") has no frame from us: its picture counts where it is solid. */
static int window_solid(struct srv *s, const struct window *o, struct rect sol[8])
{
	if (!o->mapped || !o->surf || o->minimized || !surface_has_picture(o->surf) || o->an.active || !o->xs) return 0;
	const struct surface *sf = o->surf;
	int sc = s->out.scale, n = 1;
	struct rect c = window_content_rect(o);
	c = (struct rect){ c.x * sc, c.y * sc, c.w * sc, c.h * sc };
	if (!o->own_top) {                                         /* our body is under its picture: all of it is solid */
		struct rect F = window_frame_phys(s, o);
		if (rect_empty(F)) return 0;
		sol[0] = F;
		n = corners_less(sol, n, F, window_corner_phys(s, o));
		return n > 0 ? n : 0;
	}
	struct rect pr = surface_phys_rect(s, sf), in = rect_intersect(c, pr);
	if (rect_empty(in)) return 0;
	if (sf->has_alpha) {
		int lx0 = (in.x - pr.x) / sc, ly0 = (in.y - pr.y) / sc;
		int lx1 = (in.x + in.w - pr.x + sc - 1) / sc, ly1 = (in.y + in.h - pr.y + sc - 1) / sc;
		if (!rgn_covers(sf->opaque, (struct rect){ lx0, ly0, lx1 - lx0, ly1 - ly0 })) return 0;
	}
	sol[0] = in;
	n = corners_less(sol, n, c, window_corner_phys(s, o));
	return n > 0 ? n : 0;
}

static int panels_show(const struct srv *s, const struct window *w)
{
	const struct panel *p;
	wl_list_for_each(p, &s->shell.panels, link) {
		if (!p->visible) continue;
		for (int i = 0; i < 8; i++)
			if (p->win_slot[i].w && p->win_slot[i].id == w->id) return 1;
	}
	return 0;
}

static int window_hidden(struct srv *s, struct window *w)
{
	if (!w->mapped || w->minimized || !w->surf || !surface_has_picture(w->surf)) return 0;
	int sc = s->out.scale;
	struct rect c = window_content_rect(w);
	struct rect left[32] = { { c.x * sc, c.y * sc, c.w * sc, c.h * sc } };
	if (rect_empty(left[0]) || panels_show(s, w)) return 0;
	int n = 1;
	struct window *o;
	wl_list_for_each(o, &s->windows, link) {                  /* top first, down to w */
		if (o == w) break;
		struct rect sol[8];
		int ns = window_solid(s, o, sol);
		for (int k = 0; k < ns && n > 0; k++) n = rects_less(left, n, 32, sol[k]);
		if (n <= 0) return n == 0;
	}
	return 0;
}

/* Hidden this long, the app is told so: "suspended" in its configure (xdg-shell 6, as when minimised); then, once it has
   acknowledged that configure, it gets no frame callbacks until a part of it shows. Chromium stops drawing (its
   requestAnimationFrame stands still, as when minimised) only so: it takes a configure in with its next picture, and that
   needs a frame callback; tested in hh, 2026-12-06: with the callbacks held back from the moment it was hidden, it never
   took "suspended" in and its pages went on 60 times a second, only its pictures stopped coming. An app without "suspended"
   (older xdg-shell, X11) only gets no callbacks, from the same moment. Told after a while, so that windows dragged over each
   other do not send it back and forth; taken back as soon as a part shows. */
#define COVER_SUSPEND_MS 400

static int serial_pending(const struct xdgs *xs, uint32_t serial)
{
	for (int i = 0; i < xs->nserials; i++) if (xs->serials[i] == serial) return 1;
	return 0;
}

void srv_covered_tick(struct srv *s)
{
	uint32_t now = seat_now();
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		int h = window_hidden(s, w);
		if (h && !w->covered) w->covered_at = now;
		w->covered = h;
		int hid = h && (uint32_t)(now - w->covered_at) >= COVER_SUSPEND_MS;
		/* Our own apps are not told (they would let their picture go, and draw it whole again): they stop by themselves
		   when a callback does not come (vwin.c). */
		int ours = w->surf && srv_client_ours(w->surf->client), tell = hid && !ours;
		int v6 = w->res && w->xs && wl_resource_get_version(w->res) >= XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION;
		if (tell != w->cover_suspended) {
			w->cover_suspended = tell;
			w->cover_serial = 0;
			if (v6) {
				window_configure(w, w->cfg_w, w->cfg_h);
				if (tell && w->xs->nserials) w->cover_serial = w->xs->serials[w->xs->nserials - 1];
			}
		}
		int quiet = ours ? hid : tell && (!v6 || !w->cover_serial || !serial_pending(w->xs, w->cover_serial));
		if (w->cover_quiet && !quiet) w->uncovered_at = now ? now : 1;
		w->cover_quiet = quiet;
	}
}

/* Milliseconds until a covered window is to be told (-1: none). */
long srv_covered_next_ms(struct srv *s, uint32_t now)
{
	long best = -1;
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->covered || w->cover_suspended || w->cover_quiet) continue;
		long d = (long)COVER_SUSPEND_MS - (long)(uint32_t)(now - w->covered_at);
		if (d < 0) d = 0;
		if (best < 0 || d < best) best = d;
	}
	return best;
}

/* The surface is (in) a window that is hidden and quiet (its callbacks wait). */
int surface_covered(const struct surface *sf)
{
	for (int i = 0; i < 64 && sf->sub && sf->sub->parent; i++) sf = sf->sub->parent;
	return !sf->sub && sf->win && sf->win->cover_quiet;
}

void srv_render_below(struct srv *s, struct window *upto)
{
	if (!s->gpu) return;
	struct window *w;
	wl_list_for_each_reverse(w, &s->windows, link) {          /* bottom first, up to (not with) `upto` */
		if (w == upto) break;
		if (!w->mapped || !w->surf || w->minimized || !surface_has_picture(w->surf)) continue;
		if (w->an.active) anim_render_window(s, w);
		else render_window(s, w);
	}
}

struct window *srv_render_frame(struct srv *s, struct rect clip, void (*draw_bg)(void *ctx), void *ctx)
{
	if (!s->gpu) return NULL;
	struct rect holes[4];
	int nh = 0;
	struct window *cover = srv_cover(s, clip, holes, &nh);
	if (!cover) draw_bg(ctx);
	for (int i = 0; i < nh; i++) {                           /* its round corners show what is under it: only there */
		gpu_set_clip(s->gpu, holes[i].x, holes[i].y, holes[i].w, holes[i].h);
		gpu_target_screen(s->gpu);
		draw_bg(ctx);
		srv_render_below(s, cover);
	}
	if (nh) {                                                /* back to the frame's part */
		gpu_set_clip(s->gpu, clip.x, clip.y, clip.w, clip.h);
		gpu_target_screen(s->gpu);
	}
	srv_render(s, cover);
	return cover;
}

void srv_render(struct srv *s, struct window *from)
{
	if (!s->gpu) return;
	struct window *w;
	int skip = from != NULL;
	wl_list_for_each_reverse(w, &s->windows, link) {          /* bottom first; with `from`, the ones under it are hidden */
		if (skip && w != from) continue;
		skip = 0;
		if (!w->mapped || !w->surf || w->minimized || !surface_has_picture(w->surf)) continue;
		if (w->an.active) anim_render_window(s, w);
		else render_window(s, w);
	}
	anim_render_ghosts(s);                                    /* windows that are going away, fading out on top */
	struct popup *p;
	wl_list_for_each_reverse(p, &s->popups, link)
		if (p->mapped && p->surf) sub_render(s, p->surf, surface_phys_rect(s, p->surf), 0, 1.0f);
	panel_render(s);                                          /* the desktop shell: above windows and their menus */
	wm_render_overlays(s);
	flash_render(s);                                          /* a screenshot was just taken */
}

/* What a screen picture shows (capture.c): the windows as they stand, their popups and the shell's panels; no animation, ghost,
   Alt+Tab list, snap outline or flash, and none of the windows and popups of `skip` (the Snipping app itself). */
void srv_render_capture(struct srv *s, struct wl_client *skip)
{
	if (!s->gpu) return;
	struct window *w;
	wl_list_for_each_reverse(w, &s->windows, link) {
		if (!w->mapped || !w->surf || w->minimized || !surface_has_picture(w->surf)) continue;
		if (skip && w->surf->client == skip) continue;
		render_window(s, w);
	}
	struct popup *p;
	wl_list_for_each_reverse(p, &s->popups, link)
		if (p->mapped && p->surf && !(skip && p->surf->client == skip)) sub_render(s, p->surf, surface_phys_rect(s, p->surf), 0, 1.0f);
	panel_render(s);
}

/* ---- what one app may take of the compositor's memory -----------------------
   Every object an app makes, and every picture it shows from shared memory, costs the compositor memory (it keeps its own
   copy of such pictures). An app that asks for more than any real app needs is disconnected, instead of the compositor
   growing until the machine runs out of memory (review 2026-11). */
#define CLIENT_MAX_OBJECTS 20000                        /* objects alive at once (a browser with many windows has a few thousand) */
#define CLIENT_MAX_PICTURE_BYTES (1024L * 1024 * 1024)  /* copies of shared-memory pictures (a full-screen one is 21 MB) */

struct climit {
	struct wl_listener gone, made;
	struct wl_client *client;
	unsigned since_count;
	long pix_bytes;
	int ours;                               /* one of our own apps (srv_client_set_ours) */
};

static void climit_gone(struct wl_listener *l, void *data)
{
	(void)data;
	struct climit *c = wl_container_of(l, c, gone);
	free(c);
}

static enum wl_iterator_result count_one(struct wl_resource *r, void *data)
{
	(void)r;
	++*(unsigned *)data;
	return WL_ITERATOR_CONTINUE;
}

static void climit_made(struct wl_listener *l, void *data)
{
	(void)data;
	struct climit *c = wl_container_of(l, c, made);
	if (++c->since_count < 1024) return;                 /* a full count now and then is enough */
	c->since_count = 0;
	unsigned n = 0;
	wl_client_for_each_resource(c->client, count_one, &n);
	if (n <= CLIENT_MAX_OBJECTS) return;
	if (log_allowed()) fprintf(stderr, "vcomp: an app made more than %d objects: disconnected\n", CLIENT_MAX_OBJECTS);
	wl_client_post_no_memory(c->client);
}

static void climit_new_client(struct wl_listener *l, void *data)
{
	(void)l;
	struct wl_client *client = data;
	struct climit *c = calloc(1, sizeof *c);
	if (!c) { wl_client_destroy(client); return; }
	c->client = client;
	c->gone.notify = climit_gone;
	c->made.notify = climit_made;
	wl_client_add_destroy_late_listener(client, &c->gone);   /* "late": after its surfaces are gone, which still use this */
	wl_client_add_resource_created_listener(client, &c->made);
}

static struct wl_listener climit_listener = { .notify = climit_new_client };

static struct climit *climit_of(struct wl_client *client)
{
	struct wl_listener *l = client ? wl_client_get_destroy_late_listener(client, climit_gone) : NULL;
	if (!l) return NULL;
	struct climit *c = wl_container_of(l, c, gone);
	return c;
}

/* Our own apps (vwin.c) use voidix_scroll_v1, and draw their whole picture again when they are shown after being suspended:
   only theirs is let go while minimised (wm_wake_tick, wm.c). */
void srv_client_set_ours(struct wl_client *client)
{
	struct climit *c = climit_of(client);
	if (c) c->ours = 1;
}

int srv_client_ours(struct wl_client *client)
{
	struct climit *c = climit_of(client);
	return c && c->ours;
}

/* The surface's copy of its picture is to become `bytes` big (0: it is freed). 0, or -1 if that is more than the app may have. */
static int pix_account(struct surface *s, long bytes)
{
	struct climit *c = climit_of(s->client);
	if (c) {
		if (bytes > s->pix_bytes && c->pix_bytes - s->pix_bytes + bytes > CLIENT_MAX_PICTURE_BYTES) return -1;
		c->pix_bytes += bytes - s->pix_bytes;
	}
	s->pix_bytes = bytes;
	return 0;
}

/* Forget the shared-memory picture: our copy and the see-through map (the texture is freed by surface_free_texture). */
static void surface_free_pix(struct surface *s)
{
	free(s->pix);
	s->pix = NULL;
	free(s->amask);
	s->amask = NULL;
	s->shm = 0;
	if (s->pix_bytes) pix_account(s, 0);
}

int surface_clear_at(const struct surface *sf, long bx, long by)
{
	if (!sf->shm || !sf->has_alpha || bx < 0 || by < 0 || bx >= sf->bw || by >= sf->bh) return 0;
	if (sf->pix) return !(sf->pix[(size_t)by * sf->bw + bx] >> 24);
	if (sf->amask) return !(sf->amask[(size_t)by * ((sf->bw + 7) / 8) + bx / 8] >> (bx & 7) & 1);
	return 0;
}

/* The box r of an app's shared-memory picture (rows `stride` bytes apart) into the surface's texture and, for a picture with
   a see-through map, into the map. Only the box: a caret blink in a window 2880 px wide sent about 400 KB of whole rows before
   (desktop review item 6, 2026-12-06). The texture's rows may lie elsewhere (the ring of scroll.c). */
static void send_rect(struct surface *s, const uint8_t *data, int stride, struct rect r)
{
	int run[4][3], nr = surface_tex_runs(s, r.y, r.y + r.h, run);
	for (int k = 0; k < nr; k++)
		gpu_texture_update_rect(s->tex, r.x, run[k][2], r.w, run[k][1], data + (size_t)run[k][0] * stride + (size_t)r.x * 4, stride);
	if (s->amask) {
		size_t rb = (size_t)(s->bw + 7) / 8;
		for (int y = r.y; y < r.y + r.h; y++) {
			const uint32_t *row = (const uint32_t *)(data + (size_t)y * stride);
			uint8_t *m = s->amask + (size_t)y * rb;
			for (int x = r.x; x < r.x + r.w; x++) {
				uint8_t bit = (uint8_t)(1u << (x & 7));
				if (row[x] >> 24) m[x >> 3] |= bit; else m[x >> 3] &= (uint8_t)~bit;
			}
		}
	}
}

/* The damage an app gives may overlap: boxes are joined while that sends no more pixels than sending both, so no pixel goes
   twice where it costs nothing to avoid. */
static int join_overlaps(struct rect *l, int n)
{
	for (int again = 1; again;) {
		again = 0;
		for (int i = 0; i < n && !again; i++)
			for (int j = i + 1; j < n; j++) {
				struct rect u = rect_union(l[i], l[j]);
				if ((long)u.w * u.h > (long)l[i].w * l[i].h + (long)l[j].w * l[j].h) continue;
				l[i] = u;
				l[j] = l[--n];
				again = 1;
				break;
			}
	}
	return n;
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
		if (!surface_visible(sf) || apps_client_frozen(sf->client)) continue;   /* a frozen app gets its callbacks when it thaws */
		if (surface_covered(sf)) continue;                                     /* and a hidden window when it shows again */
		struct frame_cb *cb, *tmp;
		wl_list_for_each_safe(cb, tmp, &sf->frames, link) {
			wl_callback_send_done(cb->res, time_ms);
			wl_resource_destroy(cb->res);
		}
	}
	srv_flush(s);
}

/* The frame watch (2026-11-14). ; closing the window from the
   pill, or going to the rescue terminal and back, brought it back, and vcomp had not frozen the app (debug log). Apps draw
   their next picture only after a frame callback, so a window whose callbacks are never answered stands still. Where it is
   seen on screen (a mapped window that is not minimized, a mapped popup, a shown panel, and their subsurfaces) and its app is
   not frozen, a wait longer than FRAME_WATCH_MS is a fault: the reason is written once, and the callbacks are answered. */
static int frames_owed(const struct surface *sf)
{
	const struct surface *top = sf;
	while (top->sub && top->sub->parent) top = top->sub->parent;
	if (top->sub) return 0;                                     /* a subsurface without a parent is not shown */
	int shown = top->win ? top->win->mapped && !top->win->minimized : top->pop ? top->pop->mapped : top->panel ? top->panel->visible : 0;
	return shown && !apps_client_frozen(sf->client) && !surface_covered(sf);
}

/* When the wait began: the oldest request, or the app's thaw if that is later (2026-11-20: a minimised, frozen app owes
   nothing; counted from the request, its whole frozen time showed as a wait after the thaw, the "LibreWolf waited
   7527 ms" line of 2026-11-15). */
static uint32_t wait_start(const struct surface *sf)
{
	uint32_t t = sf->frames_since, th = apps_client_thawed_at(sf->client);
	if (th && (int32_t)(th - t) > 0) t = th;
	const struct surface *top = sf;                            /* (and from when its window came out from under others) */
	for (int i = 0; i < 64 && top->sub && top->sub->parent; i++) top = top->sub->parent;
	uint32_t un = top->win ? top->win->uncovered_at : 0;
	return un && (int32_t)(un - t) > 0 ? un : t;
}

long srv_frame_watch_next_ms(struct srv *s, uint32_t now)
{
	long best = -1;
	struct surface *sf;
	wl_list_for_each(sf, &s->surfaces, link) {
		if (wl_list_empty(&sf->frames) || sf->frames_warned || !frames_owed(sf)) continue;
		int32_t since = (int32_t)(now - wait_start(sf));           /* signed: see srv_frame_watch */
		long d = (long)FRAME_WATCH_MS - (since > 0 ? since : 0);
		if (d < 0) d = 0;
		if (best < 0 || d < best) best = d;
	}
	return best;
}

int srv_frame_watch(struct srv *s, uint32_t now, void (*state_fn)(void *ud, char *out, size_t n), void *ud)
{
	char state[256];
	state[0] = 0;
	int n = 0;
	struct surface *sf;
	wl_list_for_each(sf, &s->surfaces, link) {
		if (wl_list_empty(&sf->frames) || !frames_owed(sf)) continue;
		/* Signed (2026-11-15): `now` is taken at the top of the loop, and a callback asked for while this turn's requests were
		   read can be a few ms newer. Unsigned, that tiny negative wait was 4294967295 ms: a false alarm dozens of times in
		   30 s on the laptop, which hid any real line behind the one-line-in-30-s limit and answered callbacks too early. */
		int32_t waited = (int32_t)(now - wait_start(sf));
		if (waited < (int32_t)FRAME_WATCH_MS) continue;
		static uint32_t logged_at;             /* at most one line in 30 s (a lasting fault would fill the log) */
		static int unlogged;
		if (!sf->frames_warned && logged_at && now - logged_at < 30000) { unlogged++; sf->frames_warned = 1; }
		if (!sf->frames_warned) {
			const struct surface *top = sf;
			while (top->sub && top->sub->parent) top = top->sub->parent;
			char app[64];
			apps_client_id(sf->client, app, sizeof app);
			if (!state[0] && state_fn) state_fn(ud, state, sizeof state);
			fprintf(stderr, "vcomp: frame watch: a %s of %s waited %u ms for its frame signal (visible %d, picture %d%s); %s; answered now\n",
				sf->sub ? "subsurface" : top->win ? "window" : top->pop ? "menu" : "panel", app[0] ? app : "(no app)", (unsigned)waited,
				surface_visible(sf), surface_has_picture(sf), sf->xw ? ", X11" : "", state);
			dbg("frame watch: %s waited %u ms (visible %d, picture %d); %s", app[0] ? app : "(no app)", (unsigned)waited,
			    surface_visible(sf), surface_has_picture(sf), state);
			if (unlogged) fprintf(stderr, "vcomp: frame watch: (%d more waits in the 30 s before this one, not written)\n", unlogged);
			unlogged = 0;
			logged_at = now ? now : 1;
			sf->frames_warned = 1;
		}
		struct frame_cb *cb, *tmp;
		wl_list_for_each_safe(cb, tmp, &sf->frames, link) {
			wl_callback_send_done(cb->res, now);
			wl_resource_destroy(cb->res);
		}
		n++;
	}
	if (n) srv_flush(s);
	return n;
}

int srv_wants_frame(const struct srv *s)
{
	const struct surface *sf;
	wl_list_for_each(sf, &s->surfaces, link)
		if (surface_visible(sf) && !wl_list_empty(&sf->frames) && !apps_client_frozen(sf->client) && !surface_covered(sf)) return 1;
	return 0;
}

/* ---- wl_region ------------------------------------------------------------- */

/* (review 2026-12-06: every region and every copy of one had room for RGN_MAX_OPS steps, 5 KB, though nearly all have one
   rectangle. A region the app builds grows as it needs; a copy has room for just its steps.) */
static struct rgn *rgn_alloc(int cap)
{
	struct rgn *r = calloc(1, sizeof *r + (size_t)cap * sizeof r->op[0]);
	if (r) r->cap = cap;
	return r;
}

struct rgn *rgn_new(void)
{
	return rgn_alloc(4);
}

struct rgn *rgn_copy(const struct rgn *r)
{
	struct rgn *c = rgn_alloc(r && r->n > 0 ? r->n : 1);
	if (c && r) { c->n = r->n; memcpy(c->op, r->op, (size_t)r->n * sizeof r->op[0]); }
	return c;
}

int rgn_contains(const struct rgn *r, int x, int y)
{
	if (!r) return 1;
	int in = 0;
	for (int i = 0; i < r->n; i++) {
		const struct rect *b = &r->op[i].r;
		if (x >= b->x && y >= b->y && x < b->x + b->w && y < b->y + b->h) in = r->op[i].add;
	}
	return in;
}

/* Every point of b inside r. The region is a list of adds and subtractions: b is cut along every edge of r's rectangles that
   crosses it, and one point of each piece is looked up (a piece lies wholly inside or wholly outside each rectangle). r NULL
   (no opaque region): never. A long list (more than 16 steps) is not looked at: then never, which only means drawing more. */
int rgn_covers(const struct rgn *r, struct rect b)
{
	if (!r || r->n < 1 || r->n > 16 || b.w <= 0 || b.h <= 0) return 0;
	int xs[34], ys[34], nx = 0, ny = 0;
	xs[nx++] = b.x; ys[ny++] = b.y;
	for (int i = 0; i < r->n; i++) {
		const struct rect *q = &r->op[i].r;
		int ex[2] = { q->x, q->x + q->w }, ey[2] = { q->y, q->y + q->h };
		for (int k = 0; k < 2; k++) {
			if (ex[k] > b.x && ex[k] < b.x + b.w) xs[nx++] = ex[k];
			if (ey[k] > b.y && ey[k] < b.y + b.h) ys[ny++] = ey[k];
		}
	}
	for (int i = 0; i < nx; i++)                     /* each piece starts at one of these; its first point stands for it */
		for (int j = 0; j < ny; j++)
			if (!rgn_contains(r, xs[i], ys[j])) return 0;
	return 1;
}

static const struct wl_region_interface region_impl;

struct rgn *region_of(struct wl_resource *res)
{
	if (!res || !wl_resource_instance_of(res, &wl_region_interface, &region_impl)) return NULL;
	return wl_resource_get_user_data(res);
}

static void region_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static void region_op(struct wl_resource *r, int add, int32_t x, int32_t y, int32_t w, int32_t h)
{
	struct rgn *g = wl_resource_get_user_data(r);
	if (!g || w <= 0 || h <= 0 || g->n >= RGN_MAX_OPS) return;
	if (g->n >= g->cap) {                            /* more room: twice as much */
		int cap = g->cap * 2 > RGN_MAX_OPS ? RGN_MAX_OPS : g->cap * 2;
		struct rgn *b = realloc(g, sizeof *g + (size_t)cap * sizeof g->op[0]);
		if (!b) { wl_client_post_no_memory(wl_resource_get_client(r)); return; }
		b->cap = cap;
		g = b;
		wl_resource_set_user_data(r, g);
	}
	g->op[g->n].add = add;
	g->op[g->n].r = (struct rect){ x, y, w, h };
	g->n++;
}
static void region_add_req(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; region_op(r, 1, x, y, w, h); }
static void region_sub_req(struct wl_client *c, struct wl_resource *r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; region_op(r, 0, x, y, w, h); }
static void region_free(struct wl_resource *r) { free(wl_resource_get_user_data(r)); }
static const struct wl_region_interface region_impl = { region_destroy_req, region_add_req, region_sub_req };

/* ---- wl_surface ------------------------------------------------------------ */

static void pending_buffer_destroyed(struct wl_listener *l, void *data)
{
	(void)data;
	struct pstate *ps = wl_container_of(l, ps, buffer_destroy);
	wl_list_remove(&l->link);
	wl_list_init(&l->link);
	ps->listening = 0;
	ps->buffer = NULL;      /* the app destroyed it before the commit: the commit shows nothing new */
	ps->has_buffer = 0;
}

static void ps_init(struct pstate *ps)
{
	memset(ps, 0, sizeof *ps);
	ps->scale = 1;
	wl_list_init(&ps->frames);
	wl_list_init(&ps->buffer_destroy.link);
}

static void ps_drop_buffer(struct pstate *ps)
{
	if (ps->listening) {
		wl_list_remove(&ps->buffer_destroy.link);
		wl_list_init(&ps->buffer_destroy.link);
		ps->listening = 0;
	}
	ps->buffer = NULL;
}

static void ps_set_buffer(struct pstate *ps, struct wl_resource *buffer)
{
	ps_drop_buffer(ps);
	ps->has_buffer = 1;
	ps->buffer = buffer;
	if (buffer) {
		ps->buffer_destroy.notify = pending_buffer_destroyed;
		wl_resource_add_destroy_listener(buffer, &ps->buffer_destroy);
		ps->listening = 1;
	}
}

static void ps_free(struct pstate *ps)
{
	ps_drop_buffer(ps);
	struct frame_cb *cb, *tmp;
	wl_list_for_each_safe(cb, tmp, &ps->frames, link) wl_resource_destroy(cb->res);
	free(ps->input);
	ps->input = NULL;
	free(ps->opaque);
	ps->opaque = NULL;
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
	ps_set_buffer(&s->p, buffer);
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

/* Where the picture is solid (2026-11-22: a full-screen browser has a picture with an alpha channel, so the wallpaper was
   drawn under it at every frame; Chromium says its window is solid). Takes effect at the next commit; NULL: nothing is. Only
   used to skip drawing what lies under it (srv_cover), never to draw the picture itself differently. */
static void surface_set_opaque_region(struct wl_client *c, struct wl_resource *res, struct wl_resource *region)
{
	struct surface *s = wl_resource_get_user_data(res);
	struct rgn *copy = NULL;
	if (region) {
		copy = rgn_copy(region_of(region));
		if (!copy) { wl_client_post_no_memory(c); return; }
	}
	free(s->p.opaque);
	s->p.opaque = copy;
	s->p.has_opaque = 1;
}

/* The input region takes effect at the next commit; no region (NULL) means the whole surface. */
static void surface_set_input_region(struct wl_client *c, struct wl_resource *res, struct wl_resource *region)
{
	(void)c;
	struct surface *s = wl_resource_get_user_data(res);
	struct rgn *copy = NULL;
	if (region) {
		copy = rgn_copy(region_of(region));
		if (!copy) { wl_client_post_no_memory(c); return; }
	}
	free(s->p.input);
	s->p.input = copy;
	s->p.has_input = 1;
}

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
	if (s->units > 1) return;                       /* Xwayland's pictures always have the screen's scale (see xwayland.c) */
	s->p.scale = scale;
}

static void surface_offset(struct wl_client *c, struct wl_resource *res, int32_t x, int32_t y) { (void)c; (void)res; (void)x; (void)y; }

/* Give back the picture the surface held (a shared-memory copy or a GPU buffer). */
void surface_release_picture(struct surface *s)
{
	surface_free_pix(s);
	if (s->dbuf) {
		if (s->dbuf->res) wl_buffer_send_release(s->dbuf->res);
		dbuf_unref(s->dbuf);
		s->dbuf = NULL;
	}
	s->bw = s->bh = 0;
	surface_free_texture(s);
}

/* Is the size of this surface's picture checked against its scale? Only for a surface that is shown (a window, a popup, a
   subsurface, a panel of the shell). A surface with no role at all is never drawn here (the pointer picture an app sets
   with wl_pointer.set_cursor, which this desktop ignores in favour of its own arrow, or a drag icon), so the error would end
   the app for nothing: Chromium sets a 9x16 pointer picture at scale 2 and was cut off every time (2026-11-21).
   (Xwayland's X11 windows have any size in physical pixels.) */
static int size_must_fit_scale(const struct surface *s)
{
	return s->units <= 1 && (s->role != ROLE_NONE || s->sub || s->xs || s->panel);
}

/* wl_surface.damage uses the destination coordinates of the pending viewport.
   Invert its crop and scale before copying changed pixels. Round outwards and
   clip before converting to integers, even for damage extending past an edge. */
static int damage_axis(long start, long end, double origin, double step, int limit, long *lo, long *hi)
{
	double a = floor(origin + start * step), b = ceil(origin + end * step);
	if (a >= limit || b <= 0 || b <= a) return 0;
	*lo = a <= 0 ? 0 : (long)a;
	*hi = b >= limit ? limit : (long)b;
	return 1;
}

/* Take what changed of a shared-memory picture: straight into the texture (with a GPU), or into our own copy (without). 0: done;
   -1: the app was sent an error (or we ran out of memory) and the commit stops. */
static int take_picture(struct surface *s, struct pstate *ps, struct rect *out, int *nout, int *full)
{
	struct wl_shm_buffer *sb = wl_shm_buffer_get(ps->buffer);
	if (!sb) { wl_resource_post_error(s->res, WL_DISPLAY_ERROR_INVALID_OBJECT, "only shared-memory and dmabuf buffers are supported"); return -1; }
	int w = wl_shm_buffer_get_width(sb), h = wl_shm_buffer_get_height(sb), stride = wl_shm_buffer_get_stride(sb);
	uint32_t fmt = wl_shm_buffer_get_format(sb);
	int scale = ps->scale;
	if (w < 1 || h < 1 || w > SRV_MAX_SIZE || h > SRV_MAX_SIZE || (long)w * h > SRV_MAX_PIXELS) {
		wl_client_post_no_memory(s->client);
		return -1;
	}
	if (size_must_fit_scale(s) && (w % scale || h % scale)) {
		wl_resource_post_error(s->res, WL_SURFACE_ERROR_INVALID_SIZE, "buffer size %dx%d is not a multiple of the scale %d", w, h, scale);
		return -1;
	}
	if (fmt != WL_SHM_FORMAT_ARGB8888 && fmt != WL_SHM_FORMAT_XRGB8888) {
		wl_resource_post_error(s->res, WL_DISPLAY_ERROR_INVALID_OBJECT, "unsupported picture format");
		return -1;
	}
	/* The rows must be as long as the picture is wide. libwayland only checks that the stride is at least the width in
	   PIXELS; with a stride below 4 x width the copy below would read past the end of the app's memory (and end the whole
	   desktop). Found in the review of 2026-11. */
	if (stride < w * 4) {
		wl_resource_post_error(ps->buffer, WL_SHM_ERROR_INVALID_STRIDE, "the picture's rows are too short: stride %d for a width of %d", stride, w);
		return -1;
	}
	int resized = !s->shm || s->bw != w || s->bh != h;
	int gpu = s->srv->gpu != NULL;
	if (resized) {
		/* (while both pictures exist the old one is still counted; the new size is checked against the allowance first) */
		struct climit *lim = climit_of(s->client);
		if (lim && lim->pix_bytes - s->pix_bytes + (long)w * h * 4 > CLIENT_MAX_PICTURE_BYTES) {
			if (log_allowed()) fprintf(stderr, "vcomp: an app wants more than %ld MB of pictures kept: disconnected\n", CLIENT_MAX_PICTURE_BYTES >> 20);
			wl_client_post_no_memory(s->client);
			return -1;
		}
	}
	uint32_t *np = s->pix;
	uint8_t *nm = NULL;
	int alpha = fmt == WL_SHM_FORMAT_ARGB8888;
	/* the see-through map only for the shell's panels, the one place it is asked (panel_hit); an outside app's window with
	   alpha made one of up to 648 KB and looked at every changed pixel for nothing (review 2026-12-06) */
	int want_mask = gpu && alpha && s->panel;
	if (resized && !gpu) {
		np = malloc((size_t)w * h * 4);
		if (!np) { wl_client_post_no_memory(s->client); return -1; }
	}
	if (want_mask && (resized || !s->amask)) {
		nm = calloc((size_t)(w + 7) / 8, (size_t)h);
		if (!nm) { wl_client_post_no_memory(s->client); return -1; }
	}
	/* The damage, in buffer pixels. */
	struct rect list[SRV_MAX_DMG];
	/* (no texture: let go while minimised (wm.c), or it could not be made: the whole picture is taken) */
	int n = 0, all = resized || ps->dmg_full || (want_mask && !s->amask) || (gpu && !s->tex);
	for (int i = 0; i < ps->ndmg && !all; i++) {
		struct rect r = ps->dmg[i].r;
		long x0 = r.x, y0 = r.y, x1 = (long)r.x + r.w, y1 = (long)r.y + r.h;
		if (!ps->dmg[i].in_buffer) {
			const struct vport *v = &ps->vp;
			if (v->has_src || v->has_dst) {
				double sx = v->has_src ? v->sx * scale : 0, sy = v->has_src ? v->sy * scale : 0;
				double sw = v->has_src ? v->sw * scale : w, sh = v->has_src ? v->sh * scale : h;
				if (!damage_axis(x0, x1, sx, v->has_dst ? sw / v->dw : scale, w, &x0, &x1) ||
				    !damage_axis(y0, y1, sy, v->has_dst ? sh / v->dh : scale, h, &y0, &y1)) continue;
			} else {
				x0 *= scale; y0 *= scale; x1 *= scale; y1 *= scale;
			}
		}
		if (x0 < 0) x0 = 0;
		if (y0 < 0) y0 = 0;
		if (x1 > w) x1 = w;
		if (y1 > h) y1 = h;
		if (x1 > x0 && y1 > y0) list[n++] = (struct rect){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
	}
	if (!n && !all && ps->ndmg == 0 && !s->shm) all = 1;
	/* Scrolling on the GPU (voidix_scroll_v1.moved, scroll.c): the band's rows are turned round in the texture instead of
	   being taken again; only the rows the damage names come from the buffer. Possible for an opaque picture of the same
	   size already in the texture; the band must be the one already turned, or the texture must still be in order. When
	   it is not possible, the whole band is taken from the buffer (the app's damage leaves the moved rows out). */
	int moved = 0;
	struct rect band = { 0, 0, 0, 0 };
	if (ps->mv_set) {
		int my = ps->mv_y, mh = ps->mv_h, md = ps->mv_dy;
		ps->mv_set = 0;
		if (my >= 0 && mh > 0 && my <= h - mh && md != 0 && md > -mh && md < mh) {
			band = (struct rect){ 0, my, w, mh };
			if (gpu && !alpha && !resized && !all && s->tex && (s->ring_h == 0 || s->ring_off == 0 || (s->ring_y == my && s->ring_h == mh))) {
				if (s->ring_y != my || s->ring_h != mh) { s->ring_y = my; s->ring_h = mh; s->ring_off = 0; }
				s->ring_off = ((s->ring_off + md) % mh + mh) % mh;
				if (s->ring_off == 0) s->ring_h = 0;                 /* (back in order) */
				moved = 1;
			} else if (!all && n < SRV_MAX_DMG) list[n++] = band;   /* take the whole band */
			else all = 1;
		}
	}
	if (all && gpu && s->ring_h) { s->ring_y = s->ring_h = s->ring_off = 0; }   /* everything is taken again: in order */
	/* The rows that changed, first to last (the rows a picture kept on the CPU must still send to the GPU). */
	int ry0 = all ? 0 : h, ry1 = all ? h : 0;
	for (int i = 0; i < n && !all; i++) {
		if (list[i].y < ry0) ry0 = list[i].y;
		if (list[i].y + list[i].h > ry1) ry1 = list[i].y + list[i].h;
	}
	wl_shm_buffer_begin_access(sb);
	const uint8_t *data = wl_shm_buffer_get_data(sb);
	if (gpu) {
		/* Straight into the GPU's copy: the attached picture is always the whole picture, the damage says which parts
		   changed, and only those boxes are sent from it. No copy of our own is kept. */
		if (resized || !s->tex) {
			surface_free_texture(s);
			s->tex = gpu_texture_new(w, h, NULL);
			s->tex_w = w; s->tex_h = h;
		}
		if (nm) { free(s->amask); s->amask = nm; }
		if (!want_mask) { free(s->amask); s->amask = NULL; }
		s->bw = w; s->bh = h;
		if (s->tex && all) send_rect(s, data, stride, (struct rect){ 0, 0, w, h });
		else if (s->tex) {
			struct rect up[SRV_MAX_DMG];
			memcpy(up, list, (size_t)n * sizeof *up);
			int nu = join_overlaps(up, n);
			for (int i = 0; i < nu; i++) send_rect(s, data, stride, up[i]);
		}
	} else if (all) {
		for (int y = 0; y < h; y++) memcpy(np + (size_t)y * w, data + (size_t)y * stride, (size_t)w * 4);
	} else {
		for (int i = 0; i < n; i++)
			for (int y = list[i].y; y < list[i].y + list[i].h; y++)
				memcpy(np + (size_t)y * w + list[i].x, data + (size_t)y * stride + (size_t)list[i].x * 4, (size_t)list[i].w * 4);
	}
	wl_shm_buffer_end_access(sb);   /* if the app cut its memory short, this tells it off (and the picture holds zeros) */
	/* Without a GPU: the rows the GPU's copy lacks now (added to what was not sent yet). */
	if (!gpu && ry1 > ry0) {
		if (s->dirty_y1 <= s->dirty_y0) { s->dirty_y0 = ry0; s->dirty_y1 = ry1; }
		else { if (ry0 < s->dirty_y0) s->dirty_y0 = ry0; if (ry1 > s->dirty_y1) s->dirty_y1 = ry1; }
	}
	if (resized) {
		if (!gpu) { free(s->pix); s->pix = np; }
		s->bw = w; s->bh = h;
		pix_account(s, (long)w * h * 4);
	}
	s->shm = 1;
	s->has_alpha = fmt == WL_SHM_FORMAT_ARGB8888;
	if (moved && !all && n < SRV_MAX_DMG) list[n++] = band;      /* the screen shows the band moved */
	else if (moved) all = 1;
	if (all) { *full = 1; *nout = 0; }
	else { *full = 0; memcpy(out, list, (size_t)n * sizeof *list); *nout = n; }
	return 0;
}

/* A new GPU picture: it replaces whatever the surface showed (the old buffer goes back to the app). */
static int take_dmabuf(struct surface *s, struct pstate *ps, struct dbuf *d)
{
	if (size_must_fit_scale(s) && (d->w % ps->scale || d->h % ps->scale)) {
		wl_resource_post_error(s->res, WL_SURFACE_ERROR_INVALID_SIZE, "buffer size %dx%d is not a multiple of the scale %d", d->w, d->h, ps->scale);
		return -1;
	}
	if (s->dbuf != d) {
		if (s->dbuf && s->dbuf->res) wl_buffer_send_release(s->dbuf->res);
		if (s->dbuf) dbuf_unref(s->dbuf);
		dbuf_ref(d);
		s->dbuf = d;
	}
	surface_free_pix(s);
	surface_free_texture(s);
	s->bw = d->w; s->bh = d->h;
	s->has_alpha = d->has_alpha;
	return 0;
}

/* Make a state live: the picture, its size, input region and frame callbacks. `ps` is s->p, or the cache of a subsurface. */
static void apply_state(struct surface *s, struct pstate *ps, int roles)
{
	struct srv *srv = s->srv;
	struct rect old = surface_phys_rect(srv, s);
	struct rect dmg[SRV_MAX_DMG];
	int ndmg = 0, full = 0, changed = 0, scaled_dmabuf_damage = 0;

	if (ps->has_buffer) {
		if (!ps->buffer) {
			if (surface_has_picture(s)) { surface_release_picture(s); changed = 1; }
		} else {
			struct wl_resource *buf = ps->buffer;
			struct dbuf *d = dbuf_of(buf);
			if (d) {
				scaled_dmabuf_damage = 1;
				for (int i = 0; i < ps->ndmg; i++)
					if (!ps->dmg[i].in_buffer) scaled_dmabuf_damage = 0;
				/* The damage describes changes from the previous surface state,
				 * including when clients rotate between different buffers. */
				full = !s->dbuf || s->bw != d->w || s->bh != d->h ||
				       s->dbuf->fourcc != d->fourcc || s->dbuf->modifier != d->modifier ||
				       ps->scale != s->scale || ps->dmg_full || !ps->ndmg;
				if (!full) for (int i = 0; i < ps->ndmg; i++) {
					struct rect r = ps->dmg[i].r;
					long x0 = r.x, y0 = r.y, x1 = (long)r.x + r.w, y1 = (long)r.y + r.h;
					if (!ps->dmg[i].in_buffer) {
						x0 *= ps->scale; y0 *= ps->scale;
						x1 *= ps->scale; y1 *= ps->scale;
					}
					if (x0 < 0) x0 = 0;
					if (y0 < 0) y0 = 0;
					if (x1 > d->w) x1 = d->w;
					if (y1 > d->h) y1 = d->h;
					if (x1 > x0 && y1 > y0)
						dmg[ndmg++] = (struct rect){ (int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0) };
				}
				if (take_dmabuf(s, ps, d)) { ps_drop_buffer(ps); ps->has_buffer = 0; return; }
			} else {
				if (take_picture(s, ps, dmg, &ndmg, &full)) { ps_drop_buffer(ps); ps->has_buffer = 0; return; }
				if (s->dbuf) { dbuf_unref(s->dbuf); s->dbuf = NULL; }
				wl_buffer_send_release(buf);
			}
			changed = 1;
		}
		ps_drop_buffer(ps);
		ps->has_buffer = 0;
	} else if (ps->scale != s->scale && surface_has_picture(s) && (s->bw % ps->scale || s->bh % ps->scale)) {
		wl_resource_post_error(s->res, WL_SURFACE_ERROR_INVALID_SIZE, "buffer size is not a multiple of the new scale");
		return;
	}
	if (ps->scale != s->scale) { s->scale = ps->scale; changed = full = 1; }
	if (ps->vp.has_src || ps->vp.has_dst || s->vp.has_src || s->vp.has_dst) {
		const struct vport *v = &ps->vp;
		if (v->has_src && !v->has_dst && (v->sw != floor(v->sw) || v->sh != floor(v->sh))) {
			if (s->viewport) wl_resource_post_error(s->viewport, WP_VIEWPORT_ERROR_BAD_SIZE, "the source size is not a whole number and there is no destination size");
			return;
		}
		if (v->has_src && surface_has_picture(s) &&
		    (v->sx + v->sw > (double)s->bw / s->scale + 1e-6 || v->sy + v->sh > (double)s->bh / s->scale + 1e-6)) {
			if (s->viewport) wl_resource_post_error(s->viewport, WP_VIEWPORT_ERROR_OUT_OF_BUFFER, "the source rectangle reaches outside the buffer");
			return;
		}
		if (v->has_src != s->vp.has_src || v->has_dst != s->vp.has_dst || v->dw != s->vp.dw || v->dh != s->vp.dh ||
		    v->sx != s->vp.sx || v->sy != s->vp.sy || v->sw != s->vp.sw || v->sh != s->vp.sh) {
			s->vp = *v;
			changed = full = 1;
		}
		/* SHM uploads and surface-coordinate damage still need the conservative path. */
		if ((s->vp.has_src || s->vp.has_dst) && !scaled_dmabuf_damage) full = 1;
	}
	ps->ndmg = 0; ps->dmg_full = 0;
	ps->mv_set = 0;                                         /* (a move without a new picture means nothing) */
	if (ps->has_input) {
		free(s->input);
		s->input = ps->input;
		ps->input = NULL;
		ps->has_input = 0;
	}
	if (ps->has_opaque) {
		free(s->opaque);
		s->opaque = ps->opaque;
		ps->opaque = NULL;
		ps->has_opaque = 0;
	}
	if (!wl_list_empty(&ps->frames)) {
		if (wl_list_empty(&s->frames)) { s->frames_since = seat_now(); s->frames_warned = 0; }
		wl_list_insert_list(s->frames.prev, &ps->frames);
		wl_list_init(&ps->frames);
	}

	if (roles) {
		xwl_surface_postcommit(s);                      /* (first: an X11 window may get its vcomp window now) */
		xdg_postcommit(s, surface_has_picture(s));
		panel_postcommit(s);
	}

	struct rect neu = surface_phys_rect(srv, s);
	if (!rect_eq(old, neu)) {
		if (s->panel) { panel_damage(s->panel, old); panel_damage(s->panel, neu); }
		else { srv_damage_phys(srv, old); srv_damage_phys(srv, neu); }
	} else if (changed && !rect_empty(neu)) {
		if (full) srv_damage_phys(srv, neu);
		else for (int i = 0; i < ndmg; i++) srv_damage_phys(srv, buf_to_phys(srv, s, dmg[i], neu));
	}
	if (surface_visible(s) && !s->entered) surface_send_enter(srv, s);
	srv_changed(srv);
}

void surface_drop_cache(struct surface *s)
{
	if (!s->has_cache) return;
	if (s->cache.has_buffer && s->cache.buffer) {
		struct dbuf *d = dbuf_of(s->cache.buffer);
		if (d || wl_shm_buffer_get(s->cache.buffer)) wl_buffer_send_release(s->cache.buffer);
	}
	ps_free(&s->cache);
	s->has_cache = 0;
}

struct surface *surface_root(struct surface *sf)
{
	for (int i = 0; sf->sub && sf->sub->parent && i < 64; i++) sf = sf->sub->parent;
	return sf;
}

/* A synchronized subsurface commits: what it collected is kept, merged with what an earlier commit kept, until the parent commits. */
void surface_cache_commit(struct surface *s)
{
	struct pstate *src = &s->p, *dst = &s->cache;
	if (!s->has_cache) { ps_init(dst); s->has_cache = 1; }
	if (src->has_buffer) {
		if (dst->has_buffer && dst->buffer) wl_buffer_send_release(dst->buffer);   /* the earlier kept one was never shown */
		ps_set_buffer(dst, src->buffer);
		ps_drop_buffer(src);
		src->has_buffer = 0;
	}
	dst->scale = src->scale;
	dst->vp = src->vp;
	if (src->mv_set) { src->mv_set = 0; dst->dmg_full = 1; }      /* a synchronized subsurface does not scroll on the GPU: taken whole */
	if (dst->dmg_full || src->dmg_full || dst->ndmg + src->ndmg > SRV_MAX_DMG) { dst->dmg_full = 1; dst->ndmg = 0; }
	else { memcpy(dst->dmg + dst->ndmg, src->dmg, (size_t)src->ndmg * sizeof src->dmg[0]); dst->ndmg += src->ndmg; }
	src->ndmg = 0; src->dmg_full = 0;
	if (src->has_input) {
		free(dst->input);
		dst->input = src->input;
		dst->has_input = 1;
		src->input = NULL;
		src->has_input = 0;
	}
	if (src->has_opaque) {
		free(dst->opaque);
		dst->opaque = src->opaque;
		dst->has_opaque = 1;
		src->opaque = NULL;
		src->has_opaque = 0;
	}
	if (!wl_list_empty(&src->frames)) {
		wl_list_insert_list(dst->frames.prev, &src->frames);
		wl_list_init(&src->frames);
	}
}

void surface_apply_cache(struct surface *s)
{
	if (!s->has_cache) return;
	s->has_cache = 0;
	apply_state(s, &s->cache, 0);
	ps_free(&s->cache);
	sub_after_commit(s);
	panel_window_changed(s->srv, s);
}

static void surface_commit(struct wl_client *client, struct wl_resource *res)
{
	(void)client;
	struct surface *s = wl_resource_get_user_data(res);
	if (xdg_precommit(s)) return;
	if (s->sub && sub_effectively_sync(s)) { surface_cache_commit(s); return; }
	apply_state(s, &s->p, 1);
	sub_after_commit(s);
	hold_commit(s);
	panel_window_changed(s->srv, s);
}

static const struct wl_surface_interface surface_impl = {
	.destroy = surface_destroy_req,
	.attach = surface_attach,
	.damage = surface_damage,
	.frame = surface_frame,
	.set_opaque_region = surface_set_opaque_region,
	.set_input_region = surface_set_input_region,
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
	xwl_surface_gone(s);
	xdg_surface_gone(s);
	panel_surface_gone(s);
	sub_surface_gone(s);
	viewport_surface_gone(s);
	srv_damage_phys(srv, was);
	struct frame_cb *cb, *tmp;
	wl_list_for_each_safe(cb, tmp, &s->frames, link) wl_resource_destroy(cb->res);
	ps_free(&s->p);
	if (s->has_cache) ps_free(&s->cache);
	surface_free_texture(s);
	if (s->dbuf) dbuf_unref(s->dbuf);
	free(s->input);
	free(s->opaque);
	surface_free_pix(s);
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
	s->scale = 1;
	wl_list_init(&s->frames);
	ps_init(&s->p);
	xwl_surface_new(s);
	sub_surface_init(s);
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
	struct rgn *g = rgn_new();
	if (!g) { wl_resource_destroy(r); wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &region_impl, g, region_free);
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
	wl_list_init(&s->xdgss);
	wl_list_init(&s->all_popups);
	s->display = wl_display_create();
	if (!s->display) { free(s); return NULL; }
	s->loop = wl_display_get_event_loop(s->display);
	wl_display_add_client_created_listener(s->display, &climit_listener);

	const char *dir = socket_dir ? socket_dir : getenv("XDG_RUNTIME_DIR");
	if (!dir || !*dir) dir = "/run/vcomp";
	mkdir(dir, 0711);
	chmod(dir, 0711);                       /* apps run as their own users (milestone 9): they may reach the socket, not list the folder */
	setenv("XDG_RUNTIME_DIR", dir, 1);
	const char *name = wl_display_add_socket_auto(s->display);
	if (!name) {
		fprintf(stderr, "vcomp: cannot create the Wayland socket in %s: %s\n", dir, strerror(errno));
		wl_display_destroy(s->display);
		free(s);
		return NULL;
	}
	{
		char sp[300];
		snprintf(sp, sizeof sp, "%s/%s", dir, name);
		if (chmod(sp, 0666)) fprintf(stderr, "vcomp: cannot open the socket to apps: %s\n", strerror(errno));
	}
	/* A frozen app reads nothing: let messages for it wait in a larger buffer instead of disconnecting it at 4 KB. */
	wl_display_set_default_max_buffer_size(s->display, 1 << 20);
	snprintf(s->socket, sizeof s->socket, "%s", name);
	dbg_init(s);

	if (!wl_global_create(s->display, &wl_compositor_interface, 6, s, compositor_bind) ||
	    !wl_global_create(s->display, &wl_output_interface, 4, s, output_bind) ||
	    wl_display_init_shm(s->display) || xdg_init(s) || seat_init(s) || panel_init(s) || sub_init(s) || viewport_init(s) || capture_init(s) || scroll_init(s) || gesture_init(s) || hold_init(s) ||
	    xwl_init(s)) {
		fprintf(stderr, "vcomp: cannot set up the Wayland server\n");
		wl_display_destroy(s->display);
		free(s);
		return NULL;
	}
	wm_init(s, font_dir);
	anim_init(s);
	look_defaults(&s->look);
	return s;
}

/* Settings wrote the look file: the dots' colours, the corners, the maximise style and the animations may be others now. Maximised windows
   take their new place (with or without the gap); every window is drawn again. */
void srv_set_look(struct srv *s, const struct look *l)
{
	int gap = s->look.max_gap != l->max_gap || look_autohide(&s->look) != look_autohide(l);
	s->look = *l;
	if (!s->anim_fixed) s->anim_ms = look_anim_ms(l);         /* the style's length at the speed chosen (0: Off) */
	struct window *w;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->mapped) continue;
		srv_damage_window(s, w);
		if (gap && w->maximized) window_layout(w, 1);
	}
	srv_changed(s);
}

void srv_destroy(struct srv *s)
{
	if (!s) return;
	xwl_finish(s);
	s->in_wl = 1;                                     /* nothing is sent from here on (see srv_flush) */
	wl_display_destroy_clients(s->display);
	capture_finish(s);
	panel_finish(s);
	wm_finish(s);
	anim_finish(s);
	seat_finish(s);
	wl_display_destroy(s->display);
	free(s);
}

const char *srv_socket_name(const struct srv *s) { return s->socket; }
int srv_fd(struct srv *s) { return wl_event_loop_get_fd(s->loop); }

/* Sending what is queued to the clients is never done from inside libwayland (2026-12-06, tests/shell/tables.sh: 28 apps
   killed at once; the compositor spun in wl_display_flush_clients or crashed in libwayland, about 1 run in 2). libwayland
   ends a client by running its destroy handlers first; ours (a window unmapped, the focus moving, the shell told) flushed,
   and a flush ends every client whose connection is gone: the client being ended a second time, or the one the outer
   flush was about to go to, was freed under it. In there srv_flush only notes it, and the outer call (srv_dispatch,
   srv_client_destroy, srv_flush itself) sends it when libwayland has returned. */
void srv_flush(struct srv *s)
{
	if (s->in_wl) { s->flush_later = 1; return; }
	s->in_wl = 1;
	for (int round = 0; round < 8; round++) {         /* ending a client queues events for others (the focus moves) */
		s->flush_later = 0;
		wl_display_flush_clients(s->display);
		if (!s->flush_later) break;
	}
	s->in_wl = 0;
}

void srv_dispatch(struct srv *s, int wait_ms)
{
	s->in_wl++;
	wl_event_loop_dispatch(s->loop, wait_ms);
	s->in_wl--;
	srv_flush(s);
}

void srv_client_destroy(struct srv *s, struct wl_client *c)
{
	s->in_wl++;
	wl_client_destroy(c);
	s->in_wl--;
	if (s->flush_later) srv_flush(s);
}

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
