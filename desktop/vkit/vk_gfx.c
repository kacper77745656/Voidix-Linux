/* Shapes with smooth edges, see vk.h. The coverage of an edge pixel comes from the distance between the pixel's centre and
   the shape's edge (a signed distance, 0.5 pixel either side gives 1 and 0), which also gives straight edges at fractions
   of a pixel their right grey. */
#include "vk.h"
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
	unsigned inv = 255 - a;
	uint32_t out = 0;
	for (int sh = 0; sh <= 16; sh += 8)
		out |= (((((col >> sh) & 255) * a + 127) / 255) + (((dst >> sh) & 255) * inv + 127) / 255) << sh;
	out |= (a + (((dst >> 24) & 255) * inv + 127) / 255) << 24;
	return out;
}

void vk_clear(struct vk_canvas *c)
{
	for (int y = vk_top(c); y < vk_bottom(c); y++) memset(vk_row(c, y), 0, (size_t)c->w * 4);
}

void vk_fill(struct vk_canvas *c, uint32_t col)
{
	for (int y = vk_top(c); y < vk_bottom(c); y++) {
		uint32_t *row = vk_row(c, y);
		for (int x = 0; x < c->w; x++) row[x] = col;
	}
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
	float d = hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - r;
	return clampf(0.5f - d, 0, 1);
}

/* Draw the rounded rectangle in `col` (its alpha times the coverage); with `ring` > 0 only what is NOT inside the same
   shape made `ring` smaller on every side (the border). */
static void rr_draw(struct vk_canvas *c, float x, float y, float w, float h, float r, float ring, uint32_t col, int soft)
{
	if (w <= 0 || h <= 0) return;
	float hx = w / 2, hy = h / 2, cx = x + hx, cy = y + hy;
	r = clampf(r, 0, fminf(hx, hy));
	float ihx = hx - ring, ihy = hy - ring, ir = fmaxf(r - ring, 0);
	int x0 = imax(0, (int)floorf(x)), x1 = imin(c->w, (int)ceilf(x + w));
	int y0 = imax(vk_top(c), (int)floorf(y)), y1 = imin(vk_bottom(c), (int)ceilf(y + h));
	for (int py = y0; py < y1; py++) {
		uint32_t *row = vk_row(c, py);
		float dy = fabsf((float)py + 0.5f - cy);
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
			if (px >= fa && px <= fb) {
				/* Solid spans need neither distance checks nor alpha blending. */
				if ((col >> 24) == 255) {
					for (int i = px; i <= fb; i++) row[i] = col;
					px = fb;
				} else row[px] = vk_blend(row[px], col, 255);
				continue;
			}
			if (px >= sa && px <= sb) { px = sb; continue; }
			float cov = rr_cover(px, py, cx, cy, hx, hy, r, soft);
			if (ring > 0) cov -= (ihx > 0 && ihy > 0) ? rr_cover(px, py, cx, cy, ihx, ihy, ir, soft) : 0;
			if (cov > 0) row[px] = vk_blend(row[px], col, (unsigned)(cov * 255.0f + 0.5f));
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

void vk_circle(struct vk_canvas *c, float cx, float cy, float r, uint32_t col)
{
	int x0 = imax(0, (int)floorf(cx - r - 1)), x1 = imin(c->w, (int)ceilf(cx + r + 1));
	int y0 = imax(vk_top(c), (int)floorf(cy - r - 1)), y1 = imin(vk_bottom(c), (int)ceilf(cy + r + 1));
	for (int py = y0; py < y1; py++) {
		uint32_t *row = vk_row(c, py);
		for (int px = x0; px < x1; px++) {
			float d = hypotf((float)px + 0.5f - cx, (float)py + 0.5f - cy) - r;
			float cov = clampf(0.5f - d, 0, 1);
			if (cov > 0) row[px] = vk_blend(row[px], col, (unsigned)(cov * 255.0f + 0.5f));
		}
	}
}

void vk_line(struct vk_canvas *c, float x0, float y0, float x1, float y1, float thick, uint32_t col)
{
	float hw = thick / 2;
	int bx0 = imax(0, (int)floorf(fminf(x0, x1) - hw - 1)), bx1 = imin(c->w, (int)ceilf(fmaxf(x0, x1) + hw + 1));
	int by0 = imax(vk_top(c), (int)floorf(fminf(y0, y1) - hw - 1)), by1 = imin(vk_bottom(c), (int)ceilf(fmaxf(y0, y1) + hw + 1));
	float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
	for (int py = by0; py < by1; py++) {
		uint32_t *row = vk_row(c, py);
		for (int px = bx0; px < bx1; px++) {
			float qx = (float)px + 0.5f - x0, qy = (float)py + 0.5f - y0;
			float t = len2 > 0 ? clampf((qx * dx + qy * dy) / len2, 0, 1) : 0;
			float d = hypotf(qx - t * dx, qy - t * dy) - hw;
			float cov = clampf(0.5f - d, 0, 1);
			if (cov > 0) row[px] = vk_blend(row[px], col, (unsigned)(cov * 255.0f + 0.5f));
		}
	}
}

void vk_mask(struct vk_canvas *c, const uint8_t *cov, int w, int h, int x, int y, uint32_t col)
{
	int top = vk_top(c), bot = vk_bottom(c);
	for (int j = 0; j < h; j++) {
		int py = y + j;
		if (py < top || py >= bot) continue;
		uint32_t *row = vk_row(c, py);
		for (int i = 0; i < w; i++) {
			int px = x + i;
			unsigned a = cov[(size_t)j * (size_t)w + (size_t)i];
			if (a && px >= 0 && px < c->w) row[px] = vk_blend(row[px], col, a);
		}
	}
}

void vk_blit(struct vk_canvas *dst, const struct vk_canvas *src, int x, int y)
{
	int top = vk_top(dst), bot = vk_bottom(dst);
	for (int j = 0; j < src->h; j++) {
		int py = y + j;
		if (py < top || py >= bot) continue;
		const uint32_t *s = vk_row(src, j);
		uint32_t *row = vk_row(dst, py);
		for (int i = 0; i < src->w; i++) {
			int px = x + i;
			if (px < 0 || px >= dst->w) continue;
			uint32_t p = s[i];
			unsigned sa = p >> 24;
			if (!sa) continue;
			if (sa == 255) { row[px] = p; continue; }
			unsigned inv = 255 - sa;
			uint32_t d = row[px], out = 0;
			for (int sh = 0; sh <= 24; sh += 8)
				out |= (((p >> sh) & 255) + (((d >> sh) & 255) * inv + 127) / 255) << sh;
			row[px] = out;
		}
	}
}
