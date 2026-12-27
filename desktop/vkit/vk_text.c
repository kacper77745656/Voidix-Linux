/* Text for the shell: the compositor's own text code (vcomp/text.c: HarfBuzz shapes, FreeType draws, only our Inter files),
   drawn into a picture with transparency. See vk.h. */
#include "vk.h"
#include "vk_page.h"
#include "text.h"
#include <stdlib.h>
#include <string.h>

struct vk_font { struct text *t; };

struct vk_font *vk_font_open(const char *dir)
{
	struct vk_font *f = malloc(sizeof *f);
	if (!f) return NULL;
	f->t = text_open(dir);
	if (!f->t) { free(f); return NULL; }
	return f;
}

void vk_font_close(struct vk_font *f)
{
	if (!f) return;
	text_close(f->t);
	free(f);
}

/* A line's number, made of its words, style and size, and its width. Every picture places the same words again, so the widths
   are kept by that number (16 KB; shaping a line takes a hundred times as long as finding it here). */
struct line { uint64_t n; int w; };

static struct line line_of(struct vk_font *f, int wt, int px, const char *utf8, int maxw)
{
	static struct line kept[1024];
	struct line l = { vk_mix(vk_number((uintptr_t)f, utf8, strlen(utf8)), vk_two(px, wt)), 0 };
	if (maxw >= 0) l.n = vk_mix(l.n, (uint64_t)maxw + 1);
	struct line *k = &kept[l.n >> 54];
	if (k->n != l.n) {
		l.w = maxw < 0 ? text_width(f->t, wt, px, utf8)
		    : text_draw_argb(f->t, NULL, 0, 0, 0, wt, px, 0, 0, utf8, 0, (struct rect){ 0, 0, 0, 0 }, maxw);      /* (cut with "...": nothing is drawn) */
		*k = l;
	}
	return *k;
}

int vk_text_width(struct vk_font *f, int weight, int px, const char *utf8)
{
	return line_of(f, weight & (VK_SEMIBOLD | VK_ITALIC), px, utf8, -1).w;
}

/* A line in a page (vk_page.h), inside clip. */
static int page_line(struct vk_canvas *c, struct vk_font *f, int wt, int px, int x, int base, const char *utf8, uint32_t col, struct vk_clip clip, int maxw)
{
	if (maxw <= 0) return 0;
	struct line l = line_of(f, wt, px, utf8, -1);
	if (l.w > maxw) l = line_of(f, wt, px, utf8, maxw);
	/* Every pixel a letter can touch: how far those of Inter reach outside their place (marks on letters further). */
	int side = px * 3 / 10 + 1, up = px * 9 / 8 + 1, down = px / 3 + 2;
	for (const char *s = utf8; *s; s++) if (*s & 0x80) { side = px * 4 / 3 + 1; up = 2 * px; down = px; break; }
	struct vk_clip b = { x - side, base - up, x + l.w + side, base + down }, in = vk_cut(b, clip), k;
	if (in.x0 != b.x0 || in.x1 != b.x1) l.n = vk_mix(l.n, vk_two(in.x0 - x, in.x1 - x));
	if (in.y0 != b.y0 || in.y1 != b.y1) l.n = vk_mix(l.n, vk_two(in.y0 - base, in.y1 - base));
	if (vk_note(c, vk_mix(l.n, 9), in, (struct vk_clip){ 0 }, col)) return l.w;
	for (int i = 0; vk_next(c, &i, in, &k);)
		text_draw_argb(f->t, c->pix, c->w, c->h, c->stride ? c->stride : c->w, wt, px, x, base, utf8, col, (struct rect){ k.x0, k.y0, k.x1 - k.x0, k.y1 - k.y0 }, maxw);
	return l.w;
}

int vk_text(struct vk_canvas *c, struct vk_font *f, int weight, int px, int x, int top, int box_h, const char *utf8,
            uint32_t col, int maxw)
{
	int wt = weight & (VK_SEMIBOLD | VK_ITALIC);
	int base = top + text_baseline(f->t, wt, px, box_h);
	if (c->page) return page_line(c, f, wt, px, x, base, utf8, col, (struct vk_clip){ 0, vk_top(c), c->w, vk_bottom(c) }, maxw);
	struct rect clip = { 0, vk_top(c), c->w, vk_bottom(c) - vk_top(c) };
	return text_draw_argb(f->t, c->pix, c->w, c->h, c->stride ? c->stride : c->w, wt, px, x, base, utf8, col, clip, maxw);
}

int vk_text_at(struct vk_canvas *c, struct vk_font *f, int weight, int px, int x, int baseline, const char *utf8,
               uint32_t col, int clip_x, int clip_y, int clip_w, int clip_h)
{
	int wt = weight & (VK_SEMIBOLD | VK_ITALIC), y0 = clip_y > vk_top(c) ? clip_y : vk_top(c), y1 = clip_y + clip_h < vk_bottom(c) ? clip_y + clip_h : vk_bottom(c);
	if (c->page) return page_line(c, f, wt, px, x, baseline, utf8, col, (struct vk_clip){ clip_x, y0, clip_x + clip_w, y1 }, 1 << 20);
	struct rect clip = { clip_x, y0, clip_w, y1 > y0 ? y1 - y0 : 0 };
	return text_draw_argb(f->t, c->pix, c->w, c->h, c->stride ? c->stride : c->w, wt, px, x, baseline, utf8, col, clip, 1 << 20);
}

void vk_text_metrics(struct vk_font *f, int weight, int px, int *ascent, int *descent)
{
	text_metrics(f->t, weight & (VK_SEMIBOLD | VK_ITALIC), px, ascent, descent);
}
