/* anim.c: animations (milestone 7, step 6). Until 2026-12-15 every animation took about 0.2 s and had one style: a fade
   plus a small movement (decided 2026-10-17). Since the look redesign Settings picks the style for
   minimise, maximise and close (look.h "anim") and the speed:
   - Fade: that first style, unchanged (ANIM_SHIFT).
   - Scale: a window grows out of its middle when it opens and shrinks there when it closes; minimised it shrinks into its
     app's button in the pill or bar (or the pill's middle, "Minimise to: one spot"); maximise and restore stretch it from
     its old place to its new one (ANIM_MORPH).
   - Flow, like macOS's Genie: minimise pours the window into its app's button, its bottom first, and it pours back out when
     it comes back (ANIM_GENIE, drawn as thin strips of its picture); open, close, maximise and restore as in Scale, softer.
   - Off: srv_set_animation_ms(0) / anim_ms 0, everything is instant.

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

/* ---- where a picture is drawn while it animates ------------------------------------------------------------------------ */

#define STRIPS_MAX 96

/* A piece of the picture (v0..v1 of its height, 0 top, 1 bottom, all of its width) and where it is drawn (physical). */
struct strip { struct rect d; float v0, v1; };

static float clampf(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static float smoothf(float t) { t = clampf(t); return t * t * (3 - 2 * t); }
static int rnd(float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); }

/* How far along the animation is, 0 to 1, without easing. */
static float linear(const struct anim *a, uint32_t now)
{
	uint32_t el = now - a->t0;
	if ((int32_t)el < 0) el = 0;
	if (a->dur <= 0 || el >= (uint32_t)a->dur) return 1;
	return (float)el / (float)a->dur;
}

static struct rect lerp_rect(struct rect a, struct rect b, float e)
{
	return (struct rect){ rnd(a.x + (b.x - a.x) * e), rnd(a.y + (b.y - a.y) * e), rnd(a.w + (b.w - a.w) * e), rnd(a.h + (b.h - a.h) * e) };
}

/* `r` made k times as big about its middle. */
static struct rect scaled(struct rect r, float k)
{
	int w = rnd(r.w * k), h = rnd(r.h * k);
	return (struct rect){ r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, w, h };
}

/* `r` made as small as it must be to fit in `t`, keeping its shape, in the middle of `t`. */
static struct rect fitted(struct rect r, struct rect t)
{
	if (rect_empty(r) || rect_empty(t)) return t;
	float k = (float)t.w / r.w < (float)t.h / r.h ? (float)t.w / r.w : (float)t.h / r.h;
	int w = rnd(r.w * k), h = rnd(r.h * k);
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	return (struct rect){ t.x + (t.w - w) / 2, t.y + (t.h - h) / 2, w, h };
}

/* The genie: where row v (0 top, 1 bottom) of the picture is at progress p (0 the window, 1 inside the button). The bottom
   rows go first (they lead by `lag`), the sides draw in faster than the rows sink, so the window narrows into a funnel. */
#define GENIE_LAG 0.65f
static void genie_row(struct rect S, struct rect T, float p, float v, float *y, float *x0, float *x1)
{
	float t = clampf(p * (1 + GENIE_LAG) - GENIE_LAG * (1 - v));
	float ty = smoothf(t), tx = smoothf(t * 1.7f);
	float ya = S.y + v * S.h, yb = T.y + v * T.h;
	*y = ya + (yb - ya) * ty;
	float ca = S.x + S.w * 0.5f, cb = T.x + T.w * 0.5f;
	float c = ca + (cb - ca) * tx, w = S.w + (T.w - S.w) * tx;
	*x0 = c - w * 0.5f;
	*x1 = c + w * 0.5f;
}

/* Where the picture that belongs at S (physical) is drawn at `now`: the strips (one for a moved or stretched picture),
   their outline, and the opacity. `here` is the window's place now (for ANIM_MORPH with an empty `to`). 1: finished. */
static int place(const struct srv *s, const struct anim *an, struct rect S, struct rect here, uint32_t now,
	int *alpha, struct strip *st, int *n, struct rect *bbox)
{
	int dx, dy;
	int done = anim_eval(an, now, alpha, &dx, &dy);
	*n = 0;
	*bbox = (struct rect){ 0, 0, 0, 0 };
	if (rect_empty(S)) return done;
	if (an->kind == ANIM_GENIE && !rect_empty(an->to)) {
		float p = smoothf(linear(an, now));
		if (an->rev) p = 1 - p;
		struct rect T = an->to;
		int rows = S.h / (6 * s->out.scale);
		rows = rows < 16 ? 16 : rows > STRIPS_MAX ? STRIPS_MAX : rows;
		float y, a0, a1, ya, yb;
		genie_row(S, T, p, 0, &ya, &a0, &a1);
		for (int i = 0; i < rows; i++) {
			float v0 = (float)i / rows, v1 = (float)(i + 1) / rows;
			genie_row(S, T, p, v1, &yb, &a0, &a1);
			genie_row(S, T, p, (v0 + v1) * 0.5f, &y, &a0, &a1);
			int y0 = rnd(ya), y1 = rnd(yb), x0 = rnd(a0), x1 = rnd(a1);
			ya = yb;
			if (y1 <= y0 || x1 <= x0) continue;
			st[*n] = (struct strip){ { x0, y0, x1 - x0, y1 - y0 }, v0, v1 };
			*bbox = rect_empty(*bbox) ? st[*n].d : rect_union(*bbox, st[*n].d);
			(*n)++;
		}
		*alpha = rnd(256 * (1 - smoothf((p - 0.72f) / 0.28f)));     /* it fades as it reaches the button */
		return done;
	}
	struct rect d;
	if (an->kind == ANIM_MORPH) {
		float e = dx / 1000.0f;                                  /* (the eased progress: dx0 0, dx1 1000) */
		d = lerp_rect(an->from, rect_empty(an->to) ? here : an->to, e);
	} else {
		d = (struct rect){ S.x + dx * s->out.scale, S.y + dy * s->out.scale, S.w, S.h };
	}
	if (rect_empty(d)) return done;
	st[0] = (struct strip){ d, 0, 1 };
	*n = 1;
	*bbox = d;
	return done;
}

/* The place a live window animates to: where it is, or where and how big it was last asked to be (a window that is being
   maximised has not drawn itself at its new size yet). */
static struct rect live_here(const struct srv *s, const struct window *w)
{
	struct rect f = window_frame_phys(s, w);
	if (w->an.cfg && !rect_empty(f) && w->cfg_w > 0 && w->cfg_h > 0) {
		int k = s->out.scale;
		return (struct rect){ w->x * k, w->y * k, w->cfg_w * k, w->cfg_h * k };
	}
	return f;
}

/* Where a minimised window goes (physical): its app's button, or the middle of the pill or bar ("one spot", or the shell
   has not said where the button is). */
static struct rect min_target(const struct srv *s, const struct window *w)
{
	int k = s->out.scale;
	if (!s->look.min_shared && !rect_empty(w->icon)) return (struct rect){ w->icon.x * k, w->icon.y * k, w->icon.w * k, w->icon.h * k };
	int lw = s->out.width / k, lh = s->out.height / k;
	int bottom = s->work.y + s->work.h;
	int cy = bottom < lh ? (bottom + lh) / 2 : lh - 28;
	return (struct rect){ (lw / 2 - 20) * k, (cy - 20) * k, 40 * k, 40 * k };
}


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

void srv_set_animation_ms(struct srv *s, int ms) { s->anim_ms = ms < 0 ? 0 : ms; s->anim_fixed = 1; }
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

/* ---- starting ------------------------------------------------------------------------------ */

static int style(const struct srv *s) { return s->look.anim; }

/* The live window starts the animation `an` (its start time and length are filled in here). */
static void start_live_an(struct window *w, struct anim an)
{
	struct srv *s = w->srv;
	if (w->an.active) srv_damage_phys(s, shadow_rect(s, w->an_shown));
	an.active = 1;
	an.t0 = seat_now();
	an.dur = s->anim_ms;
	w->an = an;
	struct strip st[STRIPS_MAX];
	int a, n;
	place(s, &w->an, window_frame_phys(s, w), live_here(s, w), an.t0, &a, st, &n, &w->an_shown);
	srv_damage_phys(s, shadow_rect(s, w->an_shown));
}

/* Fading in and rising a little (the Fade style). */
static void start_live(struct window *w)
{
	start_live_an(w, (struct anim){ .a0 = 0, .a1 = 256, .dy0 = ANIM_RISE, .dy1 = 0 });
}

/* Stretched from `from` to where it belongs, `a0` to fully seen. */
static void start_morph(struct window *w, struct rect from, int a0, int cfg)
{
	start_live_an(w, (struct anim){ .kind = ANIM_MORPH, .from = from, .a0 = a0, .a1 = 256, .dx0 = 0, .dx1 = 1000, .cfg = cfg });
}

void anim_window_in(struct window *w)
{
	struct srv *s = w->srv;
	if (!s->anim_ms || !w->mapped || w->minimized || !w->surf || !surface_has_picture(w->surf)) return;
	if (style(s) == LOOK_ANIM_FADE) { start_live(w); return; }
	struct rect f = window_frame_phys(s, w);
	start_morph(w, scaled(f, style(s) == LOOK_ANIM_FLOW ? 0.86f : 0.9f), 0, 0);
}

void anim_window_restore(struct window *w)
{
	struct srv *s = w->srv;
	if (!s->anim_ms || !w->mapped || w->minimized || !w->surf || !surface_has_picture(w->surf)) return;
	struct rect f = window_frame_phys(s, w);
	if (style(s) == LOOK_ANIM_FADE || rect_empty(f)) { start_live(w); return; }
	struct rect t = min_target(s, w);
	if (style(s) == LOOK_ANIM_FLOW) start_live_an(w, (struct anim){ .kind = ANIM_GENIE, .to = t, .rev = 1, .a0 = 256, .a1 = 256 });
	else start_morph(w, fitted(f, t), 0, 0);
}

/* A snapshot of the topmost window `w` as it looks now, animated by `an` (start, length and the picture's place are filled
   in here; ANIM_MORPH's `from` too when it is empty). */
static void ghost_add_an(struct window *w, struct anim an)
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
	if (an.kind != ANIM_SHIFT) gpu_texture_smooth(tex);
	if (an.kind == ANIM_MORPH && rect_empty(an.from)) an.from = f;
	an.active = 1;
	an.t0 = seat_now();
	an.dur = s->anim_ms;
	g->tex = tex;
	g->r = f;
	g->an = an;
	struct strip st[STRIPS_MAX];
	int a, n;
	place(s, &g->an, f, f, an.t0, &a, st, &n, &g->shown);
	if (rect_empty(g->shown)) g->shown = f;
	g->active = 1;
	g->shadow = window_shadow(w);
	g->radius = window_corner_phys(s, w);
	srv_damage_phys(s, shadow_rect(s, f));
	srv_damage_phys(s, shadow_rect(s, g->shown));
}

/* The Fade style's snapshot: fading out from `a0`, moved from (dx0, dy0) to (dx0, dy1). */
static void ghost_add(struct window *w, int a0, int dx0, int dy0, int dy1, int ease_in)
{
	ghost_add_an(w, (struct anim){ .a0 = a0, .a1 = 0, .dx0 = dx0, .dx1 = dx0, .dy0 = dy0, .dy1 = dy1, .ease_in = ease_in });
}

/* The animation a window has now is stopped; returns the opacity and offset it had, and where it was drawn. */
static void stop_live(struct window *w, int *alpha, int *dx, int *dy, struct rect *shown)
{
	*alpha = 256; *dx = *dy = 0;
	*shown = (struct rect){ 0, 0, 0, 0 };
	if (!w->an.active) return;
	anim_eval(&w->an, seat_now(), alpha, dx, dy);
	if (w->an.kind != ANIM_SHIFT) *dx = *dy = 0;
	if (w->an.kind == ANIM_GENIE) *alpha = 256;
	*shown = w->an_shown;
	srv_damage_phys(w->srv, shadow_rect(w->srv, w->an_shown));
	w->an.active = 0;
	w->an_shown = (struct rect){ 0, 0, 0, 0 };
}

void anim_window_out(struct window *w)
{
	struct srv *s = w->srv;
	int a, dx, dy;
	struct rect was;
	stop_live(w, &a, &dx, &dy, &was);
	if (!s->anim_ms || a <= 0 || !w->mapped || w->minimized || !topmost_visible(s, w)) return;
	if (style(s) == LOOK_ANIM_FADE) { ghost_add(w, a, dx, dy, dy + ANIM_RISE, 1); return; }
	struct rect f = window_frame_phys(s, w);
	ghost_add_an(w, (struct anim){ .kind = ANIM_MORPH, .to = scaled(f, style(s) == LOOK_ANIM_FLOW ? 0.86f : 0.9f),
		.a0 = a, .a1 = 0, .dx0 = 0, .dx1 = 1000, .ease_in = 1 });
}

void anim_window_minimise(struct window *w)
{
	struct srv *s = w->srv;
	if (style(s) == LOOK_ANIM_FADE) { anim_window_out(w); return; }
	int a, dx, dy;
	struct rect was;
	stop_live(w, &a, &dx, &dy, &was);
	if (!s->anim_ms || a <= 0 || !w->mapped || w->minimized || !topmost_visible(s, w)) return;
	struct rect t = min_target(s, w);
	if (style(s) == LOOK_ANIM_FLOW) { ghost_add_an(w, (struct anim){ .kind = ANIM_GENIE, .to = t, .a0 = 256, .a1 = 256 }); return; }
	struct rect f = window_frame_phys(s, w);
	ghost_add_an(w, (struct anim){ .kind = ANIM_MORPH, .to = fitted(f, t), .a0 = a, .a1 = 0, .dx0 = 0, .dx1 = 1000, .ease_in = 1 });
}

void anim_window_change(struct window *w)
{
	struct srv *s = w->srv;
	if (!s->anim_ms || !w->mapped || w->minimized || !w->surf || !surface_has_picture(w->surf)) return;
	int a, dx, dy;
	struct rect was;
	stop_live(w, &a, &dx, &dy, &was);
	if (style(s) == LOOK_ANIM_FADE) {
		if (a > 0 && topmost_visible(s, w)) ghost_add(w, a, dx, dy, dy, 0);    /* the old look stays in place and fades out */
		start_live(w);                                                            /* the new look fades in */
		return;
	}
	/* Scale and Flow: the window stretches from where it is drawn now to its new place and size. */
	struct rect from = rect_empty(was) ? window_frame_phys(s, w) : was;
	start_morph(w, from, a > 0 ? a : 256, 1);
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
	struct strip st[STRIPS_MAX];
	int n;
	wl_list_for_each(w, &s->windows, link) {
		if (!w->an.active) continue;
		int a;
		struct rect shown;
		int done = place(s, &w->an, window_frame_phys(s, w), live_here(s, w), now, &a, st, &n, &shown);
		srv_damage_phys(s, shadow_rect(s, w->an_shown));
		if (done) {
			w->an.active = 0;
			w->an_shown = (struct rect){ 0, 0, 0, 0 };
			srv_damage_window(s, w);                  /* the last picture is the plain one */
			continue;
		}
		fading = 1;
		w->an_shown = shown;
		srv_damage_phys(s, shadow_rect(s, w->an_shown));
	}
	if (!fading && s->gpu && s->gpu->scratch) gpu_scratch_free(s->gpu);   /* no window fades now: its picture is not needed */
	for (int i = 0; i < ANIM_GHOSTS; i++) {
		struct ghost *g = &s->ghosts[i];
		if (!g->active) continue;
		int a;
		struct rect shown;
		int done = place(s, &g->an, g->r, g->r, now, &a, st, &n, &shown);
		srv_damage_phys(s, shadow_rect(s, g->shown));
		if (done) { ghost_free(g); continue; }
		g->shown = shown;
		srv_damage_phys(s, shadow_rect(s, g->shown));
	}
	srv_covered_tick(s);                              /* (after the animations: a window that has just stopped moving counts) */
}

/* ---- the flash that shows a screenshot was taken ----------------- */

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

/* Draws the strips of the picture `tex` (its useful part is umax x vmax of it, 0..1) faded by `a` (0..256). */
static void draw_strips(struct gpu *g, unsigned tex, float umax, float vmax, const struct strip *st, int n, int a)
{
	for (int i = 0; i < n; i++) {
		struct gpu_tex_draw d = { .tex = tex, .dst = st[i].d, .u0 = 0, .v0 = st[i].v0 * vmax, .u1 = umax, .v1 = st[i].v1 * vmax,
			.mode = GPU_PREMUL, .alpha = (float)a / 256.0f, .rgba = 1 };
		gpu_draw_tex(g, &d);
	}
}

/* The shadow fades with its window; poured into its button (Flow) the window has no box to throw one: it goes at once. */
static float shadow_alpha(const struct anim *an, uint32_t now, int a)
{
	if (an->kind != ANIM_GENIE) return (float)a / 256.0f;
	float p = smoothf(linear(an, now));
	return 1 - clampf((an->rev ? 1 - p : p) * 8);
}

/* The window is drawn where the animation puts it: off-screen into the scratch picture, as one picture on a transparent
   background, and then that picture is put on the screen, faded by the current opacity (Fade: moved by whole logical
   pixels; Scale and Flow: stretched, or poured in strips). */
void anim_render_window(struct srv *s, struct window *w)
{
	struct gpu *g = s->gpu;
	if (w->an.kind != ANIM_SHIFT) {
		struct strip st[STRIPS_MAX];
		int a, n;
		struct rect bb, f = window_frame_phys(s, w);
		place(s, &w->an, f, live_here(s, w), s->anim_now, &a, st, &n, &bb);
		if (a <= 0 || !n || rect_empty(rect_intersect(shadow_rect(s, bb), gpu_draw_area(g)))) return;
		wm_render_shadow(s, w, bb, shadow_alpha(&w->an, s->anim_now, a));
		if (rect_empty(rect_intersect(bb, gpu_draw_area(g)))) return;
		unsigned tex = gpu_scratch(g, f.w, f.h);
		if (tex && gpu_target_picture(g, tex, f) == 0) {
			srv_render_window_plain(s, w);
			gpu_target_screen(g);
			gpu_texture_smooth(tex);
			draw_strips(g, tex, (float)f.w / (float)g->scratch_w, (float)f.h / (float)g->scratch_h, st, n, a);
		} else {
			srv_render_window_plain(s, w);            /* (the GPU cannot draw off-screen: at its place, at once) */
		}
		return;
	}
	int a, dx, dy;
	anim_eval(&w->an, s->anim_now, &a, &dx, &dy);
	if (a <= 0) return;
	int ox = w->x, oy = w->y;
	w->x += dx; w->y += dy;
	struct rect f = window_frame_phys(s, w);
	unsigned tex = 0;
	/* (not where this part of the frame draws: nothing to make off the screen; desktop review item 8) */
	wm_render_shadow(s, w, f, (float)a / 256.0f);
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
	struct strip st[STRIPS_MAX];
	for (int i = 0; i < ANIM_GHOSTS; i++) {
		struct ghost *g = &s->ghosts[i];
		if (!g->active || !g->tex) continue;
		int a, n;
		struct rect bb;
		place(s, &g->an, g->r, g->r, s->anim_now, &a, st, &n, &bb);
		if (a <= 0 || !n) continue;
		if (g->shadow > 0) gpu_shadow(s->gpu, bb, LOOK_SHADOW_DROP * s->out.scale, g->radius, LOOK_SHADOW * s->out.scale, g->shadow * shadow_alpha(&g->an, s->anim_now, a));
		draw_strips(s->gpu, g->tex, 1, 1, st, n, a);
	}
}
