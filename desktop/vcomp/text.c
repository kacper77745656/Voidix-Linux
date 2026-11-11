/* Text drawing: see text.h. No hinting (the screen is 2880 x 1800, letters are
   26 pixels tall and smooth), grey-scale smoothing, letter positions from HarfBuzz
   rounded to whole pixels. */
#define _GNU_SOURCE
#include "text.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SIZES 64                 /* different (style, size) pairs kept at once; the oldest is dropped when full */
#define GLYPHS 1024                  /* glyph pictures kept per size (direct mapped) */
#define MAX_BYTES 512                /* the most of a line that is ever looked at */
#define ELLIPSIS "\xe2\x80\xa6"

struct glyph { uint32_t id; int valid; int left, top, w, h; uint8_t *cov; };

struct sized {
	int weight, px;
	FT_Face face;
	hb_font_t *hb;
	struct glyph cache[GLYPHS];
};

struct text {
	FT_Library ft;
	char *path[4];                   /* Regular, SemiBold, Italic, SemiBold Italic (the italic ones may be missing) */
	struct sized *sz[MAX_SIZES];
	int nsz;
	hb_buffer_t *buf;
};

struct text *text_open(const char *font_dir)
{
	static const char *const files[4] = { "Inter-Regular.ttf", "Inter-SemiBold.ttf", "Inter-Italic.ttf", "Inter-SemiBoldItalic.ttf" };
	struct text *t = calloc(1, sizeof *t);
	if (!t) return NULL;
	if (FT_Init_FreeType(&t->ft)) { free(t); return NULL; }
	for (int i = 0; i < 4; i++) {
		size_t n = strlen(font_dir) + strlen(files[i]) + 2;
		char *path = malloc(n);
		if (!path) { text_close(t); return NULL; }
		snprintf(path, n, "%s/%s", font_dir, files[i]);
		FT_Face probe;                                   /* a check now, so a missing file is found at start-up */
		if (FT_New_Face(t->ft, path, 0, &probe)) {
			free(path);
			if (i < 2) {                                 /* the upright faces are needed, the italic ones are not */
				fprintf(stderr, "vcomp: cannot load the font %s/%s\n", font_dir, files[i]);
				text_close(t);
				return NULL;
			}
			continue;
		}
		FT_Done_Face(probe);
		t->path[i] = path;
	}
	t->buf = hb_buffer_create();
	if (!t->buf) { text_close(t); return NULL; }
	return t;
}

void text_close(struct text *t)
{
	if (!t) return;
	for (int i = 0; i < t->nsz; i++) {
		struct sized *s = t->sz[i];
		for (int g = 0; g < GLYPHS; g++) free(s->cache[g].cov);
		hb_font_destroy(s->hb);
		FT_Done_Face(s->face);
		free(s);
	}
	if (t->buf) hb_buffer_destroy(t->buf);
	for (int i = 0; i < 4; i++) free(t->path[i]);
	if (t->ft) FT_Done_FreeType(t->ft);
	free(t);
}

/* `style` is TEXT_REGULAR or TEXT_SEMIBOLD, plus TEXT_ITALIC if wanted (upright if there is no italic file). */
static struct sized *get_sized(struct text *t, int style, int px)
{
	style &= TEXT_SEMIBOLD | TEXT_ITALIC;
	if (!t->path[style]) style &= TEXT_SEMIBOLD;
	for (int i = 0; i < t->nsz; i++)
		if (t->sz[i]->weight == style && t->sz[i]->px == px) return t->sz[i];
	if (px < 1 || px > 400) return NULL;
	if (t->nsz == MAX_SIZES) {                           /* full: drop the oldest */
		struct sized *o = t->sz[0];
		for (int g = 0; g < GLYPHS; g++) free(o->cache[g].cov);
		hb_font_destroy(o->hb);
		FT_Done_Face(o->face);
		free(o);
		memmove(t->sz, t->sz + 1, (MAX_SIZES - 1) * sizeof t->sz[0]);
		t->nsz--;
	}
	struct sized *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	if (FT_New_Face(t->ft, t->path[style], 0, &s->face) || FT_Set_Pixel_Sizes(s->face, 0, (FT_UInt)px)) {
		if (s->face) FT_Done_Face(s->face);
		free(s);
		return NULL;
	}
	s->hb = hb_ft_font_create_referenced(s->face);
	if (!s->hb) { FT_Done_Face(s->face); free(s); return NULL; }
	hb_ft_font_set_load_flags(s->hb, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP);
	s->weight = style; s->px = px;
	t->sz[t->nsz++] = s;
	return s;
}

/* Shape one line; the glyphs and their advances (in pixels, 26.6) are left in t->buf. */
static int shape(struct text *t, struct sized *s, const char *utf8, unsigned *n, hb_glyph_info_t **info, hb_glyph_position_t **pos)
{
	size_t len = strnlen(utf8, MAX_BYTES);
	hb_buffer_clear_contents(t->buf);
	hb_buffer_add_utf8(t->buf, utf8, (int)len, 0, (int)len);
	hb_buffer_guess_segment_properties(t->buf);
	hb_shape(s->hb, t->buf, NULL, 0);
	*info = hb_buffer_get_glyph_infos(t->buf, n);
	*pos = hb_buffer_get_glyph_positions(t->buf, NULL);
	return *info && *pos ? 0 : -1;
}

int text_width(struct text *t, int weight, int px, const char *utf8)
{
	struct sized *s = get_sized(t, weight, px);
	unsigned n;
	hb_glyph_info_t *info;
	hb_glyph_position_t *pos;
	if (!s || shape(t, s, utf8, &n, &info, &pos)) return 0;
	long w = 0;
	for (unsigned i = 0; i < n; i++) w += pos[i].x_advance;
	return (int)((w + 32) >> 6);
}

void text_metrics(struct text *t, int weight, int px, int *ascent, int *descent)
{
	struct sized *s = get_sized(t, weight, px);
	if (!s) { *ascent = px; *descent = px / 4; return; }
	*ascent = (int)(s->face->size->metrics.ascender >> 6);
	*descent = (int)(-s->face->size->metrics.descender >> 6);
}

int text_baseline(struct text *t, int weight, int px, int box_h)
{
	struct sized *s = get_sized(t, weight, px);
	if (!s) return box_h / 2;
	int asc = (int)(s->face->size->metrics.ascender >> 6), desc = (int)(-s->face->size->metrics.descender >> 6);
	return (box_h - (asc + desc)) / 2 + asc;
}

static struct glyph *get_glyph(struct sized *s, uint32_t id)
{
	struct glyph *g = &s->cache[id % GLYPHS];
	if (g->valid && g->id == id) return g;
	free(g->cov);
	memset(g, 0, sizeof *g);
	g->id = id;
	g->valid = 1;
	if (FT_Load_Glyph(s->face, id, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP) || FT_Render_Glyph(s->face->glyph, FT_RENDER_MODE_NORMAL)) return g;
	FT_Bitmap *b = &s->face->glyph->bitmap;
	if (b->pixel_mode != FT_PIXEL_MODE_GRAY || !b->width || !b->rows) return g;
	g->cov = malloc((size_t)b->width * b->rows);
	if (!g->cov) return g;
	for (unsigned y = 0; y < b->rows; y++) memcpy(g->cov + (size_t)y * b->width, b->buffer + (size_t)y * (unsigned)b->pitch, b->width);
	g->w = (int)b->width; g->h = (int)b->rows;
	g->left = s->face->glyph->bitmap_left; g->top = s->face->glyph->bitmap_top;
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

/* The same into a picture with transparency (premultiplied 0xAARRGGBB, `w` x `h` pixels, `stride` pixels from row to row). */
static void blit_glyph_argb(uint32_t *pix, int w, int h, int stride, const struct glyph *g, int x, int baseline, uint32_t rgb, unsigned alpha, struct rect clip)
{
	if (!g->cov) return;
	int x0 = x + g->left, y0 = baseline - g->top;
	for (int j = 0; j < g->h; j++) {
		int y = y0 + j;
		if (y < clip.y || y >= clip.y + clip.h || y < 0 || y >= h) continue;
		uint32_t *row = pix + (size_t)y * (size_t)stride;
		for (int i = 0; i < g->w; i++) {
			int px = x0 + i;
			unsigned cov = g->cov[(size_t)j * g->w + i];
			if (!cov || px < clip.x || px >= clip.x + clip.w || px < 0 || px >= w) continue;
			unsigned a = (cov * alpha + 127) / 255, inv = 255 - a;
			uint32_t d = row[px];
			uint32_t out = 0;
			for (int sh = 0; sh <= 16; sh += 8)
				out |= (((((rgb >> sh) & 255) * a + 127) / 255) + (((d >> sh) & 255) * inv + 127) / 255) << sh;
			out |= (a + (((d >> 24) & 255) * inv + 127) / 255) << 24;
			row[px] = out;
		}
	}
}

struct run { uint32_t id; long adv, xo, yo; };

/* Shape a line into at most `max` glyph records; returns how many (0 on failure). */
static unsigned shape_run(struct text *t, struct sized *s, const char *utf8, struct run *out, unsigned max)
{
	unsigned n;
	hb_glyph_info_t *info;
	hb_glyph_position_t *pos;
	if (shape(t, s, utf8, &n, &info, &pos)) return 0;
	if (n > max) n = max;
	for (unsigned i = 0; i < n; i++)
		out[i] = (struct run){ info[i].codepoint, pos[i].x_advance, pos[i].x_offset, pos[i].y_offset };
	return n;
}

/* One worker for both targets: `c` (opaque picture) or `pix` (picture with transparency), exactly one of them. */
static int draw_line(struct text *t, struct canvas *c, uint32_t *pix, int pw, int ph, int ps, unsigned alpha, int weight, int px, int x,
                     int baseline, const char *utf8, uint32_t rgb, struct rect clip, int maxw)
{
	struct sized *s = get_sized(t, weight, px);
	if (!s || maxw <= 0) return 0;
	clip = rect_clip(clip, c ? c->w : pw, c ? c->h : ph);
	struct run line[MAX_BYTES + 1], ell;
	unsigned n = shape_run(t, s, utf8, line, MAX_BYTES);
	long total = 0;
	for (unsigned i = 0; i < n; i++) total += line[i].adv;
	long limit = (long)maxw << 6;
	int cut = total > limit;
	if (cut) {                           /* too wide: keep the letters that fit together with "..." */
		if (shape_run(t, s, ELLIPSIS, &ell, 1) != 1) return 0;
		long w = ell.adv;
		unsigned keep = 0;
		while (keep < n && w + line[keep].adv <= limit) { w += line[keep].adv; keep++; }
		n = keep;
	}
	long pen = 0;
	for (unsigned i = 0; i < n; i++) {
		struct glyph *g = get_glyph(s, line[i].id);
		int gx = x + (int)((pen + line[i].xo + 32) >> 6), gy = baseline - (int)(line[i].yo >> 6);
		if (c) blit_glyph(c, g, gx, gy, rgb, clip); else blit_glyph_argb(pix, pw, ph, ps, g, gx, gy, rgb, alpha, clip);
		pen += line[i].adv;
	}
	if (cut) {
		struct glyph *g = get_glyph(s, ell.id);
		int gx = x + (int)((pen + 32) >> 6);
		if (c) blit_glyph(c, g, gx, baseline, rgb, clip); else blit_glyph_argb(pix, pw, ph, ps, g, gx, baseline, rgb, alpha, clip);
		pen += ell.adv;
	}
	return (int)((pen + 32) >> 6);
}

unsigned text_layout(struct text *t, int weight, int px, int x, int baseline, const char *utf8, int maxw,
                     struct text_pos *out, unsigned max, int *width)
{
	*width = 0;
	struct sized *s = get_sized(t, weight, px);
	if (!s || maxw <= 0) return 0;
	struct run line[MAX_BYTES + 1], ell;
	unsigned n = shape_run(t, s, utf8, line, MAX_BYTES);
	long total = 0;
	for (unsigned i = 0; i < n; i++) total += line[i].adv;
	long limit = (long)maxw << 6;
	int cut = total > limit;
	if (cut) {                           /* too wide: keep the letters that fit together with "..." */
		if (shape_run(t, s, ELLIPSIS, &ell, 1) != 1) return 0;
		long w = ell.adv;
		unsigned keep = 0;
		while (keep < n && w + line[keep].adv <= limit) { w += line[keep].adv; keep++; }
		n = keep;
	}
	unsigned k = 0;
	long pen = 0;
	for (unsigned i = 0; i < n && k < max; i++) {
		out[k++] = (struct text_pos){ line[i].id, x + (int)((pen + line[i].xo + 32) >> 6), baseline - (int)(line[i].yo >> 6) };
		pen += line[i].adv;
	}
	if (cut && k < max) {
		out[k++] = (struct text_pos){ ell.id, x + (int)((pen + 32) >> 6), baseline };
		pen += ell.adv;
	}
	*width = (int)((pen + 32) >> 6);
	return k;
}

const uint8_t *text_glyph_bitmap(struct text *t, int weight, int px, uint32_t id, int *w, int *h, int *left, int *top)
{
	*w = *h = *left = *top = 0;
	struct sized *s = get_sized(t, weight, px);
	if (!s) return NULL;
	struct glyph *g = get_glyph(s, id);
	if (!g->cov) return NULL;
	*w = g->w; *h = g->h; *left = g->left; *top = g->top;
	return g->cov;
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
