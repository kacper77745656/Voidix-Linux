/* vk_page: a window's picture, drawn only where it changed (2026-12-26).
 *
 * Our apps draw their whole window with the vk_ calls whenever something may have changed. In a window of 2880 x 1800 every
 * click filled, drew and then read again (vk_dmg.c) 5 million pixels, twice, to find that one button differs. With a page the
 * app's drawing is run first without touching a pixel: each vk_ call only leaves a number, made of all that says how it looks,
 * in the cells of 64 x 64 pixels it reaches. A cell with the number it had in the last picture still looks the same; the others
 * are what changed, and the drawing is run once more, into those alone.
 *
 * A scrolled area (vk_page_area) has cells of its own, which go with what is in it: after a scroll the rows are moved, and only
 * what came in and what lies over the area is drawn.
 *
 * So all that lands in the picture must come through the vk_ calls, or be noted by the code that writes the pixels:
 *     if (c->page && vk_note(c, look, b, (struct vk_clip){ 0 }, 0)) return;
 *     for (int i = 0; vk_next(c, &i, b, &k);) ... only the pixels inside k ...
 * and the app's drawing must give the same picture when it is run again (vwin.h: vwin_page).
 */
#ifndef VK_PAGE_H
#define VK_PAGE_H
#include "vk.h"
#include "vk_dmg.h"

#define VK_CELL_BITS 6               /* cells of 64 x 64 */
#define VK_AREAS 4                   /* scrolled areas with cells of their own; more: they are the window's */
#define VK_PARTS 16                  /* boxes drawn in one picture (vcomp takes 16) */

struct vk_clip { int x0, y0, x1, y1; };                    /* from x0, y0 up to but not x1, y1 */

struct vk_area {
	struct vk_clip r;            /* where it is in the window */
	int off;                     /* a row of the window + off is the row of its content */
	int first, rows;             /* its rows of cells */
	uint64_t *cell;
	int cap;
};

struct vk_notes { uint64_t *cell; struct vk_area area[VK_AREAS]; int nareas; };

struct vk_page {
	int w, h, tw, th;            /* the picture; cells across and down */
	int drawing;                 /* this run draws (0: it only leaves numbers) */
	int known;                   /* `was` is what the picture shows */
	struct vk_notes now, was;
	unsigned char *edge;         /* (work space: the rows where something may begin or end, */
	unsigned char *band;         /* which cells of a band of rows changed, */
	unsigned char *shift;        /* and in which columns of cells moving the rows makes a difference) */
	struct vk_clip part[VK_PARTS];
	int nparts;
};

struct vk_move { struct vk_clip r; int dy; };              /* row y of r shows what row y + dy showed (0: nothing moved) */

struct vk_page *vk_page_new(void);
void vk_page_free(struct vk_page *g);
void vk_page_forget(struct vk_page *g);                    /* the next picture is drawn whole */
void vk_page_forget_box(struct vk_page *g, struct vk_box b);  /* or only this part of it, where something else was drawn */
/* The order for a picture: vk_page_note and a run of the app's drawing on c (again, if the app changed something meanwhile);
   vk_page_changes; if it says so, vk_page_move, and vk_page_draw and one more run; vk_page_end. */
int vk_page_note(struct vk_page *g, struct vk_canvas *c);  /* c: the whole picture. -1: no memory */
/* What is to be drawn (at most max boxes, none of them over another): how many. mv: the area whose rows are to be moved first. */
int vk_page_changes(struct vk_page *g, int can_move, struct vk_box *box, int max, struct vk_move *mv);
void vk_page_move(const struct vk_page *g, const struct vk_canvas *c, const struct vk_move *mv);
void vk_page_draw(struct vk_page *g, struct vk_canvas *c);
int vk_page_end(struct vk_page *g);                        /* 1: the last run drew something else than the one before noted */

/* c, a part of the window's canvas (vk_part_of), shows something longer that is scrolled: its row y is row y + off of it. */
void vk_page_area(struct vk_canvas *c, int off);
struct vk_canvas vk_part_of(const struct vk_canvas *c, struct vk_clip r);

/* A thing drawn on c: `look` is a number made of all that says how it looks except where it is and its colour, b holds every
   pixel it can touch. In `flat` it only lays col over what is there, the same on every pixel (col 0: it leaves that alone).
   1: this run only leaves numbers. */
int vk_note(struct vk_canvas *c, uint64_t look, struct vk_clip b, struct vk_clip flat, uint32_t col);

static inline struct vk_clip vk_cut(struct vk_clip a, struct vk_clip b)
{
	return (struct vk_clip){ a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1 };
}

/* The parts of b, on c, that are to be drawn now: for (int i = 0; vk_next(c, &i, b, &k);) draws what is inside k. */
static inline int vk_next(const struct vk_canvas *c, int *i, struct vk_clip b, struct vk_clip *k)
{
	const struct vk_page *g = c->page;
	b = vk_cut(b, (struct vk_clip){ 0, vk_top(c), c->w, vk_bottom(c) });
	while (*i < (g ? g->nparts : 1)) {
		*k = b;
		if (g) {
			struct vk_clip p = g->part[*i];
			*k = vk_cut(b, (struct vk_clip){ p.x0 - c->page_x, p.y0 - c->page_y, p.x1 - c->page_x, p.y1 - c->page_y });
		}
		++*i;
		if (k->x0 < k->x1 && k->y0 < k->y1) return 1;
	}
	return 0;
}

/* Does anything that lies in rows y0 .. y1 - 1 of c matter in this run? (To leave out what would not be seen.) */
static inline int vk_shows(const struct vk_canvas *c, int y0, int y1)
{
	const struct vk_page *g = c->page;
	if (y1 <= vk_top(c) || y0 >= vk_bottom(c)) return 0;
	if (!g || !g->drawing) return 1;
	for (int i = 0; i < g->nparts; i++) if (y1 + c->page_y > g->part[i].y0 && y0 + c->page_y < g->part[i].y1) return 1;
	return 0;
}

void vk_mask_put(struct vk_canvas *c, const uint8_t *cov, int w, int h, int x, int y, uint32_t col);      /* vk_mask and vk_blit without a number */
void vk_blit_put(struct vk_canvas *dst, const struct vk_canvas *src, int x, int y);

/* Two channels side by side (0x00XX00XX), each times `a` and divided by 255 to the nearest whole number. */
static inline uint32_t vk_fade2(uint32_t v, unsigned a)
{
	v = v * a + 0x7f007f;
	return ((v + 0x10001 + ((v >> 8) & 0xff00ff)) >> 8) & 0xff00ff;
}
/* A premultiplied pixel with a / 255 of its strength. */
static inline uint32_t vk_fade(uint32_t v, unsigned a) { return vk_fade2(v & 0xff00ff, a) | vk_fade2((v >> 8) & 0xff00ff, a) << 8; }

/* Numbers: v mixed into h. */
static inline uint64_t vk_mix(uint64_t h, uint64_t v) { h = (h ^ v) * 0xff51afd7ed558ccdull; return h ^ h >> 29; }
static inline uint64_t vk_two(int a, int b) { return (uint64_t)(uint32_t)a << 32 | (uint32_t)b; }
uint64_t vk_number(uint64_t h, const void *data, size_t n);

#endif
