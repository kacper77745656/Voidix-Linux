/* anim.c: animations (milestone 7, step 6). Every animation takes about 0.2 s and has one style: a fade plus a
   small movement (decided 2026-10-17). srv_set_animation_ms(0) turns them all off (the Settings switch comes
   with milestone 9b; until then the value is fixed at start-up).

   Since milestone 8 step 4b the GPU does the drawing, and two kinds of picture are animated:
   - a window that is there (appearing, coming back from minimised, changing shape): drawn as usual, but into a picture
     off-screen (frame, title bar, text and the app's picture, on a transparent background), and that picture is drawn on
     the screen shifted by the current offset and faded by the current opacity, so the rounded corners and everything
     else fade together as one;
   - a window that is going away (closed, minimised, or the old look of a window that changes shape): a "ghost",
     a snapshot of how it looked (the same kind of picture, made once), drawn on top of the windows and faded out. A
     ghost is made only for the topmost window, so it never covers a window that was in front of it.

   Everything is worked out from the clock at the moment srv_tick is called, once before each frame, so the
   picture drawn and the damage reported always belong to the same time. */
#define _GNU_SOURCE
#include "srv_priv.h"
#include <stdlib.h>
#include <string.h>

#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))

static struct rect isect(struct rect a, struct rect b)
{
	int x0 = MAX(a.x, b.x), y0 = MAX(a.y, b.y), x1 = MIN(a.x + a.w, b.x + b.w), y1 = MIN(a.y + a.h, b.y + b.h);
	if (x1 <= x0 || y1 <= y0) return (struct rect){ 0, 0, 0, 0 };
	return (struct rect){ x0, y0, x1 - x0, y1 - y0 };
}

static int round_div(long v, long d) { return (int)((v >= 0 ? v + d / 2 : v - d / 2) / d); }

int anim_eval(const struct anim *a, uint32_t now, int *alpha, int *dx, int *dy)
{
	uint32_t el = now - a->t0;
	if ((int32_t)el < 0) el = 0;                      /* the clock moved less than a millisecond back: not started yet */
	int done = a->dur <= 0 || el >= (uint32_t)a->dur;
	long p = done ? 1000 : (long)el * 1000 / a->dur;
	long e;
	if (a->ease_in) e = p * p / 1000;
	else { long q = 1000 - p; e = 1000 - q * q * q / 1000000; }
	*alpha = a->a0 + round_div((long)(a->a1 - a->a0) * e, 1000);
	*dx = a->dx0 + round_div((long)(a->dx1 - a->dx0) * e, 1000);
	*dy = a->dy0 + round_div((long)(a->dy1 - a->dy0) * e, 1000);
	if (*alpha < 0) *alpha = 0;
	if (*alpha > 256) *alpha = 256;
	return done;
}

void anim_init(struct srv *s) { s->anim_ms = ANIM_DEFAULT_MS; }

static void ghost_free(struct ghost *g)
{
	if (g->tex) gpu_texture_free(g->tex);
	g->tex = 0;
	g->active = 0;
}

void anim_finish(struct srv *s)
{
	for (int i = 0; i < ANIM_GHOSTS; i++) ghost_free(&s->ghosts[i]);
}

void srv_set_animation_ms(struct srv *s, int ms) { s->anim_ms = ms < 0 ? 0 : ms; }
void srv_set_ping(struct srv *s, unsigned every_ms, unsigned stuck_ms) { s->ping_every_ms = every_ms; s->ping_stuck_ms = stuck_ms; }
void srv_set_shell_uid(struct srv *s, int uid) { s->shell_uid = uid; }

int srv_animating(const struct srv *s)
{
	if (s->flash.active) return 1;
	const struct window *w;
	wl_list_for_each(w, &s->windows, link) if (w->an.active) return 1;
	for (int i = 0; i < ANIM_GHOSTS; i++) if (s->ghosts[i].active) return 1;
	return panel_animating(s);
}

/* Is `w` the topmost window that is on the screen? */
static int topmost_visible(const struct srv *s, const struct window *w)
{
	const struct window *c;
	wl_list_for_each(c, &s->windows, link)
		if (c->mapped && c->surf && surface_has_picture(c->surf) && !c->minimized) return c == w;
	return 0;
}

/* The frame of `w` as it is drawn now: the real place moved by the animation's offset. */
static struct rect shifted_frame(const struct srv *s, const struct window *w, int dx, int dy)
{
	struct rect f = window_frame_phys(s, w);
	if (rect_empty(f)) return f;
	f.x += dx * s->out.scale;
	f.y += dy * s->out.scale;
	return f;
}

/* ---- starting ------------------------------------------------------------------------------ */

static void start_live(struct window *w)
{
	struct srv *s = w->srv;
	if (w->an.active) srv_damage_phys(s, w->an_shown);
	w->an = (struct anim){ .active = 1, .t0 = seat_now(), .dur = s->anim_ms, .a0 = 0, .a1 = 256, .dy0 = ANIM_RISE, .dy1 = 0 };
	w->an_shown = shifted_frame(s, w, 0, ANIM_RISE);
	srv_damage_phys(s, w->an_shown);
}

void anim_window_in(struct window *w)
{
	struct srv *s = w->srv;
	if (!s->anim_ms || !w->mapped || w->minimized || !w->surf || !surface_has_picture(w->surf)) return;
	start_live(w);
}

/* A snapshot of the topmost window `w` as it looks now, set to fade out. */
static void ghost_add(struct window *w, int a0, int dx0, int dy0, int dy1, int ease_in)
{
	struct srv *s = w->srv;
	struct rect f = isect(window_frame_phys(s, w), (struct rect){ 0, 0, s->out.width, s->out.height });
	if (rect_empty(f)) return;
	if (!s->gpu) return;
	struct ghost *g = NULL;
	for (int i = 0; i < ANIM_GHOSTS && !g; i++) if (!s->ghosts[i].active) g = &s->ghosts[i];
	if (!g) return;                                   /* too many at once: this one just disappears */
	unsigned tex = gpu_picture_new(s->gpu, f.w, f.h);
	if (!tex) return;
	if (gpu_target_picture(s->gpu, tex, f)) { gpu_texture_free(tex); return; }
	srv_render_window_plain(s, w);                    /* the window alone, on a transparent picture */
	gpu_target_screen(s->gpu);
	g->tex = tex;
	g->r = f;
	g->an = (struct anim){ .active = 1, .t0 = seat_now(), .dur = s->anim_ms, .a0 = a0, .a1 = 0, .dx0 = dx0, .dx1 = dx0, .dy0 = dy0, .dy1 = dy1, .ease_in = ease_in };
	g->shown = f;
	g->active = 1;
	srv_damage_phys(s, f);
}

/* The animation a window has now is stopped; returns the opacity and offset it had. */
static void stop_live(struct window *w, int *alpha, int *dx, int *dy)
{
	*alpha = 256; *dx = *dy = 0;
	if (!w->an.active) return;
	anim_eval(&w->an, seat_now(), alpha, dx, dy);
	srv_damage_phys(w->srv, w->an_shown);
	w->an.active = 0;
	w->an_shown = (struct rect){ 0, 0, 0, 0 };
}

void anim_window_out(struct window *w)
{
	struct srv *s = w->srv;
	int a, dx, dy;
	stop_live(w, &a, &dx, &dy);
	if (!s->anim_ms || a <= 0 || !w->mapped || w->minimized || !topmost_visible(s, w)) return;
	ghost_add(w, a, dx, dy, dy + ANIM_RISE, 1);
}

void anim_window_change(struct window *w)
{
	struct srv *s = w->srv;
	if (!s->anim_ms || !w->mapped || w->minimized || !w->surf || !surface_has_picture(w->surf)) return;
	int a, dx, dy;
	stop_live(w, &a, &dx, &dy);
	if (a > 0 && topmost_visible(s, w)) ghost_add(w, a, dx, dy, dy, 0);    /* the old look stays in place and fades out */
	start_live(w);                                                            /* the new look fades in */
}

/* ---- every frame --------------------------------------------------------------------------- */

long srv_next_ms(struct srv *s)
{
	long best = xdg_next_ms(s, seat_now());
	long d = apps_next_ms();
	if (d >= 0 && (best < 0 || d < best)) best = d;
	d = wm_wake_next_ms(s, seat_now());
	if (d >= 0 && (best < 0 || d < best)) best = d;
	d = dbg_next_ms();
	if (d >= 0 && (best < 0 || d < best)) best = d;
	d = capture_next_ms(s, seat_now());
	if (d >= 0 && (best < 0 || d < best)) best = d;
	if (!s->screen_away) {
		d = srv_frame_watch_next_ms(s, seat_now());
		if (d >= 0 && (best < 0 || d < best)) best = d;
	}
	d = srv_covered_next_ms(s, seat_now());
	if (d >= 0 && (best < 0 || d < best)) best = d;
	return best;
}

void srv_tick(struct srv *s)
{
	uint32_t now = seat_now();
	s->anim_now = now;
	xdg_ping_tick(s, now);
	dbg_tick();
	wm_wake_tick(s, now);                             /* (before apps_tick: a window being brought back thaws its app) */
	apps_tick(s);
	shell_sync(s);                                    /* the shell hears what the windows did since the last round */
	panel_animate(s, now);
	capture_tick(s, now);
	flash_tick(s, now);
	struct window *w;
	int fading = 0;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->an.active) continue;
		int a, dx, dy;
		int done = anim_eval(&w->an, now, &a, &dx, &dy);
		srv_damage_phys(s, w->an_shown);
		if (done) {
			w->an.active = 0;
			w->an_shown = (struct rect){ 0, 0, 0, 0 };
			srv_damage_window(s, w);                  /* the last picture is the plain one */
			continue;
		}
		fading = 1;
		w->an_shown = shifted_frame(s, w, dx, dy);
		srv_damage_phys(s, w->an_shown);
	}
	if (!fading && s->gpu && s->gpu->scratch) gpu_scratch_free(s->gpu);   /* no window fades now: its picture is not needed */
	for (int i = 0; i < ANIM_GHOSTS; i++) {
		struct ghost *g = &s->ghosts[i];
		if (!g->active) continue;
		int a, dx, dy;
		int done = anim_eval(&g->an, now, &a, &dx, &dy);
		srv_damage_phys(s, g->shown);
		if (done) { ghost_free(g); continue; }
		g->shown = (struct rect){ g->r.x + dx * s->out.scale, g->r.y + dy * s->out.scale, g->r.w, g->r.h };
		srv_damage_phys(s, g->shown);
	}
	srv_covered_tick(s);                              /* (after the animations: a window that has just stopped moving counts) */
}

/* ---- the flash that shows a screenshot was taken (maintainer, 2026-10-17: a brief flash on the captured area) ----------------- */

/* A white flash on a rectangle (logical pixels), fading out in one animation length. Nothing if animations are off. */
void flash_start(struct srv *s, struct rect lr)
{
	if (s->anim_ms <= 0) return;
	if (lr.w < 1 || lr.h < 1 || lr.x < -100000 || lr.y < -100000 || lr.x > 100000 || lr.y > 100000 || lr.w > 100000 || lr.h > 100000) return;
	int sc = s->out.scale;
	struct rect r = isect((struct rect){ lr.x * sc, lr.y * sc, lr.w * sc, lr.h * sc }, (struct rect){ 0, 0, s->out.width, s->out.height });
	if (rect_empty(r)) return;
	srv_damage_phys(s, s->flash.r);
	s->flash.r = r;
	s->flash.an = (struct anim){ .active = 1, .t0 = seat_now(), .dur = s->anim_ms, .a0 = 150, .a1 = 0 };
	s->flash.active = 1;
	srv_damage_phys(s, r);
}

void flash_tick(struct srv *s, uint32_t now)
{
	if (!s->flash.active) return;
	int a, dx, dy;
	int done = anim_eval(&s->flash.an, now, &a, &dx, &dy);
	srv_damage_phys(s, s->flash.r);
	if (done) s->flash.active = 0;
}

void flash_render(struct srv *s)
{
	if (!s->flash.active) return;
	int a, dx, dy;
	anim_eval(&s->flash.an, s->anim_now, &a, &dx, &dy);
	if (a > 0) gpu_fill(s->gpu, s->flash.r, 0xffffff, (float)a / 256.0f);
}

/* ---- drawing ------------------------------------------------------------------------------- */

/* The window is drawn where the animation puts it (whole logical pixels): off-screen into the scratch picture, as one picture
   on a transparent background, and then that picture is put on the screen, faded by the current opacity. */
void anim_render_window(struct srv *s, struct window *w)
{
	int a, dx, dy;
	anim_eval(&w->an, s->anim_now, &a, &dx, &dy);
	if (a <= 0) return;
	int ox = w->x, oy = w->y;
	w->x += dx; w->y += dy;
	struct rect f = window_frame_phys(s, w);
	struct gpu *g = s->gpu;
	unsigned tex = 0;
	/* (not where this part of the frame draws: nothing to make off the screen; desktop review item 8) */
	if (rect_empty(rect_intersect(f, gpu_draw_area(g)))) { w->x = ox; w->y = oy; return; }
	if (a < 256 && !rect_empty(f)) tex = gpu_scratch(g, f.w, f.h);
	if (tex && gpu_target_picture(g, tex, f) == 0) {
		srv_render_window_plain(s, w);
		gpu_target_screen(g);
		struct gpu_tex_draw d = {
			.tex = tex, .dst = f, .u0 = 0, .v0 = 0, .u1 = (float)f.w / (float)g->scratch_w, .v1 = (float)f.h / (float)g->scratch_h,
			.mode = GPU_PREMUL, .alpha = (float)a / 256.0f, .rgba = 1,
		};
		gpu_draw_tex(g, &d);
	} else {
		srv_render_window_plain(s, w);                /* (too big to fade, or the GPU cannot draw off-screen: no fade) */
	}
	w->x = ox; w->y = oy;
}

void anim_render_ghosts(struct srv *s)
{
	for (int i = 0; i < ANIM_GHOSTS; i++) {
		struct ghost *g = &s->ghosts[i];
		if (!g->active || !g->tex) continue;
		int a, dx, dy;
		anim_eval(&g->an, s->anim_now, &a, &dx, &dy);
		if (a <= 0) continue;
		struct rect d = { g->r.x + dx * s->out.scale, g->r.y + dy * s->out.scale, g->r.w, g->r.h };
		struct gpu_tex_draw td = { .tex = g->tex, .dst = d, .u0 = 0, .v0 = 0, .u1 = 1, .v1 = 1,
			.mode = GPU_PREMUL, .alpha = (float)a / 256.0f, .rgba = 1 };
		gpu_draw_tex(s->gpu, &td);
	}
}
