/* Rectangles and damage regions: the parts of the screen that changed and
   must be drawn and sent to the display again. A region is a short list of
   rectangles; if there are too many, the two whose joining adds the least
   area are joined (before 2026-12-06 all of them collapsed into their bounding
   box: the clock in one corner and a caret in the other made nearly the whole
   screen; desktop review item 8). Rectangles that touch are merged where that
   costs no more than drawing them one by one (until 2026-12-27 always: a
   column that met a bar became the whole window). So they may overlap. */
#ifndef VCOMP_REGION_H
#define VCOMP_REGION_H

struct rect { int x, y, w, h; };

#define REGION_MAX 8
#define REGION_PASS 131072        /* what one more part costs, in pixels: about 28 us (Lunar Lake, Power Saver, two windows) */
struct region { struct rect r[REGION_MAX]; int n; };

static inline int rect_empty(struct rect a) { return a.w <= 0 || a.h <= 0; }

static inline struct rect rect_union(struct rect a, struct rect b)
{
	int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
	int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
	int y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
	return (struct rect){ x0, y0, x1 - x0, y1 - y0 };
}

static inline struct rect rect_intersect(struct rect a, struct rect b)
{
	int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
	int x1 = a.x + a.w < b.x + b.w ? a.x + a.w : b.x + b.w;
	int y1 = a.y + a.h < b.y + b.h ? a.y + a.h : b.y + b.h;
	return (struct rect){ x0, y0, x1 > x0 ? x1 - x0 : 0, y1 > y0 ? y1 - y0 : 0 };
}

/* Overlapping or sharing an edge. */
static inline int rect_touch(struct rect a, struct rect b)
{
	return a.x <= b.x + b.w && b.x <= a.x + a.w && a.y <= b.y + b.h && b.y <= a.y + a.h;
}

static inline struct rect rect_clip(struct rect a, int w, int h)
{
	if (a.x < 0) { a.w += a.x; a.x = 0; }
	if (a.y < 0) { a.h += a.y; a.y = 0; }
	if (a.x + a.w > w) a.w = w - a.x;
	if (a.y + a.h > h) a.h = h - a.y;
	if (a.w < 0) a.w = 0;
	if (a.h < 0) a.h = 0;
	return a;
}

static inline void region_clear(struct region *g) { g->n = 0; }

static inline long rect_area(struct rect a) { return rect_empty(a) ? 0 : (long)a.w * a.h; }

/* The two rectangles whose joining adds the least area, joined (n > 1). */
static inline void region_join_closest(struct region *g)
{
	int bi = 0, bj = 1;
	long best = 0;
	for (int i = 0; i < g->n; i++)
		for (int j = i + 1; j < g->n; j++) {
			long waste = rect_area(rect_union(g->r[i], g->r[j])) - rect_area(g->r[i]) - rect_area(g->r[j]);
			if ((i == 0 && j == 1) || waste < best) { best = waste; bi = i; bj = j; }
		}
	g->r[bi] = rect_union(g->r[bi], g->r[bj]);
	g->r[bj] = g->r[--g->n];
}

static inline void region_merge_touching(struct region *g)
{
	for (int merged = 1; merged;) {      /* merge until nothing touches */
		merged = 0;
		for (int i = 0; i < g->n && !merged; i++)
			for (int j = i + 1; j < g->n && !merged; j++)
				if (rect_touch(g->r[i], g->r[j]) &&
				    rect_area(rect_union(g->r[i], g->r[j])) <= rect_area(g->r[i]) + rect_area(g->r[j]) + REGION_PASS) {
					g->r[i] = rect_union(g->r[i], g->r[j]);
					g->r[j] = g->r[--g->n];
					merged = 1;
				}
	}
}

static inline void region_add(struct region *g, struct rect a)
{
	if (rect_empty(a)) return;
	g->r[g->n++] = a;                    /* n stays below REGION_MAX between calls */
	if (g->n == REGION_MAX) region_join_closest(g);
	region_merge_touching(g);
}

/* At most `max` rectangles (max >= 1), still covering all of it. */
static inline void region_reduce(struct region *g, int max)
{
	if (g->n <= max) return;
	while (g->n > max) region_join_closest(g);
	region_merge_touching(g);
}

static inline void region_add_region(struct region *g, const struct region *o)
{
	for (int i = 0; i < o->n; i++) region_add(g, o->r[i]);
}

#endif
