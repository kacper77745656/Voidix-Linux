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

/* ---- the pointer arrow ---- */

/* Logical shape, tip at (0,0). */
static const float arrow[][2] = { { 0, 0 }, { 0, 16.5f }, { 3.9f, 12.9f }, { 6.6f, 19.3f },
                                  { 9.1f, 18.2f }, { 6.4f, 12.0f }, { 11.6f, 12.0f } };
#define NA 7
#define OUTLINE 1.0f

static int inside(float x, float y)
{
	int in = 0;
	for (int i = 0, j = NA - 1; i < NA; j = i++)
		if ((arrow[i][1] > y) != (arrow[j][1] > y) &&
		    x < (arrow[j][0] - arrow[i][0]) * (y - arrow[i][1]) / (arrow[j][1] - arrow[i][1]) + arrow[i][0])
			in = !in;
	return in;
}

static float edge_dist(float x, float y)
{
	float best = 1e9f;
	for (int i = 0, j = NA - 1; i < NA; j = i++) {
		float ex = arrow[i][0] - arrow[j][0], ey = arrow[i][1] - arrow[j][1];
		float t = ((x - arrow[j][0]) * ex + (y - arrow[j][1]) * ey) / (ex * ex + ey * ey);
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		float dx = x - (arrow[j][0] + t * ex), dy = y - (arrow[j][1] + t * ey);
		float d = sqrtf(dx * dx + dy * dy);
		if (d < best) best = d;
	}
	return best;
}

void sprite_arrow(struct sprite *s, int scale)
{
	int pad = (int)ceilf(OUTLINE * scale) + 1;
	s->w = (int)ceilf(11.6f * scale) + 2 * pad;
	s->h = (int)ceilf(19.3f * scale) + 2 * pad;
	s->hot_x = s->hot_y = pad;
	s->argb = calloc((size_t)s->w * s->h, 4);
	for (int y = 0; y < s->h; y++)
		for (int x = 0; x < s->w; x++) {
			int fill = 0, line = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					float fx = (x - pad + (sx + 0.5f) / 4) / scale, fy = (y - pad + (sy + 0.5f) / 4) / scale;
					if (inside(fx, fy)) fill++;
					else if (edge_dist(fx, fy) <= OUTLINE) line++;
				}
			int n = fill + line;
			if (!n) continue;
			uint32_t v = (255 * fill + 16 * line) / n;      /* white fill, near-black outline */
			uint32_t a = (n * 255 + 8) / 16;
			s->argb[(size_t)y * s->w + x] = a << 24 | v << 16 | v << 8 | v;
		}
}

void sprite_free(struct sprite *s)
{
	free(s->argb);
	memset(s, 0, sizeof *s);
}
