/* Shapes with smooth edges, see vk.h. The coverage of an edge pixel comes from the distance between the pixel's centre and
   the shape's edge (a signed distance, 0.5 pixel either side gives 1 and 0), which also gives straight edges at fractions
   of a pixel their right grey. Each function is in two parts: the number it leaves in a page (vk_page.h), and the drawing, in
   each part of the picture that is to be drawn. */
#include "vk.h"
#include "vk_page.h"
#include <math.h>
#include <string.h>

static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* `col` (straight 0xAARRGGBB) with `cov` of its strength over the premultiplied pixel `dst`. */
uint32_t vk_blend(uint32_t dst, uint32_t col, unsigned cov)
{
	unsigned a = ((col >> 24) * cov + 127) / 255;
	if (!a) return dst;
	if (a == 255) return col | 0xff000000u;     /* covers it (the sums below give exactly this; 2026-11-22: most of Activity's time) */
	return vk_fade(col | 0xff000000u, a) + vk_fade(dst, 255 - a);
}

typedef uint32_t eight __attribute__((vector_size(32), aligned(4), may_alias));        /* 8 pixels */
typedef uint16_t half8 __attribute__((vector_size(32), aligned(4), may_alias));        /* the same, two channels a number */
typedef uint8_t b8 __attribute__((vector_size(8)));

static inline half8 fade8(half8 v, half8 a)          /* vk_fade for eight pixels */
{
	half8 x = (v & 255) * a + 127, y = (v >> 8) * a + 127;
	return ((x + 1 + (x >> 8)) >> 8) + ((y + 1 + (y >> 8)) & 0xff00);
}

static inline void set_span(uint32_t *row, int n, uint32_t col)
{
	eight v = (eight){ 0 } + col;
	if (n < 8) { for (int i = 0; i < n; i++) row[i] = col; return; }
	for (int i = 0; i < n - 8; i += 8) *(eight *)(row + i) = v;
	*(eight *)(row + n - 8) = v;                 /* (the last eight, some of them once more) */
}

/* vk_blend for `n` pixels in a row with one coverage: the straight parts of shapes (a dialog's dimmed window is 5 million). */
static void blend_span(uint32_t *row, int n, uint32_t col, unsigned cov)
{
	unsigned a = ((col >> 24) * cov + 127) / 255;
	if (!a) return;
	if (a == 255) { set_span(row, n, col | 0xff000000u); return; }
	uint32_t c = vk_fade(col | 0xff000000u, a);
	uint16_t inv = (uint16_t)(255 - a);
	const half8 add = (half8)((eight){ 0 } + c);
	for (; n >= 8; n -= 8, row += 8) *(half8 *)row = add + fade8(*(half8 *)row, (half8){ 0 } + inv);
	for (; n > 0; n--, row++) *row = c + vk_fade(*row, inv);
}

/* vk_blend for `n` pixels in a row, each with a coverage of its own. (Eight at a time; the sums are right for 0 and 255 too.) */
static void blend_row(uint32_t *row, const uint8_t *cov, int n, uint32_t col)
{
	const half8 c = (half8)((eight){ 0 } + (col | 0xff000000u)), alpha = (half8){ 0 } + (uint16_t)(col >> 24);
	for (; n >= 8; n -= 8, row += 8, cov += 8) {
		uint64_t some;
		b8 v;
		memcpy(&some, cov, 8);
		if (!some) continue;
		memcpy(&v, cov, 8);
		half8 a = (half8)(__builtin_convertvector(v, eight) * 0x10001) * alpha + 127;
		a = (a + 1 + (a >> 8)) >> 8;
		*(half8 *)row = fade8(c, a) + fade8(*(half8 *)row, 255 - a);
	}
	for (; n > 0; n--, row++, cov++) if (*cov) *row = vk_blend(*row, col, *cov);
}

static uint64_t mixf(uint64_t h, float a, float b)
{
	uint64_t v;
	memcpy(&v, (float[2]){ a, b }, sizeof v);
	return vk_mix(h, v);
}

void vk_clear(struct vk_canvas *c)
{
	if (c->page) { vk_fill(c, 0xff000000u); return; }            /* (a window has no see-through pixels) */
	for (int y = vk_top(c); y < vk_bottom(c); y++) memset(vk_row(c, y), 0, (size_t)c->w * 4);
}

void vk_fill(struct vk_canvas *c, uint32_t col)
{
	struct vk_clip b = { 0, 0, c->w, c->h }, k;
	if (c->page && vk_note(c, 1, b, b, col | 0xff000000u)) return;
	for (int i = 0; vk_next(c, &i, b, &k);)
		for (int y = k.y0; y < k.y1; y++) set_span(vk_row(c, y) + k.x0, k.x1 - k.x0, col);
}

/* A rounded rectangle's coverage at the pixel (px, py). */
static inline float rr_cover(int px, int py, float cx, float cy, float hx, float hy, float r, int soft)
{
	float qx = fabsf((float)px + 0.5f - cx) - (hx - r), qy = fabsf((float)py + 0.5f - cy) - (hy - r);
	/* Cubic corners meet the straight sides with zero curvature. Only edge
	   pixels in the four corners need a cube root. */
	if (soft) {
		if (qx <= 0 || qy <= 0) return clampf(r + 0.5f - fmaxf(qx, qy), 0, 1);
		float v = qx*qx*qx + qy*qy*qy, lo = r - 0.5f, hi = r + 0.5f;
		if (v <= lo*lo*lo) return 1;
		if (v >= hi*hi*hi) return 0;
		return hi - cbrtf(v);
	}
	if (qx <= 0 || qy <= 0) return clampf(0.5f - (fmaxf(qx, qy) - r), 0, 1);
	float v = qx*qx + qy*qy;                    /* well inside or outside the corner: no root needed */
	if (r > 1 && v < (r - 1) * (r - 1)) return 1;
	if (v > (r + 1) * (r + 1)) return 0;
	return clampf(0.5f - (hypotf(qx, qy) - r), 0, 1);
}

/* Where every pixel of the shape rr_draw draws is covered whole (or, with a border, where it draws nothing): the bigger of the
   band from side to side between the corners and the one from top to bottom. */
static struct vk_clip rr_flat(float cx, float cy, float hx, float hy, float r)
{
	float ax = hx - 1, ay = hy - r - 1, bx = hx - r - 1, by = hy - 1;
	if (ax * ay < bx * by) { ax = bx; ay = by; }
	if (ax <= 0 || ay <= 0) return (struct vk_clip){ 0 };
	return (struct vk_clip){ (int)ceilf(cx - ax - 0.5f), (int)ceilf(cy - ay - 0.5f), (int)floorf(cx + ax - 0.5f) + 1, (int)floorf(cy + ay - 0.5f) + 1 };
}

/* Draw the rounded rectangle in `col` (its alpha times the coverage); with `ring` > 0 only what is NOT inside the same
   shape made `ring` smaller on every side (the border). */
static void rr_draw(struct vk_canvas *c, float x, float y, float w, float h, float r, float ring, uint32_t col, int soft)
{
	if (w <= 0 || h <= 0 || !(col >> 24)) return;
	float hx = w / 2, hy = h / 2, cx = x + hx, cy = y + hy;
	r = clampf(r, 0, fminf(hx, hy));
	float ihx = hx - ring, ihy = hy - ring, ir = fmaxf(r - ring, 0);
	struct vk_clip b = { (int)floorf(x), (int)floorf(y), (int)ceilf(x + w), (int)ceilf(y + h) }, k;
	if (c->page) {
		uint64_t look = mixf(mixf(mixf(2 + (unsigned)soft, w, h), r, ring), x - (float)b.x0, y - (float)b.y0);
		struct vk_clip flat = { 0 };
		if (ring <= 0) flat = rr_flat(cx, cy, hx, hy, r);
		else if (ihx > 1 && ihy > 1) flat = rr_flat(cx, cy, ihx, ihy, ir);
		if (ring > 0 ? vk_note(c, vk_mix(look, col), b, flat, 0) : vk_note(c, look, b, flat, col)) return;
	}
	/* With its edges between pixels, not across them, a plain shape covers whole rows (all of them if it has no corners). */
	int sides = ring <= 0 && x == (float)b.x0 && x + w == (float)b.x1, all = r <= 0 && y == (float)b.y0 && y + h == (float)b.y1;
	/* Between the corners (and a pixel away from them) a row has one coverage, whatever the column: worked out once a row. */
	float flat = hx - r;
	if (ring > 0 && ihx - ir < flat) flat = ihx - ir;
	for (int part = 0; vk_next(c, &part, b, &k);) {
		int x0 = k.x0, x1 = k.x1;
		int ma = imax(x0, (int)ceilf(cx - flat + 1.5f)), mb = imin(x1 - 1, (int)floorf(cx + flat - 2.5f));
		for (int py = k.y0; py < k.y1; py++) {
			uint32_t *row = vk_row(c, py);
			float dy = fabsf((float)py + 0.5f - cy);
			if (sides && (all || dy <= hy - r - 1.0f)) { blend_span(row + x0, x1 - x0, col, 255); continue; }
			/* Rows in the straight middle band of a plain shape: the pixels well inside are fully covered. */
			int fa = x1, fb = x1 - 1;
			if (ring <= 0 && dy <= hy - r - 1.0f) {
				fa = imax(x0, (int)ceilf(cx - (hx - 1.0f) - 0.5f));
				fb = imin(x1 - 1, (int)floorf(cx + (hx - 1.0f) - 0.5f));
			}
			/* A border has nothing in the middle of the inside band. */
			int sa = x1, sb = x1 - 1;
			if (ring > 0 && ihx > 1 && ihy > 1 && dy <= ihy - ir - 1.0f) {
				sa = imax(x0, (int)ceilf(cx - (ihx - 1.0f) - 0.5f));
				sb = imin(x1 - 1, (int)floorf(cx + (ihx - 1.0f) - 0.5f));
			}
			for (int px = x0; px < x1; px++) {
				if (px >= fa && px <= fb) { blend_span(row + px, fb - px + 1, col, 255); px = fb; continue; }
				if (px >= sa && px <= sb) { px = sb; continue; }
				float cov = rr_cover(px, py, cx, cy, hx, hy, r, soft);
				if (ring > 0) cov -= (ihx > 0 && ihy > 0) ? rr_cover(px, py, cx, cy, ihx, ihy, ir, soft) : 0;
				int same = px >= ma && px <= mb ? mb - px + 1 : 1;
				if (cov > 0) blend_span(row + px, same, col, (unsigned)(cov * 255.0f + 0.5f));
				px += same - 1;
			}
		}
	}
}

void vk_rrect(struct vk_canvas *c, float x, float y, float w, float h, float r, uint32_t col)
{
	rr_draw(c, x, y, w, h, r, 0, col, 0);
}

void vk_rrect_border(struct vk_canvas *c, float x, float y, float w, float h, float r, float bw, uint32_t fill, uint32_t border)
{
	rr_draw(c, x, y, w, h, r, 0, fill, 0);
	if (bw > 0) rr_draw(c, x, y, w, h, r, bw, border, 0);
}

void vk_soft_border(struct vk_canvas *c, float x, float y, float w, float h, float r, float bw, uint32_t fill, uint32_t border)
{
	rr_draw(c, x, y, w, h, r, 0, fill, 1);
	if (bw > 0) rr_draw(c, x, y, w, h, r, bw, border, 1);
}

void vk_soft_rect(struct vk_canvas *c, int x, int y, int w, int h, int r, uint32_t col)
{
	rr_draw(c, x, y, w, h, r, 0, col, 1);
}

/* One pixel of an edge, whose centre is d from it (outside: more than 0). */
static inline void edge(uint32_t *p, float d, uint32_t col)
{
	float cov = clampf(0.5f - d, 0, 1);
	if (cov > 0) *p = vk_blend(*p, col, (unsigned)(cov * 255.0f + 0.5f));
}

/* hypotf without the call: its sum too is in double, and the same number comes out. */
static inline float far(float x, float y) { return (float)sqrt((double)x * x + (double)y * y); }

/* Only pixels less than this far from the edge of a line or a circle need their distance worked out. (No more for what the sums
   lose: a pixel that is off by 0.0019 still gets all or nothing, as the coverage is one of 255.) */
#define EDGE 0.5

static inline double least(double a, double b) { return a < b ? a : b; }
static inline double most(double a, double b) { return a > b ? a : b; }

/* From..to of a row's pixels: those with a centre between lo and hi, as far as they are in k. (Clamped first, then to whole
   numbers by way of numbers above 0: no calls.) */
static inline void between(double lo, double hi, struct vk_clip k, int *from, int *to)
{
	*from = 65536 - (int)(65536 - least(most(lo - 0.5, k.x0), k.x1));
	*to = imax((int)(65536 + most(least(hi + 0.5, k.x1), k.x0)) - 65536, *from);
}

/* A line from (0, 0) to (dx, dy), and what is the same for all rows of pixels. */
struct ray { double dx, dy, len2, down, across, end; };

/* The part of a row at most `r` from it, whose centres are at `y`: from *lo to *hi, 0 if there is none. wide: how far to
   either side of the line that is, along the row. */
static inline int row_near(const struct ray *l, double y, double r, double wide, double *lo, double *hi)
{
	double a = 1e9, b = -1e9, h = r * r - y * y, y1 = y - l->dy;
	if (r < 0) return 0;
	if (h >= 0) { h = sqrt(h); a = -h; b = h; }                       /* near one end */
	h = r * r - y1 * y1;
	if (h >= 0) { h = sqrt(h); a = least(a, l->dx - h); b = most(b, l->dx + h); }      /* near the other */
	double u = -1e9, v = l->len2 > 0 ? 1e9 : -2e9;                    /* between them */
	if (l->dy != 0) { u = y * l->down - wide; v = y * l->down + wide; }
	else if (fabs(y) > r) v = -2e9;
	if (l->dx != 0) { double p = -y * l->across, q = p + l->end; u = most(u, least(p, q)); v = least(v, most(p, q)); }
	else if (y * l->dy < 0 || y * l->dy > l->len2) v = -2e9;
	if (u <= v) { a = least(a, u); b = most(b, v); }
	*lo = a; *hi = b;
	return a <= b;
}

void vk_circle(struct vk_canvas *c, float cx, float cy, float r, uint32_t col)
{
	struct vk_clip b = { (int)floorf(cx - r - 1), (int)floorf(cy - r - 1), (int)ceilf(cx + r + 1), (int)ceilf(cy + r + 1) }, k;
	if (c->page && vk_note(c, mixf(mixf(4, cx - (float)b.x0, cy - (float)b.y0), r, 0), b, (struct vk_clip){ 0 }, col)) return;
	for (int i = 0; vk_next(c, &i, b, &k);)
		for (int py = k.y0; py < k.y1; py++) {
			uint32_t *row = vk_row(c, py);
			float qy = (float)py + 0.5f - cy;
			double out = (r + EDGE) * (r + EDGE) - (double)qy * qy, in = r > EDGE ? (r - EDGE) * (r - EDGE) - (double)qy * qy : -1;
			if (out < 0) continue;
			int from, to, a, e;
			out = sqrt(out);
			between(cx - out, cx + out, k, &from, &to);
			a = e = to;
			if (in > 0) { in = sqrt(in); between(cx - in, cx + in, k, &a, &e); }
			for (int px = from; px < a; px++) edge(row + px, far((float)px + 0.5f - cx, qy) - r, col);
			blend_span(row + a, e - a, col, 255);
			for (int px = e; px < to; px++) edge(row + px, far((float)px + 0.5f - cx, qy) - r, col);
		}
}

void vk_line(struct vk_canvas *c, float x0, float y0, float x1, float y1, float thick, uint32_t col)
{
	float hw = thick / 2, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	struct vk_clip b = { (int)floorf(fminf(x0, x1) - hw - 1), (int)floorf(fminf(y0, y1) - hw - 1),
	                     (int)ceilf(fmaxf(x0, x1) + hw + 1), (int)ceilf(fmaxf(y0, y1) + hw + 1) }, k;
	if (c->page) {
		float ox = (float)b.x0, oy = (float)b.y0;
		if (vk_note(c, mixf(mixf(mixf(5, x0 - ox, y0 - oy), x1 - ox, y1 - oy), thick, 0), b, (struct vk_clip){ 0 }, col)) return;
	}
	struct ray l = { dx, dy, (double)dx * dx + (double)dy * dy, 0, 0, 0 };
	double wide = 0;
	if (dy != 0) { l.down = l.dx / l.dy; wide = sqrt(l.len2) / fabs(l.dy); }
	if (dx != 0) { l.across = l.dy / l.dx; l.end = l.len2 / l.dx; }
	for (int i = 0; vk_next(c, &i, b, &k);)
		for (int py = k.y0; py < k.y1; py++) {
			uint32_t *row = vk_row(c, py);
			float qy = (float)py + 0.5f - y0;
			double lo, hi;
			int from, to, a, e;
			if (!row_near(&l, qy, hw + EDGE, (hw + EDGE) * wide, &lo, &hi)) continue;
			between(x0 + lo, x0 + hi, k, &from, &to);
			a = e = to;
			if (row_near(&l, qy, hw - EDGE, (hw - EDGE) * wide, &lo, &hi)) between(x0 + lo, x0 + hi, k, &a, &e);
			for (int px = from; px < to; px++) {
				if (px == a && e > a) { blend_span(row + a, e - a, col, 255); px = e; if (px >= to) break; }
				float qx = (float)px + 0.5f - x0;
				float t = len2 > 0 ? clampf((qx * dx + qy * dy) / len2, 0, 1) : 0;
				edge(row + px, far(qx - t * dx, qy - t * dy) - hw, col);
			}
		}
}

void vk_mask_put(struct vk_canvas *c, const uint8_t *cov, int w, int h, int x, int y, uint32_t col)
{
	struct vk_clip k;
	for (int part = 0; vk_next(c, &part, (struct vk_clip){ x, y, x + w, y + h }, &k);)
		for (int py = k.y0; py < k.y1; py++) blend_row(vk_row(c, py) + k.x0, cov + (size_t)(py - y) * (size_t)w + (k.x0 - x), k.x1 - k.x0, col);
}

void vk_mask(struct vk_canvas *c, const uint8_t *cov, int w, int h, int x, int y, uint32_t col)
{
	if (w < 1 || h < 1) return;
	struct vk_clip b = { x, y, x + w, y + h };
	if (c->page && vk_note(c, vk_number(6, cov, (size_t)w * (size_t)h), b, (struct vk_clip){ 0 }, col)) return;
	vk_mask_put(c, cov, w, h, x, y, col);
}

void vk_blit(struct vk_canvas *dst, const struct vk_canvas *src, int x, int y)
{
	if (dst->page) {
		uint64_t look = 7;
		for (int j = 0; j < src->h; j++) look = vk_number(look, vk_row(src, j), (size_t)src->w * 4);
		if (vk_note(dst, look, (struct vk_clip){ x, y, x + src->w, y + src->h }, (struct vk_clip){ 0 }, 0)) return;
	}
	vk_blit_put(dst, src, x, y);
}

void vk_blit_put(struct vk_canvas *dst, const struct vk_canvas *src, int x, int y)
{
	struct vk_clip b = { x, y, x + src->w, y + src->h }, k;
	for (int part = 0; vk_next(dst, &part, b, &k);)
		for (int py = k.y0; py < k.y1; py++) {
			const uint32_t *s = vk_row(src, py - y) + (k.x0 - x);
			uint32_t *d = vk_row(dst, py) + k.x0;
			int n = k.x1 - k.x0;
			for (; n >= 8; n -= 8, s += 8, d += 8) {
				eight p = *(eight *)s;
				*(half8 *)d = (half8)p + fade8(*(half8 *)d, (half8)((255 - (p >> 24)) * 0x10001));
			}
			for (; n > 0; n--, s++, d++) *d = *s + vk_fade(*d, 255 - (*s >> 24));
		}
}
