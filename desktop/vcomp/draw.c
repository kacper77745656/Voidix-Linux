/* Software drawing for the compositor. See draw.h. */
#include "draw.h"
#include "font.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void draw_fill(struct canvas *c, struct rect r, uint32_t rgb)
{
	r = rect_clip(r, c->w, c->h);
	for (int y = r.y; y < r.y + r.h; y++) {
		uint32_t *row = c->pix + (size_t)y * c->w + r.x;
		for (int x = 0; x < r.w; x++) row[x] = rgb;
	}
}

/* ---- rounded rectangles, rings and lines ---- */

/* How much of the pixel (ii, jj) of a corner box is inside the corner's circle (0 to 255).
   ii and jj count from the outer corner of the box; the circle's centre is at (R, R). */
static unsigned corner_alpha(int ii, int jj, int R)
{
	float dx = R - (ii + 0.5f), dy = R - (jj + 0.5f);
	float cov = R - sqrtf(dx * dx + dy * dy) + 0.5f;
	return cov <= 0 ? 0 : cov >= 1 ? 255 : (unsigned)(cov * 255 + 0.5f);
}

unsigned draw_corner_alpha(int ii, int jj, int R) { return corner_alpha(ii, jj, R); }

static inline void put(struct canvas *c, struct rect k, int x, int y, uint32_t rgb, unsigned a)
{
	if (x < k.x || y < k.y || x >= k.x + k.w || y >= k.y + k.h) return;
	uint32_t *p = c->pix + (size_t)y * c->w + x;
	*p = draw_mix(*p, rgb, a);
}

static void span(struct canvas *c, struct rect k, int y, int x0, int x1, uint32_t rgb)   /* [x0, x1) solid */
{
	if (y < k.y || y >= k.y + k.h) return;
	if (x0 < k.x) x0 = k.x;
	if (x1 > k.x + k.w) x1 = k.x + k.w;
	uint32_t *row = c->pix + (size_t)y * c->w;
	for (int x = x0; x < x1; x++) row[x] = rgb;
}

void draw_fill_rrect(struct canvas *c, struct rect r, uint32_t rgb, int tl, int tr, int br, int bl, struct rect clip)
{
	clip = rect_clip(clip, c->w, c->h);
	for (int y = r.y; y < r.y + r.h; y++) {
		if (y < clip.y || y >= clip.y + clip.h) continue;
		int jt = y - r.y, jb = r.y + r.h - 1 - y;
		int lr = jt < tl ? tl : jb < bl ? bl : 0, lj = jt < tl ? jt : jb;
		int rr = jt < tr ? tr : jb < br ? br : 0, rj = jt < tr ? jt : jb;
		span(c, clip, y, r.x + lr, r.x + r.w - rr, rgb);
		for (int i = 0; i < lr; i++) put(c, clip, r.x + i, y, rgb, corner_alpha(i, lj, lr));
		for (int i = 0; i < rr; i++) put(c, clip, r.x + r.w - 1 - i, y, rgb, corner_alpha(i, rj, rr));
	}
}

void draw_ring(struct canvas *c, struct rect r, int border, int radius, uint32_t rgb, struct rect clip)
{
	clip = rect_clip(clip, c->w, c->h);
	for (int y = r.y; y < r.y + r.h; y++) {
		if (y < clip.y || y >= clip.y + clip.h) continue;
		int jt = y - r.y, jb = r.y + r.h - 1 - y;
		int band = jt < radius || jb < radius, j = jt < radius ? jt : jb;
		int edge = jt < border || jb < border;
		if (band) {
			for (int i = 0; i < radius; i++) {
				unsigned a = corner_alpha(i, j, radius);
				put(c, clip, r.x + i, y, rgb, a);
				put(c, clip, r.x + r.w - 1 - i, y, rgb, a);
			}
			if (edge) span(c, clip, y, r.x + radius, r.x + r.w - radius, rgb);
		} else if (edge) {
			span(c, clip, y, r.x, r.x + r.w, rgb);
		} else {
			span(c, clip, y, r.x, r.x + border, rgb);
			span(c, clip, y, r.x + r.w - border, r.x + r.w, rgb);
		}
	}
}

void draw_line_aa(struct canvas *c, float x0, float y0, float x1, float y1, float thick, uint32_t rgb, struct rect clip)
{
	clip = rect_clip(clip, c->w, c->h);
	float h = thick / 2 + 0.5f;
	int ax = (int)floorf((x0 < x1 ? x0 : x1) - h), bx = (int)ceilf((x0 > x1 ? x0 : x1) + h);
	int ay = (int)floorf((y0 < y1 ? y0 : y1) - h), by = (int)ceilf((y0 > y1 ? y0 : y1) + h);
	float ex = x1 - x0, ey = y1 - y0, len2 = ex * ex + ey * ey;
	for (int y = ay; y < by; y++)
		for (int x = ax; x < bx; x++) {
			float px = x + 0.5f - x0, py = y + 0.5f - y0;
			float t = len2 > 0 ? (px * ex + py * ey) / len2 : 0;
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			float dx = px - t * ex, dy = py - t * ey;
			float cov = h - sqrtf(dx * dx + dy * dy);
			if (cov <= 0) continue;
			put(c, clip, x, y, rgb, cov >= 1 ? 255 : (unsigned)(cov * 255 + 0.5f));
		}
}

/* ---- background: CSS "linear-gradient(160deg, #0b1220 0%, #05070c 55%, #000000 100%)" ---- */

#define LUT 4096
static uint32_t bg_lut[LUT];
static int bg_ready, bg_w, bg_h;
static float bg_dx, bg_dy, bg_len;

static void bg_init(int w, int h)
{
	static const struct { float at; int r, g, b; } stop[3] = {
		{ 0.00f, 0x0b, 0x12, 0x20 }, { 0.55f, 0x05, 0x07, 0x0c }, { 1.00f, 0x00, 0x00, 0x00 } };
	for (int i = 0; i < LUT; i++) {
		float t = (float)i / (LUT - 1);
		int s = t < stop[1].at ? 0 : 1;
		float f = (t - stop[s].at) / (stop[s + 1].at - stop[s].at);
		int r = (int)(stop[s].r + (stop[s + 1].r - stop[s].r) * f + 0.5f);
		int g = (int)(stop[s].g + (stop[s + 1].g - stop[s].g) * f + 0.5f);
		int b = (int)(stop[s].b + (stop[s + 1].b - stop[s].b) * f + 0.5f);
		bg_lut[i] = RGB(r, g, b);
	}
	const float a = 160.0f * 3.14159265f / 180.0f;
	bg_dx = sinf(a);
	bg_dy = -cosf(a);
	bg_len = fabsf(w * bg_dx) + fabsf(h * bg_dy);
	bg_w = w; bg_h = h;
	bg_ready = 1;
}

/* The slant is worked out once, for the whole screen, and kept (the same
   as a wallpaper picture will be later): painting is then a plain copy. */
static uint32_t *bg_pix;

static void bg_build(int w, int h)
{
	bg_init(w, h);
	free(bg_pix);
	bg_pix = malloc((size_t)w * h * 4);
	for (int y = 0; y < h; y++) {
		uint32_t *row = bg_pix + (size_t)y * w;
		for (int x = 0; x < w; x++) {
			float t = ((x + 0.5f - w / 2.0f) * bg_dx + (y + 0.5f - h / 2.0f) * bg_dy) / bg_len + 0.5f;
			if (t < 0) t = 0;
			if (t > 1) t = 1;
			row[x] = bg_lut[(int)(t * (LUT - 1) + 0.5f)];
		}
	}
}

void draw_background(struct canvas *c, struct rect r)
{
	if (!bg_ready || !bg_pix || bg_w != c->w || bg_h != c->h) bg_build(c->w, c->h);
	r = rect_clip(r, c->w, c->h);
	for (int y = r.y; y < r.y + r.h; y++)
		memcpy(c->pix + (size_t)y * c->w + r.x, bg_pix + (size_t)y * c->w + r.x, (size_t)r.w * 4);
}

/* The same slant, sampled coarsely for a screen of full_w x full_h: c is a small picture whose pixel centres stand for points
   spread evenly over the screen. The GPU stretches it smoothly over the screen, which gives the same slow slant without a
   picture the size of the screen (21 MB in GPU memory at 2880 x 1800, and as much again here; maintainer, 2026-11-15: "is there
   anything we can lower any more?"). Nothing is kept. */
void draw_background_small(struct canvas *c, int full_w, int full_h)
{
	bg_init(full_w, full_h);
	for (int y = 0; y < c->h; y++) {
		uint32_t *row = c->pix + (size_t)y * c->w;
		float fy = (y + 0.5f) * full_h / c->h;
		for (int x = 0; x < c->w; x++) {
			float fx = (x + 0.5f) * full_w / c->w;
			float t = ((fx - full_w / 2.0f) * bg_dx + (fy - full_h / 2.0f) * bg_dy) / bg_len + 0.5f;
			if (t < 0) t = 0;
			if (t > 1) t = 1;
			row[x] = bg_lut[(int)(t * (LUT - 1) + 0.5f)];
		}
	}
}

void draw_sprite(struct canvas *c, const struct sprite *s, int x, int y, struct rect clip)
{
	clip = rect_clip(clip, c->w, c->h);
	int x0 = x - s->hot_x, y0 = y - s->hot_y;
	int ax = x0 > clip.x ? x0 : clip.x, ay = y0 > clip.y ? y0 : clip.y;
	int bx = x0 + s->w < clip.x + clip.w ? x0 + s->w : clip.x + clip.w;
	int by = y0 + s->h < clip.y + clip.h ? y0 + s->h : clip.y + clip.h;
	for (int py = ay; py < by; py++) {
		const uint32_t *src = s->argb + (size_t)(py - y0) * s->w - x0;
		uint32_t *dst = c->pix + (size_t)py * c->w;
		for (int px = ax; px < bx; px++) {
			uint32_t p = src[px], a = p >> 24;
			if (!a) continue;
			if (a == 255) { dst[px] = p & 0xffffff; continue; }
			uint32_t d = dst[px], out = 0;
			for (int sh = 0; sh <= 16; sh += 8) {
				uint32_t sc = (p >> sh) & 255, dc = (d >> sh) & 255;
				out |= ((sc * a + dc * (255 - a) + 127) / 255) << sh;
			}
			dst[px] = out;
		}
	}
}

/* ---- Spleen text ---- */

const uint16_t *font_glyph(uint32_t cp)
{
	unsigned lo = 0, hi = font_count;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (font_codepoints[mid] == cp) return font_bitmaps[mid];
		if (font_codepoints[mid] < cp) lo = mid + 1; else hi = mid;
	}
	return cp == '?' ? font_bitmaps[0] : font_glyph('?');
}

int draw_text16(struct canvas *c, int x, int y, const char *t, uint32_t fg, uint32_t bg)
{
	int x0 = x;
	for (const unsigned char *p = (const unsigned char *)t; *p; p++, x += FONT_W) {
		/* Debug text is ASCII; anything else shows as '?'. */
		const uint16_t *g = font_glyph(*p < 0x80 ? *p : '?');
		if (x < 0 || y < 0 || x + FONT_W > c->w || y + FONT_H > c->h) continue;
		for (int r = 0; r < FONT_H; r++) {
			uint32_t *row = c->pix + (size_t)(y + r) * c->w + x;
			for (int i = 0; i < FONT_W; i++) row[i] = (g[r] & (0x8000u >> i)) ? fg : bg;
		}
	}
	return x - x0;
}

/* ---- the pointer shapes ---- */

/* Shapes in logical pixels. The arrow's tip is at (0,0); the resize shapes are centred on (0,0). */
static const float arrow[][2] = { { 0, 0 }, { 0, 16.5f }, { 3.9f, 12.9f }, { 6.6f, 19.3f },
                                  { 9.1f, 18.2f }, { 6.4f, 12.0f }, { 11.6f, 12.0f } };
/* A double-headed arrow pointing left and right. */
static const float dbl[][2] = { { -9, 0 }, { -3.5f, -5.5f }, { -3.5f, -2 }, { 3.5f, -2 }, { 3.5f, -5.5f },
                                { 9, 0 }, { 3.5f, 5.5f }, { 3.5f, 2 }, { -3.5f, 2 }, { -3.5f, 5.5f } };
#define OUTLINE 1.0f

struct shape { float (*p)[2]; int n; };

static int inside(const struct shape *sh, float x, float y)
{
	int in = 0;
	for (int i = 0, j = sh->n - 1; i < sh->n; j = i++)
		if ((sh->p[i][1] > y) != (sh->p[j][1] > y) &&
		    x < (sh->p[j][0] - sh->p[i][0]) * (y - sh->p[i][1]) / (sh->p[j][1] - sh->p[i][1]) + sh->p[i][0])
			in = !in;
	return in;
}

static float edge_dist(const struct shape *sh, float x, float y)
{
	float best = 1e9f;
	for (int i = 0, j = sh->n - 1; i < sh->n; j = i++) {
		float ex = sh->p[i][0] - sh->p[j][0], ey = sh->p[i][1] - sh->p[j][1];
		float t = ((x - sh->p[j][0]) * ex + (y - sh->p[j][1]) * ey) / (ex * ex + ey * ey);
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		float dx = x - (sh->p[j][0] + t * ex), dy = y - (sh->p[j][1] + t * ey);
		float d = sqrtf(dx * dx + dy * dy);
		if (d < best) best = d;
	}
	return best;
}

/* White shape with a near-black outline, drawn at `scale` times its logical size; the hot spot is the shape's (0,0). */
static void sprite_shape(struct sprite *s, int scale, const struct shape *sh)
{
	float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
	for (int i = 0; i < sh->n; i++) {
		if (sh->p[i][0] < minx) minx = sh->p[i][0];
		if (sh->p[i][0] > maxx) maxx = sh->p[i][0];
		if (sh->p[i][1] < miny) miny = sh->p[i][1];
		if (sh->p[i][1] > maxy) maxy = sh->p[i][1];
	}
	int pad = (int)ceilf(OUTLINE * scale) + 1;
	s->w = (int)ceilf((maxx - minx) * scale) + 2 * pad;
	s->h = (int)ceilf((maxy - miny) * scale) + 2 * pad;
	s->hot_x = pad + (int)lroundf(-minx * scale);
	s->hot_y = pad + (int)lroundf(-miny * scale);
	s->argb = calloc((size_t)s->w * s->h, 4);
	if (!s->argb) { s->w = s->h = 0; return; }
	for (int y = 0; y < s->h; y++)
		for (int x = 0; x < s->w; x++) {
			int fill = 0, line = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					float fx = (x - s->hot_x + (sx + 0.5f) / 4) / scale, fy = (y - s->hot_y + (sy + 0.5f) / 4) / scale;
					if (inside(sh, fx, fy)) fill++;
					else if (edge_dist(sh, fx, fy) <= OUTLINE) line++;
				}
			int n = fill + line;
			if (!n) continue;
			uint32_t v = (255 * fill + 16 * line) / n;
			uint32_t a = (n * 255 + 8) / 16;
			s->argb[(size_t)y * s->w + x] = a << 24 | v << 16 | v << 8 | v;
		}
}

void sprite_cursor(struct sprite *s, int scale, int kind)
{
	float pts[10][2];
	struct shape sh = { pts, 0 };
	if (kind == CUR_ARROW) {
		sh.n = 7;
		memcpy(pts, arrow, sizeof arrow);
	} else {
		sh.n = 10;
		for (int i = 0; i < 10; i++) {
			float x = dbl[i][0], y = dbl[i][1];
			float rx = x, ry = y, k = 0.70710678f;
			if (kind == CUR_NS) { rx = y; ry = x; }
			else if (kind == CUR_NWSE) { rx = k * (x - y); ry = k * (x + y); }      /* turned 45 degrees: top left to bottom right */
			else if (kind == CUR_NESW) { rx = k * (x + y); ry = k * (y - x); }      /* turned back 45 degrees: top right to bottom left */
			pts[i][0] = rx; pts[i][1] = ry;
		}
	}
	sprite_shape(s, scale, &sh);
}

void sprite_arrow(struct sprite *s, int scale) { sprite_cursor(s, scale, CUR_ARROW); }

void sprite_free(struct sprite *s)
{
	free(s->argb);
	memset(s, 0, sizeof *s);
}

/* ---- the abstract wallpapers (2026-11-22) ----------------------------------------------------------------------------- */

struct wp_theme {
	float top[3], bottom[3];           /* the dark base, from the top of the screen to the bottom */
	float glow[3][3];                  /* the colours of the blurred shapes */
	float wave[3][3];                  /* the colours of the three waves, back to front */
};

static const struct wp_theme wp_themes[] = {
	/* blue */
	{ { 7, 11, 20 }, { 13, 22, 40 }, { { 43, 95, 179 }, { 63, 122, 214 }, { 27, 58, 112 } },
	  { { 24, 48, 92 }, { 35, 70, 132 }, { 54, 104, 186 } } },
	/* purple */
	{ { 12, 8, 20 }, { 23, 15, 38 }, { { 107, 63, 184 }, { 154, 85, 214 }, { 58, 34, 112 } },
	  { { 50, 30, 92 }, { 76, 44, 134 }, { 112, 66, 186 } } },
	/* teal */
	{ { 6, 17, 16 }, { 10, 29, 28 }, { { 31, 143, 134 }, { 47, 179, 165 }, { 19, 90, 85 } },
	  { { 16, 64, 62 }, { 24, 94, 90 }, { 38, 138, 130 } } },
	/* amber */
	{ { 18, 11, 5 }, { 31, 20, 8 }, { { 184, 107, 31 }, { 214, 145, 58 }, { 110, 62, 18 } },
	  { { 78, 44, 14 }, { 116, 66, 20 }, { 168, 98, 32 } } },
};

static float wp_smooth(float e0, float e1, float x)
{
	float t = (x - e0) / (e1 - e0);
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	return t * t * (3 - 2 * t);
}

/* A small hash of the pixel: a little noise against bands in the dark gradients (8 bits are too few for them). */
static float wp_noise(int x, int y)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return (float)((h >> 16) & 255) / 255.0f - 0.5f;
}

static void wp_abstract(struct canvas *c, const struct wp_theme *t, int full_w, int full_h)
{
	float aspect = (float)full_w / (float)full_h;
	/* the blurred shapes: centre (u, v in screen widths and heights), radius (screen heights), strength */
	static const struct { float u, v, r, s; int col; } glows[] = {
		{ 0.82f, 0.18f, 0.42f, 0.55f, 0 }, { 0.18f, 0.30f, 0.30f, 0.30f, 2 }, { 0.62f, 0.55f, 0.24f, 0.35f, 1 },
		{ 0.08f, 0.85f, 0.35f, 0.25f, 0 },
	};
	/* the waves: middle height, two swings (amplitude, waves across the screen, phase), how much lighter below the edge */
	static const struct { float v, a1, f1, p1, a2, f2, p2, s; } waves[] = {
		{ 0.58f, 0.060f, 0.9f, 0.6f, 0.025f, 2.3f, 1.9f, 0.30f },
		{ 0.70f, 0.050f, 1.2f, 2.4f, 0.020f, 2.9f, 0.4f, 0.32f },
		{ 0.82f, 0.040f, 0.7f, 4.1f, 0.018f, 3.4f, 2.8f, 0.36f },
	};
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		for (int x = 0; x < c->w; x++) {
			float u = (x + 0.5f) / (float)c->w;
			float col[3];
			for (int k = 0; k < 3; k++) col[k] = t->top[k] + (t->bottom[k] - t->top[k]) * v;
			for (size_t g = 0; g < sizeof glows / sizeof glows[0]; g++) {
				float dx = (u - glows[g].u) * aspect, dy = v - glows[g].v;
				float f = expf(-(dx * dx + dy * dy) / (glows[g].r * glows[g].r)) * glows[g].s * 0.35f;
				for (int k = 0; k < 3; k++) col[k] += t->glow[glows[g].col][k] * f;
			}
			for (size_t w = 0; w < sizeof waves / sizeof waves[0]; w++) {
				float th = 6.2831853f * u * aspect;
				float edge = waves[w].v + waves[w].a1 * sinf(th * waves[w].f1 / aspect + waves[w].p1) + waves[w].a2 * sinf(th * waves[w].f2 / aspect + waves[w].p2);
				float d = v - edge;
				float below = wp_smooth(-0.004f, 0.004f, d) * (1.0f - wp_smooth(0.0f, 0.45f, d) * 0.6f);   /* the body, fading downwards */
				float rim = expf(-(d * d) / (0.006f * 0.006f)) * 0.45f;                                        /* a soft light along the edge */
				float a = below * waves[w].s;
				for (int k = 0; k < 3; k++) col[k] = col[k] * (1 - a) + t->wave[w][k] * a + t->wave[w][k] * rim * 0.6f;
			}
			float n = wp_noise(x, y);
			int r = (int)(col[0] + n + 0.5f), gg = (int)(col[1] + n + 0.5f), b = (int)(col[2] + n + 0.5f);
			r = r < 0 ? 0 : r > 255 ? 255 : r; gg = gg < 0 ? 0 : gg > 255 ? 255 : gg; b = b < 0 ? 0 : b > 255 ? 255 : b;
			row[x] = RGB(r, gg, b);
		}
	}
}



uint32_t *draw_fill_picture(const uint32_t *pix, int pw, int ph, int sw, int sh, int *ow, int *oh)
{
	if (pw < 1 || ph < 1 || sw < 1 || sh < 1) return NULL;
	/* the largest part with the screen's shape, from the middle */
	int cw = pw, ch = (int)((long long)pw * sh / sw);
	if (ch > ph) { ch = ph; cw = (int)((long long)ph * sw / sh); }
	if (cw < 1) cw = 1;
	if (ch < 1) ch = 1;
	int cx = (pw - cw) / 2, cy = (ph - ch) / 2;
	int w = cw > sw ? sw : cw, h = ch > sh ? sh : ch;
	if (w * ch != h * cw) {                            /* keep the shape exact when it is made smaller */
		if ((long long)w * ch > (long long)h * cw) w = (int)((long long)h * cw / ch); else h = (int)((long long)w * ch / cw);
		if (w < 1) w = 1;
		if (h < 1) h = 1;
	}
	uint32_t *out = malloc((size_t)w * h * 4);
	if (!out) return NULL;
	for (int y = 0; y < h; y++) {
		int y0 = cy + (int)((long long)y * ch / h), y1 = cy + (int)((long long)(y + 1) * ch / h);
		if (y1 <= y0) y1 = y0 + 1;
		for (int x = 0; x < w; x++) {
			int x0 = cx + (int)((long long)x * cw / w), x1 = cx + (int)((long long)(x + 1) * cw / w);
			if (x1 <= x0) x1 = x0 + 1;
			unsigned long r = 0, g = 0, b = 0, n = 0;
			for (int yy = y0; yy < y1; yy++) {
				const uint32_t *s = pix + (size_t)yy * pw;
				for (int xx = x0; xx < x1; xx++) { uint32_t p = s[xx]; r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; n++; }
			}
			out[(size_t)y * w + x] = RGB((uint32_t)((r + n / 2) / n), (uint32_t)((g + n / 2) / n), (uint32_t)((b + n / 2) / n));
		}
	}
	*ow = w; *oh = h;
	return out;
}

/* ---- the dark minimal wallpapers (maintainer, 2026-11-22: "dark themed and minimalistic", from his examples: soft dunes, smoky
   lines, blurred glows, a night sky over mountains, organic shapes, layered hills). Our own drawings, worked out per pixel:
   u, v from 0 to 1 across and down, X = u times the screen's width over its height (so shapes are not stretched). ---------- */

static float wp_hash(int x, int y, int s)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)s * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	h ^= h >> 16;
	return (float)(h & 0xffffff) / 16777216.0f;
}

/* Smooth value noise (0..1) and a sum of octaves of it. */
static float wp_vnoise(float x, float y, int s)
{
	int ix = (int)floorf(x), iy = (int)floorf(y);
	float fx = x - (float)ix, fy = y - (float)iy;
	fx = fx * fx * (3 - 2 * fx); fy = fy * fy * (3 - 2 * fy);
	float a = wp_hash(ix, iy, s), b = wp_hash(ix + 1, iy, s), c = wp_hash(ix, iy + 1, s), d = wp_hash(ix + 1, iy + 1, s);
	return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

static float wp_fbm(float x, float y, int oct, int s)
{
	float v = 0, amp = 0.5f, tot = 0;
	for (int i = 0; i < oct; i++) { v += amp * wp_vnoise(x, y, s + i * 17); tot += amp; x *= 2.03f; y *= 2.03f; amp *= 0.5f; }
	return v / tot;
}

static void wp_mix(float *c, const float *to, float a)
{
	for (int k = 0; k < 3; k++) c[k] += (to[k] - c[k]) * a;
}

static void wp_lerp3(float *out, const float *a, const float *b, float t)
{
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	for (int k = 0; k < 3; k++) out[k] = a[k] + (b[k] - a[k]) * t;
}

static uint32_t wp_pack(const float *c, int x, int y)
{
	float n = wp_noise(x, y);
	int r = (int)(c[0] + n + 0.5f), g = (int)(c[1] + n + 0.5f), b = (int)(c[2] + n + 0.5f);
	r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
	return RGB(r, g, b);
}

/* Layered dunes: smooth hills one behind the other, each a little darker towards the front, a faint light along each crest. */
struct wp_dunes { float sky_top[3], sky_low[3], near[3], far[3], rim[3]; float top, rim_s; };

static float wp_crest(int k, float X)
{
	static const float f1[] = { 1.1f, 0.8f, 1.4f, 0.9f, 1.2f, 0.7f }, f2[] = { 2.6f, 3.1f, 2.2f, 2.9f, 3.4f, 2.4f };
	static const float p1[] = { 0.3f, 2.1f, 4.0f, 1.2f, 5.1f, 3.3f }, p2[] = { 1.7f, 0.4f, 2.9f, 5.5f, 0.9f, 4.4f };
	return 0.6f * sinf(X * f1[k] + p1[k]) + 0.4f * sinf(X * f2[k] + p2[k]);
}

static void wp_draw_dunes(struct canvas *c, const struct wp_dunes *d, float aspect)
{
	enum { L = 6 };
	float e = 1.5f / (float)c->h;                             /* the edges' softness: about a pixel and a half */
	float *cy = malloc(sizeof(float) * (size_t)c->w * L);
	if (!cy) return;
	for (int x = 0; x < c->w; x++) {                          /* the crests, worked out once for each column */
		float X = (x + 0.5f) / (float)c->w * aspect;
		for (int k = 0; k < L; k++) {
			float t = (float)k / (float)(L - 1);
			float base = d->top + (0.98f - d->top) * powf(t, 0.85f);
			float amp = 0.035f + 0.03f * (1 - t);
			cy[(size_t)x * L + k] = base + amp * wp_crest(k, X) + 0.012f * (wp_fbm(X * 1.5f, (float)k, 3, 40 + k) - 0.5f);
		}
	}
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		float sky[3];
		wp_lerp3(sky, d->sky_top, d->sky_low, wp_smooth(0.0f, d->top + 0.1f, v));
		for (int x = 0; x < c->w; x++) {
			float col[3] = { sky[0], sky[1], sky[2] };
			for (int k = 0; k < L; k++) {
				float t = (float)k / (float)(L - 1), dv = v - cy[(size_t)x * L + k];
				float a = wp_smooth(-e, e, dv);
				if (a <= 0) break;                            /* the layers further down start lower still (nearly always) */
				float lay[3];
				wp_lerp3(lay, d->far, d->near, t);
				float depth = wp_smooth(0.0f, 0.22f, dv);
				for (int q = 0; q < 3; q++) lay[q] *= 1.0f - 0.45f * depth;
				if (dv < 0.016f) {
					float rim = expf(-(dv * dv) / (0.004f * 0.004f)) * d->rim_s * (1 - 0.5f * t);
					for (int q = 0; q < 3; q++) lay[q] += d->rim[q] * rim;
				}
				wp_mix(col, lay, a);
			}
			row[x] = wp_pack(col, x, y);
		}
	}
	free(cy);
}

/* Smoke: bundles of thin, faint lines that flow across a nearly black screen. */
static void wp_draw_smoke(struct canvas *c, float aspect)
{
	enum { B = 3, N = 9 };                                    /* three bundles of nine lines */
	static const float bg_mid[3] = { 20, 21, 26 }, bg_edge[3] = { 6, 7, 9 }, ink[3] = { 196, 204, 220 };
	/* each line's height, width and strength depend on the column only: worked out once for each column */
	struct line { float cy, w, s; } *ln = malloc(sizeof(struct line) * (size_t)c->w * B * N);
	if (!ln) return;
	for (int x = 0; x < c->w; x++) {
		float u = (x + 0.5f) / (float)c->w, X = u * aspect;
		for (int b = 0; b < B; b++) {
			float warp = 0.05f * (wp_fbm(X * 0.6f + (float)b * 3.1f, 0.7f, 3, 90 + b) - 0.5f);
			float spread = 0.018f + 0.03f * (0.5f + 0.5f * sinf(X * (1.3f + 0.2f * (float)b) + (float)b * 2.0f));
			float mid = 0.50f + 0.06f * (float)(b - 1) + 0.09f * sinf(X * (0.9f + 0.25f * (float)b) + 1.3f * (float)b)
			            + 0.035f * sinf(X * 2.3f + 0.7f * (float)b) + warp;
			float fade = wp_smooth(0.0f, 0.35f, u) * (0.35f + 0.65f * wp_smooth(0.15f, 0.75f, u + 0.1f * (float)b));
			for (int i = 0; i < N; i++) {
				struct line *l = &ln[((size_t)x * B + b) * N + i];
				l->cy = mid + ((float)i - 4.0f) / 4.0f * spread;   /* fanning out and back in */
				l->w = 0.0012f + 0.0018f * (0.5f + 0.5f * sinf(X * 3.0f + (float)i));
				l->s = fade;
			}
		}
	}
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		float dy = (v - 0.52f) * 1.6f;
		for (int x = 0; x < c->w; x++) {
			float u = (x + 0.5f) / (float)c->w, col[3];
			float dx = (u - 0.5f) * 1.2f;
			wp_lerp3(col, bg_mid, bg_edge, sqrtf(dx * dx + dy * dy));
			float light = 0;
			const struct line *l = &ln[(size_t)x * B * N];
			for (int i = 0; i < B * N; i++) {
				float dv = v - l[i].cy;
				float hz = dv / (l[i].w * 14);                   /* a faint haze around each line */
				if (hz * hz > 12) continue;
				float d = dv / l[i].w;
				if (d * d < 12) light += expf(-d * d) * (0.10f + 0.05f * (float)((i % N) % 3)) * l[i].s;
				light += expf(-hz * hz) * 0.012f * l[i].s;
			}
			if (light > 1) light = 1;
			wp_mix(col, ink, light * 0.75f);
			row[x] = wp_pack(col, x, y);
		}
	}
	free(ln);
}

/* Glow: big soft blurred shapes of blue light on black, bent by noise. */
static void wp_draw_glow(struct canvas *c, float aspect)
{
	static const struct { float x, y, r, s; float col[3]; } blobs[] = {
		{ 0.30f, 0.80f, 0.42f, 0.9f, { 18, 92, 150 } }, { 0.95f, 0.70f, 0.38f, 0.8f, { 30, 120, 170 } },
		{ 0.75f, 0.20f, 0.30f, 0.5f, { 14, 40, 110 } }, { 0.10f, 0.25f, 0.28f, 0.4f, { 10, 28, 80 } },
		{ 1.40f, 0.95f, 0.30f, 0.7f, { 40, 140, 180 } },
	};
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		for (int x = 0; x < c->w; x++) {
			float u = (x + 0.5f) / (float)c->w, X = u * aspect;
			float qx = X + 0.35f * (wp_fbm(X * 0.9f, v * 0.9f, 4, 7) - 0.5f), qy = v + 0.35f * (wp_fbm(X * 0.9f + 5.2f, v * 0.9f + 1.3f, 4, 11) - 0.5f);
			float col[3] = { 2, 3, 8 };
			for (size_t i = 0; i < sizeof blobs / sizeof blobs[0]; i++) {
				float dx = qx - blobs[i].x * aspect / 1.6f, dy = qy - blobs[i].y;
				float f = expf(-(dx * dx + dy * dy) / (blobs[i].r * blobs[i].r)) * blobs[i].s;
				for (int k = 0; k < 3; k++) col[k] += blobs[i].col[k] * f * 0.55f;
			}
			float dark = 1.0f - 0.55f * wp_smooth(0.15f, 0.0f, fabsf(qy - 0.42f - 0.12f * sinf(qx * 1.7f)));   /* a dark sweep through it */
			for (int k = 0; k < 3; k++) col[k] *= dark;
			row[x] = wp_pack(col, x, y);
		}
	}
}

/* A mountain: pointed at the top, the sides curving in, h high, w wide on each side of "at". */
static float wp_peak(float X, float at, float w, float h)
{
	float t = 1 - fabsf(X - at) / w;
	return t > 0 ? h * powf(t, 1.5f) : 0;
}

/* Ridged noise (0..1): sharp tops where smooth noise crosses its middle. */
static float wp_ridged(float X, float y, int s)
{
	return 1 - fabsf(2 * wp_fbm(X, y, 4, s) - 1);
}

/* Night: a deep violet sky getting lighter towards the horizon, small stars, a range of mountains with one high peak, low dark
   hills in front. */
static void wp_draw_night(struct canvas *c, float aspect, int full_h)
{
	static const float top[3] = { 10, 8, 26 }, mid[3] = { 30, 20, 58 }, low[3] = { 84, 48, 96 };
	static const float far_m[3] = { 36, 24, 60 }, haze[3] = { 58, 38, 82 }, near_m[3] = { 11, 8, 20 }, white[3] = { 235, 232, 255 };
	float e = 1.5f / (float)c->h;
	float px = 1.0f / (float)c->h;                                /* one pixel of this picture, in screen heights */
	(void)full_h;
	float *far = malloc(sizeof(float) * (size_t)c->w * 2), *near = far ? far + c->w : NULL;
	if (!far) return;
	for (int x = 0; x < c->w; x++) {                              /* the two outlines, worked out once for each column */
		float X = (x + 0.5f) / (float)c->w * aspect;
		far[x] = 0.80f - wp_peak(X, 0.60f * aspect, 0.62f, 0.30f) - wp_peak(X, 0.22f * aspect, 0.42f, 0.13f) - wp_peak(X, 0.95f * aspect, 0.40f, 0.11f)
		         - 0.030f * wp_ridged(X * 3.2f, 3.7f, 60) - 0.010f * wp_ridged(X * 11.0f, 1.1f, 64);
		near[x] = 0.91f - 0.045f * wp_fbm(X * 1.3f + 7.0f, 1.3f, 4, 70) - wp_peak(X, 0.12f * aspect, 0.50f, 0.05f) - 0.008f * wp_ridged(X * 7.0f, 2.2f, 74);
	}
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		for (int x = 0; x < c->w; x++) {
			float u = (x + 0.5f) / (float)c->w, X = u * aspect, col[3];
			if (v < 0.55f) wp_lerp3(col, top, mid, v / 0.55f); else wp_lerp3(col, mid, low, (v - 0.55f) / 0.30f);
			if (v < far[x] + e) {
				/* stars: one place in each cell of a grid, most cells empty, fewer and fainter near the horizon */
				const float cell = 0.045f;
				int cx0 = (int)floorf(X / cell), cy0 = (int)floorf(v / cell);
				float star = 0;
				for (int j = -1; j <= 1; j++)
					for (int i = -1; i <= 1; i++) {
						int gx = cx0 + i, gy = cy0 + j;
						if (wp_hash(gx, gy, 5) > 0.22f) continue;
						float sx = ((float)gx + wp_hash(gx, gy, 6)) * cell, sy = ((float)gy + wp_hash(gx, gy, 7)) * cell;
						float r = 0.0007f + 0.0011f * wp_hash(gx, gy, 8);
						if (r < px * 0.6f) r = px * 0.6f;
						float dx = X - sx, dy = v - sy, d2 = (dx * dx + dy * dy) / (r * r);
						if (d2 > 9) continue;
						star += expf(-d2 * 1.6f) * (0.35f + 0.65f * wp_hash(gx, gy, 9)) * (1 - wp_smooth(0.35f, 0.65f, sy));
					}
				if (star > 1) star = 1;
				wp_mix(col, white, star);
			}
			/* the range: haze at its foot */
			float a = wp_smooth(-e, e, v - far[x]);
			if (a > 0) {
				float lay[3];
				wp_lerp3(lay, far_m, haze, wp_smooth(far[x] + 0.02f, 0.92f, v) * 0.8f);
				wp_mix(col, lay, a);
			}
			wp_mix(col, near_m, wp_smooth(-e, e, v - near[x]));
			row[x] = wp_pack(col, x, y);
		}
	}
	free(far);
}

/* Shapes: a few big rounded shapes lying over each other like cut paper, in close dark tones, each with a soft shadow. */
struct wp_shape { float x, y, r, a1, p1, a2, p2; float col[3]; };

static float wp_shape_dist(const struct wp_shape *s, float X, float v, float aspect)
{
	float dx = X - s->x * aspect, dy = v - s->y;
	float th = atan2f(dy, dx);
	float r = s->r * (1 + s->a1 * sinf(3 * th + s->p1) + s->a2 * sinf(5 * th + s->p2));
	return sqrtf(dx * dx + dy * dy) - r;
}

static void wp_draw_shapes(struct canvas *c, float aspect)
{
	static const struct wp_shape sh[] = {
		{ 0.10f, 0.02f, 0.46f, 0.10f, 0.4f, 0.05f, 2.0f, { 29, 31, 38 } },
		{ 0.72f, 1.08f, 0.58f, 0.08f, 1.7f, 0.06f, 0.3f, { 33, 35, 43 } },
		{ 0.95f, 0.10f, 0.34f, 0.12f, 2.9f, 0.05f, 1.1f, { 37, 39, 48 } },
		{ 0.20f, 0.98f, 0.30f, 0.09f, 0.9f, 0.07f, 3.3f, { 41, 43, 53 } },
	};
	static const float bg_a[3] = { 22, 23, 29 }, bg_b[3] = { 14, 15, 19 };
	float e = 1.5f / (float)c->h;
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		for (int x = 0; x < c->w; x++) {
			float u = (x + 0.5f) / (float)c->w, X = u * aspect, col[3];
			wp_lerp3(col, bg_a, bg_b, 0.5f * (u + v));
			for (size_t i = 0; i < sizeof sh / sizeof sh[0]; i++) {
				float fx = X - sh[i].x * aspect, fy = v - sh[i].y;
				float far = sh[i].r * (1 + sh[i].a1 + sh[i].a2) + 0.1f;   /* well away from the shape and its shadow: nothing to do */
				if (fx * fx + fy * fy > far * far) continue;
				float ds = wp_shape_dist(&sh[i], X - 0.010f, v - 0.018f, aspect);      /* the shadow, a little down and right */
				float sd = wp_smooth(0.07f, -0.01f, ds) * 0.5f;
				for (int k = 0; k < 3; k++) col[k] *= 1 - sd;
				float d = wp_shape_dist(&sh[i], X, v, aspect);
				float a = wp_smooth(e, -e, d);
				if (a <= 0) continue;
				float lay[3], lift = 1.06f - 0.12f * wp_smooth(-0.4f, 0.4f, (X - sh[i].x * aspect) + (v - sh[i].y));   /* lighter to the top left */
				for (int k = 0; k < 3; k++) lay[k] = sh[i].col[k] * lift;
				wp_mix(col, lay, a);
			}
			row[x] = wp_pack(col, x, y);
		}
	}
}

/* Hills: layered ridges from the left top to the right bottom, deep indigo to dark crimson to navy, a soft sky above. */
static void wp_draw_hills(struct canvas *c, float aspect)
{
	enum { L = 6 };
	static const float cols[L][3] = { { 46, 20, 70 }, { 70, 18, 52 }, { 96, 22, 40 }, { 60, 18, 58 }, { 24, 26, 70 }, { 10, 14, 36 } };
	static const float sky_a[3] = { 8, 10, 22 }, sky_b[3] = { 18, 30, 60 };
	float e = 1.5f / (float)c->h;
	float *cy = malloc(sizeof(float) * (size_t)c->w * L);
	if (!cy) return;
	for (int x = 0; x < c->w; x++) {
		float u = (x + 0.5f) / (float)c->w, X = u * aspect;
		for (int k = 0; k < L; k++) {
			float t = (float)k / (float)(L - 1);
			/* each ridge rises to the left: a slope plus soft swells */
			cy[(size_t)x * L + k] = 0.30f + 0.11f * (float)k - 0.30f * (1 - u) * (1 - 0.6f * t) + 0.04f * sinf(X * (1.6f + 0.3f * (float)k) + (float)k * 1.9f)
			                        + 0.02f * sinf(X * 4.1f + (float)k);
		}
	}
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) / (float)c->h;
		uint32_t *row = c->pix + (size_t)y * c->w;
		for (int x = 0; x < c->w; x++) {
			float u = (x + 0.5f) / (float)c->w, col[3];
			wp_lerp3(col, sky_a, sky_b, u);
			for (int k = 0; k < L; k++) {
				float dv = v - cy[(size_t)x * L + k];
				float a = wp_smooth(-e, e, dv);
				if (a <= 0) continue;
				float lay[3], sh = 0.75f + 0.25f * (1 - wp_smooth(0.0f, 0.3f, dv));
				for (int q = 0; q < 3; q++) lay[q] = cols[k][q] * sh;
				if (dv < 0.012f) {
					float rim = expf(-(dv * dv) / (0.003f * 0.003f)) * 0.25f;
					for (int q = 0; q < 3; q++) lay[q] += 60 * rim;
				}
				wp_mix(col, lay, a);
			}
			row[x] = wp_pack(col, x, y);
		}
	}
	free(cy);
}

/* The slant and the soft blurred ones lose nothing when drawn small and stretched; the ones with sharp edges, thin lines or
   stars are drawn at half the screen's size (each takes well under 0.1 s there). */
int draw_wallpaper_div(int kind)
{
	if (kind < 0 || kind >= WP_COUNT) return 8;              /* (drawn as the slant) */
	switch (kind) {
	case WP_SLANT: return 8;
	case WP_WAVES_BLUE: case WP_WAVES_PURPLE: case WP_WAVES_TEAL: case WP_WAVES_AMBER: case WP_GLOW: return 4;
	default: return 2;
	}
}

void draw_wallpaper(struct canvas *c, int kind, int full_w, int full_h)
{
	float aspect = (float)full_w / (float)full_h;
	static const struct wp_dunes dunes = { { 5, 8, 16 }, { 16, 26, 48 }, { 6, 10, 22 }, { 26, 42, 76 }, { 70, 104, 160 }, 0.42f, 0.35f };
	static const struct wp_dunes dusk = { { 20, 23, 30 }, { 72, 64, 62 }, { 4, 6, 12 }, { 14, 22, 42 }, { 60, 80, 120 }, 0.50f, 0.25f };
	switch (kind) {
	case WP_WAVES_BLUE: case WP_WAVES_PURPLE: case WP_WAVES_TEAL: case WP_WAVES_AMBER:
		wp_abstract(c, &wp_themes[kind - WP_WAVES_BLUE], full_w, full_h); break;
	case WP_DUNES: wp_draw_dunes(c, &dunes, aspect); break;
	case WP_DUSK: wp_draw_dunes(c, &dusk, aspect); break;
	case WP_SMOKE: wp_draw_smoke(c, aspect); break;
	case WP_GLOW: wp_draw_glow(c, aspect); break;
	case WP_NIGHT: wp_draw_night(c, aspect, full_h); break;
	case WP_SHAPES: wp_draw_shapes(c, aspect); break;
	case WP_HILLS: wp_draw_hills(c, aspect); break;
	default: draw_background_small(c, full_w, full_h); break;
	}
}
