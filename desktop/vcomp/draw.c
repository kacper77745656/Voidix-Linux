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

/* ---- the wallpapers (2026-11-22) -------------------------------------------------------------------------------------- */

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

/* ---- the dark wallpapers (maintainer, 2026-11-22: "dark themed and minimalistic"; of the seven first made he kept the idea of two:
   Smoke and Night, to be drawn sharp). Our own drawings, worked out per pixel at the screen's full resolution: u, v from 0 to 1
   across and down, X = u times the screen's width over its height (so shapes are not stretched). ------------------------ */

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

/* Smoke: thin, faint lines flowing across a nearly black screen in one wide band (maintainer picked it over flows from the top of
   the screen to the bottom), in three flows of 12 to 14 lines that twist (the lines of a flow cross over where its spread
   changes sign), fan out and back in, and fade in and out along their length. Each line is a sharp core about 1.5 pixels
   wide with a faint haze. For each column, the lines' heights are worked out once and only the rows near each line are
   touched. */
struct wp_flow { float mid, a1, f1, p1, a2, f2, p2, tw, twf, twp, open, bright, start; int n; };

static void wp_draw_smoke(struct canvas *c, float aspect)
{
	static const struct wp_flow band[] = {
		{ 0.40f, 0.08f, 0.95f, 1.3f, 0.030f, 2.3f, 0.2f, 0.085f, 1.15f, 0.4f, 0.030f, 1.00f, 0.00f, 14 },
		{ 0.52f, 0.10f, 0.80f, 2.6f, 0.025f, 2.0f, 1.9f, 0.095f, 0.95f, 2.1f, 0.032f, 0.85f, 0.05f, 13 },
		{ 0.63f, 0.07f, 1.20f, 4.0f, 0.035f, 2.7f, 3.3f, 0.075f, 1.40f, 3.7f, 0.028f, 0.70f, 0.10f, 12 },
	};
	const struct wp_flow *fl = band;
	int nf = (int)(sizeof band / sizeof band[0]);
	static const float bg_mid[3] = { 9, 10, 13 }, bg_edge[3] = { 3, 3, 5 }, ink[3] = { 205, 213, 228 };   /* (darker, 2026-11-22, maintainer) */
	float *light = malloc(sizeof(float) * (size_t)c->h);
	if (!light) return;
	float H = (float)c->h, px = 1.0f / H;
	for (int x = 0; x < c->w; x++) {
		float u = (x + 0.5f) / (float)c->w, X = u * aspect;
		memset(light, 0, sizeof(float) * (size_t)c->h);
		for (int f = 0; f < nf; f++) {
			const struct wp_flow *F = &fl[f];
			float warp = 0.04f * (wp_fbm(X * 0.6f + (float)f * 3.1f, 0.7f, 3, 90 + f) - 0.5f);
			float mid = F->mid + F->a1 * sinf(X * F->f1 + F->p1) + F->a2 * sinf(X * F->f2 + F->p2) + warp;
			float twist = F->tw * sinf(X * F->twf + F->twp);          /* crosses zero: the flow turns over */
			float fade = wp_smooth(F->start - 0.05f, F->start + 0.25f, u) * (0.55f + 0.45f * wp_smooth(0.1f, 0.8f, u));
			for (int i = 0; i < F->n; i++) {
				float k = F->n > 1 ? 2.0f * (float)i / (float)(F->n - 1) - 1.0f : 0;   /* -1 .. 1 across the flow */
				float cy = mid + k * twist + k * F->open * (1.2f + sinf(X * 1.7f + (float)f));
				float w = (0.00042f + 0.00030f * (0.5f + 0.5f * sinf(X * 2.1f + (float)i * 1.3f)));   /* in screen heights */
				float st = (0.16f + 0.10f * (float)((i * 7 + f) % 3) / 2.0f) * F->bright * fade;
				st *= 0.35f + 0.65f * (0.5f + 0.5f * sinf(X * 1.3f + (float)i * 0.9f + (float)f * 2.0f));   /* fading in and out along it */
				if (w < 0.75f * px) { st *= w / (0.75f * px); w = 0.75f * px; }  /* small pictures (Settings): no thinner than a pixel */
				float wh = w * 12, reach = wh * 3.2f;
				int y0 = (int)((cy - reach) * H), y1 = (int)((cy + reach) * H) + 1;
				if (y0 < 0) y0 = 0;
				if (y1 > c->h) y1 = c->h;
				for (int y = y0; y < y1; y++) {
					float dv = (y + 0.5f) * px - cy, t = dv / w, th = dv / wh;
					float l = expf(-th * th) * 0.07f;                  /* the haze */
					if (t * t < 16) l += expf(-t * t);                 /* the core */
					light[y] += l * st;
				}
			}
		}
		float dx = (u - 0.5f) * 1.2f;
		for (int y = 0; y < c->h; y++) {
			float v = (y + 0.5f) * px, dy = (v - 0.52f) * 1.6f, col[3];
			wp_lerp3(col, bg_mid, bg_edge, sqrtf(dx * dx + dy * dy));
			float l = light[y];
			l = l / (1 + l);                                            /* where lines pile up: brighter, never harsh */
			wp_mix(col, ink, l * 1.35f > 1 ? 1 : l * 1.35f);                 /* (a little brighter, maintainer) */
			c->pix[(size_t)y * c->w + x] = wp_pack(col, x, y);
		}
	}
	free(light);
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
	return 1 - fabsf(2 * wp_fbm(X, y, 5, s) - 1);
}

/* Night, in Voidix's colours (the slant's navy, #0b1220, going to black): stars, a range of mountains with one high peak, low
   hills in front, a faint glow of the accent blue (#4a7ac4) behind the peak (maintainer picked it over plain navy). */
static void wp_draw_night(struct canvas *c, float aspect)
{
	static const float top[3] = { 3, 4, 8 }, mid[3] = { 11, 18, 32 }, low[3] = { 30, 46, 78 };
	static const float far_m[3] = { 6, 9, 17 }, haze[3] = { 14, 22, 38 }, near_m[3] = { 1, 2, 4 }, star_c[3] = { 225, 233, 255 };
	static const float accent[3] = { 74, 122, 196 };
	float H = (float)c->h, px = 1.0f / H, e = 0.6f * px;         /* edges over about a pixel (maintainer: still a bit blurry at 0.9) */
	float peak = 0.60f * aspect;
	float *far = malloc(sizeof(float) * (size_t)c->w * 2), *near = far ? far + c->w : NULL;
	if (!far) return;
	for (int x = 0; x < c->w; x++) {                              /* the two outlines, worked out once for each column */
		float X = (x + 0.5f) / (float)c->w * aspect;
		far[x] = 0.80f - wp_peak(X, peak, 0.62f, 0.30f) - wp_peak(X, 0.22f * aspect, 0.42f, 0.13f) - wp_peak(X, 0.95f * aspect, 0.40f, 0.11f)
		         - 0.030f * wp_ridged(X * 3.2f, 3.7f, 60) - 0.010f * wp_ridged(X * 11.0f, 1.1f, 64) - 0.003f * wp_ridged(X * 37.0f, 5.3f, 66);
		near[x] = 0.91f - 0.045f * wp_fbm(X * 1.3f + 7.0f, 1.3f, 4, 70) - wp_peak(X, 0.12f * aspect, 0.50f, 0.05f)
		          - 0.008f * wp_ridged(X * 7.0f, 2.2f, 74) - 0.002f * wp_ridged(X * 29.0f, 4.1f, 76);
	}
	const float cell = 0.04f;
	for (int y = 0; y < c->h; y++) {
		float v = (y + 0.5f) * px;
		uint32_t *row = c->pix + (size_t)y * c->w;
		float sky[3];
		if (v < 0.55f) wp_lerp3(sky, top, mid, v / 0.55f); else wp_lerp3(sky, mid, low, (v - 0.55f) / 0.30f);
		for (int x = 0; x < c->w; x++) {
			float X = (x + 0.5f) / (float)c->w * aspect, col[3] = { sky[0], sky[1], sky[2] };
			float gx = (X - peak) / 0.55f, gy = (v - 0.70f) / 0.20f;
			wp_mix(col, accent, 0.30f * expf(-(gx * gx + gy * gy)));      /* the glow behind the peak */
			if (v < far[x] + e) {
				/* stars: one place in each cell of a grid, most cells empty, fainter towards the horizon; only the
				   pixel's own cell and the three nearest (a star is far smaller than a cell) */
				float gxf = X / cell, gyf = v / cell;
				int cx0 = (int)floorf(gxf), cy0 = (int)floorf(gyf);
				int di = gxf - (float)cx0 < 0.5f ? -1 : 1, dj = gyf - (float)cy0 < 0.5f ? -1 : 1;
				float star = 0;
				for (int q = 0; q < 4; q++) {
					int gx = cx0 + ((q & 1) ? di : 0), gy = cy0 + ((q & 2) ? dj : 0);
					float hsh = wp_hash(gx, gy, 5);
					if (hsh > 0.24f) continue;
					float sx = ((float)gx + 0.1f + 0.8f * wp_hash(gx, gy, 6)) * cell, sy = ((float)gy + 0.1f + 0.8f * wp_hash(gx, gy, 7)) * cell;
					float r = hsh < 0.02f ? 0.0010f : 0.00045f + 0.00045f * wp_hash(gx, gy, 8);  /* a few bigger ones */
					float b = (hsh < 0.02f ? 1.0f : 0.35f + 0.6f * wp_hash(gx, gy, 9)) * (1 - 0.7f * wp_smooth(0.3f, 0.75f, sy));
					if (r < 0.6f * px) { b *= r / (0.6f * px); r = 0.6f * px; }
					float dx = X - sx, dy = v - sy, d2 = (dx * dx + dy * dy) / (r * r);
					if (d2 < 16) star += expf(-d2 * 1.4f) * b;
				}
				wp_mix(col, star_c, star > 1 ? 1 : star);
			}
			/* the range, with haze at its foot */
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

/* Smoke and Night have thin lines, stars and sharp outlines: drawn at the screen's full size (about 20 MB of graphics memory
   while one of them is the wallpaper; maintainer, 2026-11-22: the half-size ones were blurry). The slant is soft: an eighth. */
int draw_wallpaper_div(int kind)
{
	return kind > WP_SLANT && kind < WP_COUNT ? 1 : 8;
}

void draw_wallpaper(struct canvas *c, int kind, int full_w, int full_h)
{
	float aspect = (float)full_w / (float)full_h;
	switch (kind) {
	case WP_SMOKE: wp_draw_smoke(c, aspect); break;
	case WP_NIGHT: wp_draw_night(c, aspect); break;
	default: draw_background_small(c, full_w, full_h); break;
	}
}
