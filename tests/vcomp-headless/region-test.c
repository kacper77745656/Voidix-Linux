/* (2026-12-06, desktop review item 8) vcomp's damage regions (desktop/vcomp/region.h): a frame draws up to 4 separate parts
   (main.c, frame_clip) instead of one box around everything that changed. Checks, on random changes (1 to 40 rectangles on a
   screen of 2880 x 1800, small ones like a caret and big ones like a window), added one at a time as vcomp does and then
   reduced to 4:
     - never more than REGION_MAX - 1 rectangles kept, never more than 4 after region_reduce;
     - every pixel that changed is inside one of the parts (checked on a grid of every 8th pixel and on every rectangle's
       corners); no part reaches outside the box around all the changes;
     - parts overlap or touch only where the box around both would cost more than drawing them one by one (2026-12-27; before,
       never: whatever touched was joined, and a column that met a bar became the whole window);
   and the case the review named: the clock in the bottom right and a caret in the top left are 2 small parts, not nearly the
   whole screen. Prints how much of the screen the parts cover against one box around everything.
   Usage: cc -O2 -I desktop/vcomp tests/vcomp-headless/region-test.c -o /tmp/.../region-test && /tmp/.../region-test */
#include "region.h"
#include <stdio.h>

static unsigned long long rs = 0x9e3779b97f4a7c15ull;
static unsigned rnd(unsigned n) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return n ? (unsigned)(rs % n) : 0; }

static int pass, fail;
static void check(int ok, const char *what) { if (ok) pass++; else { fail++; if (fail < 10) printf("FAIL %s\n", what); } }

static int inside(const struct region *g, int x, int y)
{
	for (int i = 0; i < g->n; i++)
		if (x >= g->r[i].x && y >= g->r[i].y && x < g->r[i].x + g->r[i].w && y < g->r[i].y + g->r[i].h) return 1;
	return 0;
}

int main(void)
{
	enum { W = 2880, H = 1800 };
	long long parts_area = 0, box_area = 0;
	int over = 0, uncovered = 0, outside = 0, touching = 0, kept = 0;
	for (int round = 0; round < 3000; round++) {
		struct rect in[40];
		int k = 1 + (int)rnd(round % 3 == 0 ? 40 : 4);
		struct region g;
		region_clear(&g);
		for (int i = 0; i < k; i++) {
			int big = rnd(4) == 0, w = 1 + rnd(big ? 1400 : 120), h = 1 + rnd(big ? 900 : 60);
			in[i] = (struct rect){ (int)rnd(W - 1), (int)rnd(H - 1), w, h };
			in[i] = rect_clip(in[i], W, H);
			region_add(&g, in[i]);
			if (g.n > REGION_MAX - 1) kept++;
		}
		region_reduce(&g, 4);
		if (g.n > 4) over++;
		struct rect all = in[0];
		for (int i = 1; i < k; i++) all = rect_union(all, in[i]);
		for (int i = 0; i < g.n; i++) {
			struct rect c = rect_intersect(g.r[i], all);
			if (c.w != g.r[i].w || c.h != g.r[i].h) outside++;
			parts_area += rect_area(g.r[i]);
			for (int j = i + 1; j < g.n; j++)
				if (rect_touch(g.r[i], g.r[j]) && rect_area(rect_union(g.r[i], g.r[j])) <= rect_area(g.r[i]) + rect_area(g.r[j]) + REGION_PASS) touching++;
		}
		box_area += rect_area(all);
		for (int i = 0; i < k; i++) {
			struct rect r = in[i];
			if (rect_empty(r)) continue;
			int cx[2] = { r.x, r.x + r.w - 1 }, cy[2] = { r.y, r.y + r.h - 1 };
			for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) if (!inside(&g, cx[a], cy[b])) uncovered++;
			for (int y = r.y; y < r.y + r.h; y += 8) for (int x = r.x; x < r.x + r.w; x += 8) if (!inside(&g, x, y)) uncovered++;
		}
	}
	check(kept == 0, "never more than REGION_MAX - 1 rectangles kept");
	check(over == 0, "never more than 4 parts after region_reduce");
	check(uncovered == 0, "every changed pixel is inside a part");
	check(outside == 0, "no part reaches outside the box around the changes");
	check(touching == 0, "parts that touch are joined where that costs less");
	printf("3000 random frames: the parts cover %.1f %% of what one box around everything would\n", 100.0 * parts_area / box_area);

	/* The review's case: the clock in the bottom right, a caret in the top left (physical px at scale 2). */
	struct region g;
	region_clear(&g);
	region_add(&g, (struct rect){ 2620, 1700, 128, 88 });   /* the clock's tiles */
	region_add(&g, (struct rect){ 400, 300, 64, 40 });      /* a caret's tile */
	region_reduce(&g, 4);
	long a = 0;
	for (int i = 0; i < g.n; i++) a += rect_area(g.r[i]);
	check(g.n == 2 && a == 128 * 88 + 64 * 40, "the clock and a caret: 2 small parts");
	printf("the clock and a caret: %d parts, %ld pixels drawn (one box around both: %ld)\n", g.n, a,
	       rect_area(rect_union((struct rect){ 2620, 1700, 128, 88 }, (struct rect){ 400, 300, 64, 40 })));

	/* Seven separate changes and then an eighth: the region is full, the two closest are joined (not all of them). */
	region_clear(&g);
	for (int i = 0; i < 8; i++) region_add(&g, (struct rect){ i * 360, (i & 1) * 900, 10, 10 });
	check(g.n == REGION_MAX - 1, "eight separate changes: 7 kept (two joined), not one box");
	a = 0;
	for (int i = 0; i < g.n; i++) a += rect_area(g.r[i]);
	check(a < 30000, "and the joined one is small");
	/* Typical changes that touch, and the most that may be drawn for them. */
	static const struct { const char *what; struct rect r[5]; int n; long most; } c[] = {
		{ "a column that meets a bar", { { 200, 100, 120, 1500 }, { 200, 1590, 2400, 40 } }, 2, 276000 },
		{ "a list row, its scroll bar, the time", { { 200, 400, 2000, 60 }, { 210, 455, 40, 900 }, { 2300, 1700, 300, 20 } }, 3, 162000 },
		{ "neighbouring tiles: one part", { { 0, 0, 64, 64 }, { 64, 0, 64, 64 }, { 128, 0, 64, 64 }, { 0, 64, 64, 64 }, { 64, 64, 64, 64 } }, 5, 192 * 128 },
		{ "the same place again: once", { { 100, 100, 500, 500 }, { 100, 100, 500, 500 }, { 120, 120, 50, 50 } }, 3, 250000 } };
	for (unsigned t = 0; t < sizeof c / sizeof c[0]; t++) {
		region_clear(&g);
		for (int i = 0; i < c[t].n; i++) region_add(&g, c[t].r[i]);
		region_reduce(&g, 4);
		a = 0;
		for (int i = 0; i < g.n; i++) a += rect_area(g.r[i]);
		check(a <= c[t].most, c[t].what);
		printf("%s: %ld pixels in %d parts\n", c[t].what, a, g.n);
	}
	printf("region-test: %d passed, %d failed\n", pass, fail);
	return fail != 0;
}
