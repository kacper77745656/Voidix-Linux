/* Text drawing: see text.h. Our own font code (ttf.c) reads the font files, places the letters and draws them: no hinting
   (the screen is 2880 x 1800, letters are 26 pixels tall and smooth), grey-scale smoothing, letter positions rounded to
   whole pixels. Each of the four files is mapped once (shared with every program that maps it); each size keeps the
   pictures of the glyphs it drew in a table that grows as glyphs come (desktop review, 2026-12-06: FreeType opened the
   file again and made a 32 KB table for every size). */
#define _GNU_SOURCE
#include "text.h"
#include "ttf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIZES 64                 /* different (style, size) pairs kept at once; the oldest is dropped when full */
#define MAX_BYTES 512                /* the most of a line that is ever looked at */
#define ELLIPSIS "\xe2\x80\xa6"

struct glyph { uint32_t key; int16_t left, top; uint16_t w, h; uint8_t *cov; };   /* key: glyph + 1 (0: a free slot) */

struct sized {
	int style, px, ascent, descent;
	unsigned n, cap;                 /* glyphs kept; slots (a power of two, or 0) */
	struct glyph *g;
};

struct text {
	struct ttf font[4];              /* Regular, SemiBold, Italic, SemiBold Italic (the italic ones may be missing) */
	int have[4];
	struct sized *sz[MAX_SIZES];
	int nsz;
	uint8_t *last;                   /* text_glyph_bitmap's picture (not kept: the compositor has it on the GPU) */
};

static void drop_sized(struct sized *s)
{
	for (unsigned i = 0; i < s->cap; i++) free(s->g[i].cov);
	free(s->g);
	free(s);
}

struct text *text_open(const char *font_dir)
{
	static const char *const files[4] = { "Inter-Regular.ttf", "Inter-SemiBold.ttf", "Inter-Italic.ttf", "Inter-SemiBoldItalic.ttf" };
	struct text *t = calloc(1, sizeof *t);
	if (!t) return NULL;
	for (int i = 0; i < 4; i++) {
		char path[4096];
		snprintf(path, sizeof path, "%s/%s", font_dir, files[i]);
		t->have[i] = !ttf_open(&t->font[i], path);
		if (!t->have[i] && i < 2) {                     /* the upright faces are needed, the italic ones are not */
			fprintf(stderr, "vcomp: cannot load the font %s/%s\n", font_dir, files[i]);
			text_close(t);
			return NULL;
		}
	}
	return t;
}

void text_close(struct text *t)
{
	if (!t) return;
	for (int i = 0; i < t->nsz; i++) drop_sized(t->sz[i]);
	for (int i = 0; i < 4; i++) if (t->have[i]) ttf_close(&t->font[i]);
	free(t->last);
	free(t);
}

/* `style` is TEXT_REGULAR or TEXT_SEMIBOLD, plus TEXT_ITALIC if wanted (upright if there is no italic file). */
static struct sized *get_sized(struct text *t, int style, int px)
{
	style &= TEXT_SEMIBOLD | TEXT_ITALIC;
	if (!t->have[style]) style &= TEXT_SEMIBOLD;
	for (int i = 0; i < t->nsz; i++)
		if (t->sz[i]->style == style && t->sz[i]->px == px) return t->sz[i];
	if (px < 1 || px > 400) return NULL;
	if (t->nsz == MAX_SIZES) {                           /* full: drop the oldest */
		drop_sized(t->sz[0]);
		memmove(t->sz, t->sz + 1, (MAX_SIZES - 1) * sizeof t->sz[0]);
		t->nsz--;
	}
	struct sized *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	s->style = style;
	s->px = px;
	ttf_metrics(&t->font[style], px, &s->ascent, &s->descent);
	t->sz[t->nsz++] = s;
	return s;
}

/* Shape one line into at most `max` glyphs. */
static unsigned shape(struct text *t, struct sized *s, const char *utf8, struct ttf_glyph *out, unsigned max)
{
	return ttf_shape(&t->font[s->style], s->px, utf8, strnlen(utf8, MAX_BYTES), out, max);
}

int text_width(struct text *t, int weight, int px, const char *utf8)
{
	struct sized *s = get_sized(t, weight, px);
	struct ttf_glyph line[MAX_BYTES];
	if (!s) return 0;
	unsigned n = shape(t, s, utf8, line, MAX_BYTES);
	long w = 0;
	for (unsigned i = 0; i < n; i++) w += line[i].adv;
	return (int)((w + 32) >> 6);
}

void text_metrics(struct text *t, int weight, int px, int *ascent, int *descent)
{
	struct sized *s = get_sized(t, weight, px);
	if (!s) { *ascent = px; *descent = px / 4; return; }
	*ascent = s->ascent;
	*descent = s->descent;
}

int text_baseline(struct text *t, int weight, int px, int box_h)
{
	struct sized *s = get_sized(t, weight, px);
	if (!s) return box_h / 2;
	return (box_h - (s->ascent + s->descent)) / 2 + s->ascent;
}

static const struct glyph no_glyph;

static struct glyph *slot(struct glyph *g, unsigned cap, unsigned id)
{
	for (unsigned h = id & (cap - 1);; h = (h + 1) & (cap - 1))
		if (!g[h].key || g[h].key == id + 1) return &g[h];
}

/* The picture of a glyph at this size, drawn the first time it is wanted. */
static const struct glyph *get_glyph(struct text *t, struct sized *s, unsigned id)
{
	if (s->cap) {
		struct glyph *g = slot(s->g, s->cap, id);
		if (g->key) return g;
	}
	if ((s->n + 1) * 4 > s->cap * 3) {                   /* more than 3/4 full: twice the slots */
		unsigned cap = s->cap ? s->cap * 2 : 32;
		struct glyph *ng = calloc(cap, sizeof *ng);
		if (!ng) return &no_glyph;
		for (unsigned i = 0; i < s->cap; i++)
			if (s->g[i].key) *slot(ng, cap, s->g[i].key - 1) = s->g[i];
		free(s->g);
		s->g = ng;
		s->cap = cap;
	}
	struct glyph *g = slot(s->g, s->cap, id);
	int w, h, left, top;
	g->cov = ttf_render(&t->font[s->style], id, s->px, &w, &h, &left, &top);
	g->key = id + 1;
	g->w = (uint16_t)w; g->h = (uint16_t)h; g->left = (int16_t)left; g->top = (int16_t)top;
	s->n++;
	return g;
}

static void blit_glyph(struct canvas *c, const struct glyph *g, int x, int baseline, uint32_t rgb, struct rect clip)
{
	if (!g->cov) return;
	int x0 = x + g->left, y0 = baseline - g->top;
	for (int j = 0; j < g->h; j++) {
		int y = y0 + j;
		if (y < clip.y || y >= clip.y + clip.h) continue;
		uint32_t *row = c->pix + (size_t)y * c->w;
		for (int i = 0; i < g->w; i++) {
			int px = x0 + i;
			unsigned a = g->cov[(size_t)j * g->w + i];
			if (!a || px < clip.x || px >= clip.x + clip.w) continue;
			row[px] = draw_mix(row[px], rgb, a);
		}
	}
}

typedef uint32_t eight __attribute__((vector_size(32), aligned(4), may_alias));        /* 8 pixels */
typedef uint16_t half8 __attribute__((vector_size(32), aligned(4), may_alias));        /* the same, two channels a number */
typedef uint8_t b8 __attribute__((vector_size(8)));

static inline half8 scale8(half8 v, half8 a)         /* times `a`, divided by 255 to the nearest whole number (as vkit's vk_blend; vcomp has no vkit) */
{
	half8 x = (v & 255) * a + 127, y = (v >> 8) * a + 127;
	return ((x + 1 + (x >> 8)) >> 8) + ((y + 1 + (y >> 8)) & 0xff00);
}

/* A row of a glyph over a row of pixels, eight at a time: where the glyph covers nothing the pixel comes out as it was, so the
   last eight may reach past it; `room`: how many pixels there are to the picture's right edge. */
static void blend_row(uint32_t *row, int room, const uint8_t *cov, int n, uint32_t col, unsigned alpha)
{
	const half8 c = (half8)((eight){ 0 } + col), al = (half8){ 0 } + (uint16_t)alpha;
	for (; n > 0; n -= 8, room -= 8, row += 8, cov += 8) {
		uint64_t some = 0;
		if (n >= 8) memcpy(&some, cov, 8);
		else for (int i = 0; i < n; i++) some |= (uint64_t)cov[i] << 8 * i;      /* (x86: the first byte is the lowest) */
		if (!some) continue;
		b8 v = (b8)some;
		half8 a = (half8)(__builtin_convertvector(v, eight) * 0x10001) * al + 127;
		a = (a + 1 + (a >> 8)) >> 8;
		uint32_t edge[8] = { 0 }, *p = room < 8 ? edge : row;
		if (room < 8) memcpy(edge, row, (size_t)room * 4);
		*(half8 *)p = scale8(c, a) + scale8(*(half8 *)p, 255 - a);
		if (room < 8) memcpy(row, edge, (size_t)room * 4);
	}
}

/* The same into a picture with transparency (premultiplied 0xAARRGGBB, `w` x `h` pixels, `stride` pixels from row to row). */
static void blit_glyph_argb(uint32_t *pix, int w, int h, int stride, const struct glyph *g, int x, int baseline, uint32_t rgb, unsigned alpha, struct rect clip)
{
	if (!g->cov) return;
	int x0 = x + g->left, y0 = baseline - g->top;
	int left = clip.x > 0 ? clip.x : 0, right = clip.x + clip.w < w ? clip.x + clip.w : w;
	int i0 = left > x0 ? left - x0 : 0, i1 = right - x0 < g->w ? right - x0 : g->w;
	int above = clip.y > 0 ? clip.y : 0, below = clip.y + clip.h < h ? clip.y + clip.h : h;
	int j0 = above > y0 ? above - y0 : 0, j1 = below - y0 < g->h ? below - y0 : g->h;
	for (int j = j0; j < j1 && i0 < i1; j++)
		blend_row(pix + (size_t)(y0 + j) * (size_t)stride + x0 + i0, w - x0 - i0, g->cov + (size_t)j * g->w + i0, i1 - i0, rgb | 0xff000000u, alpha);
}

/* The glyphs of one line, cut to `maxw` pixels with "…" (then *ell is the ellipsis glyph and 1 is returned). */
static int layout(struct text *t, struct sized *s, const char *utf8, int maxw, struct ttf_glyph *line, unsigned *n,
                  struct ttf_glyph *ell)
{
	*n = shape(t, s, utf8, line, MAX_BYTES);
	long total = 0;
	for (unsigned i = 0; i < *n; i++) total += line[i].adv;
	long limit = ((long)maxw << 6) + 31;
	if (total <= limit) return 0;
	if (shape(t, s, ELLIPSIS, ell, 1) != 1) { *n = 0; return 0; }   /* too wide: the letters that fit and "..." */
	long w = ell->adv;
	unsigned keep = 0;
	while (keep < *n && w + line[keep].adv <= limit) { w += line[keep].adv; keep++; }
	*n = keep;
	return 1;
}

/* One worker for both targets: `c` (opaque picture) or `pix` (picture with transparency), exactly one of them. */
static int draw_line(struct text *t, struct canvas *c, uint32_t *pix, int pw, int ph, int ps, unsigned alpha, int weight, int px, int x,
                     int baseline, const char *utf8, uint32_t rgb, struct rect clip, int maxw)
{
	struct sized *s = get_sized(t, weight, px);
	if (!s || maxw <= 0) return 0;
	clip = rect_clip(clip, c ? c->w : pw, c ? c->h : ph);
	struct ttf_glyph line[MAX_BYTES], ell;
	unsigned n;
	int cut = layout(t, s, utf8, maxw, line, &n, &ell);
	long pen = 0;
	for (unsigned i = 0; i <= n; i++) {
		if (i == n && !cut) break;
		const struct ttf_glyph *q = i < n ? &line[i] : &ell;
		const struct glyph *g = get_glyph(t, s, q->id);
		int gx = x + (int)((pen + q->dx + 32) >> 6), gy = baseline - (int)(q->dy >> 6);
		if (c) blit_glyph(c, g, gx, gy, rgb, clip); else blit_glyph_argb(pix, pw, ph, ps, g, gx, gy, rgb, alpha, clip);
		pen += q->adv;
	}
	return (int)((pen + 32) >> 6);
}

unsigned text_layout(struct text *t, int weight, int px, int x, int baseline, const char *utf8, int maxw,
                     struct text_pos *out, unsigned max, int *width)
{
	*width = 0;
	struct sized *s = get_sized(t, weight, px);
	if (!s || maxw <= 0) return 0;
	struct ttf_glyph line[MAX_BYTES], ell;
	unsigned n, k = 0;
	int cut = layout(t, s, utf8, maxw, line, &n, &ell);
	long pen = 0;
	for (unsigned i = 0; i <= n && k < max; i++) {
		if (i == n && !cut) break;
		const struct ttf_glyph *q = i < n ? &line[i] : &ell;
		out[k++] = (struct text_pos){ q->id, x + (int)((pen + q->dx + 32) >> 6), baseline - (int)(q->dy >> 6) };
		pen += q->adv;
	}
	*width = (int)((pen + 32) >> 6);
	return k;
}

const uint8_t *text_glyph_bitmap(struct text *t, int weight, int px, uint32_t id, int *w, int *h, int *left, int *top)
{
	*w = *h = *left = *top = 0;
	struct sized *s = get_sized(t, weight, px);
	if (!s) return NULL;
	free(t->last);
	t->last = ttf_render(&t->font[s->style], id, s->px, w, h, left, top);
	return t->last;
}

int text_draw(struct text *t, struct canvas *c, int weight, int px, int x, int baseline, const char *utf8,
              uint32_t rgb, struct rect clip, int maxw)
{
	return draw_line(t, c, NULL, 0, 0, 0, 255, weight, px, x, baseline, utf8, rgb, clip, maxw);
}

int text_draw_argb(struct text *t, uint32_t *pix, int w, int h, int stride, int weight, int px, int x, int baseline, const char *utf8,
                   uint32_t argb, struct rect clip, int maxw)
{
	return draw_line(t, NULL, pix, w, h, stride, argb >> 24, weight, px, x, baseline, utf8, argb & 0xffffff, clip, maxw);
}
