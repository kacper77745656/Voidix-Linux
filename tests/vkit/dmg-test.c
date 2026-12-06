/* (2026-12-06) vk_dmg (desktop/vkit/vk_dmg.c, desktop review item 6): the boxes it gives must hold every changed pixel.
   A "compositor" keeps its own copy of the picture and takes only the boxes it is told (all of it for -1); after every step
   its copy must be the app's picture, to the pixel. Steps, at random, on pictures of several sizes (not whole tiles too):
   small and big rectangles drawn (the rows told, or all rows), the same colour drawn again (nothing may be sent), rows that
   changed for certain ("sure"), a band scrolled (the copy moves it as the GPU does; the rows that came in are drawn and told),
   the size changed, forgotten; with at most 1, 4 or 16 boxes. Also: a caret blink in a 2880 x 1800 picture is a box no
   wider than 2 tiles, and the time vk_dmg_find takes for it.
   Usage: cc -O2 -I desktop/vkit tests/vkit/dmg-test.c desktop/vkit/vk_dmg.c -o /tmp/.../dmg-test && /tmp/.../dmg-test */
#include "vk_dmg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static unsigned long long rs = 88172645463325252ull;
static unsigned rnd(unsigned n) { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return n ? (unsigned)(rs % n) : 0; }

static int pass, fail;
static void check(int ok, const char *what) { if (ok) pass++; else { fail++; printf("FAIL %s\n", what); } }

struct pic { int w, h; uint32_t *app, *comp; unsigned char *unk; struct vk_dmg d; long long sent; };   /* unk: rows sent "sure" (not known) */

static void fill(struct pic *p, int x, int y, int w, int h, uint32_t c)
{
	for (int j = y; j < y + h; j++) for (int i = x; i < x + w; i++) if (i >= 0 && j >= 0 && i < p->w && j < p->h) p->app[(size_t)j * p->w + i] = c;
}

static long long box_area_ll(struct vk_box b) { return (long long)b.w * b.h; }

/* The app gives its picture: the compositor takes what it is told. Returns the number of boxes (or -1). */
static int give(struct pic *p, const int (*look)[2], int nlook, int sure, int max)
{
	struct vk_box b[16];
	int was_known = p->d.known && p->d.w == p->w && p->d.h == p->h;
	int n = vk_dmg_find(&p->d, p->app, p->w, p->h, look, nlook, sure, b, max);
	if (!was_known || nlook < 0) memset(p->unk, 0, (size_t)p->h);
	else for (int k = 0; k < nlook; k++) for (int y = look[k][0] < 0 ? 0 : look[k][0]; y < look[k][1] && y < p->h; y++) p->unk[y] = (unsigned char)sure;
	if (n < 0) { memcpy(p->comp, p->app, (size_t)p->w * p->h * 4); p->sent += (long long)p->w * p->h; return n; }
	if (n > max) { check(0, "more boxes than allowed"); n = max; }
	for (int i = 0; i < n; i++) {
		if (b[i].x < 0 || b[i].y < 0 || b[i].w <= 0 || b[i].h <= 0 || b[i].x + b[i].w > p->w || b[i].y + b[i].h > p->h) { check(0, "a box outside the picture"); continue; }
		for (int y = b[i].y; y < b[i].y + b[i].h; y++)
			memcpy(p->comp + (size_t)y * p->w + b[i].x, p->app + (size_t)y * p->w + b[i].x, (size_t)b[i].w * 4);
		p->sent += box_area_ll(b[i]);
	}
	return n;
}

static void resize(struct pic *p, int w, int h)
{
	free(p->app); free(p->comp); free(p->unk);
	p->w = w; p->h = h;
	p->app = malloc((size_t)w * h * 4); p->comp = malloc((size_t)w * h * 4); p->unk = calloc((size_t)h, 1);
	for (size_t i = 0; i < (size_t)w * h; i++) p->app[i] = 0xff000000u | (uint32_t)(i * 2654435761u);
}

static int any_unknown(const struct pic *p, int y0, int y1)
{
	for (int y = y0 < 0 ? 0 : y0; y < y1 && y < p->h; y++) if (p->unk[y]) return 1;
	return 0;
}

static int same(struct pic *p) { return !memcmp(p->app, p->comp, (size_t)p->w * p->h * 4); }

int main(void)
{
	static const int sizes[][2] = { { 640, 400 }, { 333, 777 }, { 2880, 1800 }, { 63, 65 }, { 1, 1 }, { 129, 2 } };
	static const int maxes[] = { 16, 4, 1 };
	long long steps = 0, wrong = 0;
	for (size_t si = 0; si < sizeof sizes / sizeof *sizes; si++)
		for (size_t mi = 0; mi < sizeof maxes / sizeof *maxes; mi++) {
			struct pic p = { 0 };
			int max = maxes[mi];
			resize(&p, sizes[si][0], sizes[si][1]);
			check(give(&p, NULL, -1, 0, max) == -1 && same(&p), "the first picture is all of it");
			int nsteps = p.w * p.h > 1000000 ? 150 : 600;
			for (int s = 0; s < nsteps; s++) {
				int kind = rnd(10), look[3][2], nl = 0;
				if (kind <= 3) {                             /* rectangles, the rows told */
					int k = 1 + rnd(3);
					for (int i = 0; i < k; i++) {
						int w = 1 + rnd(kind == 0 ? p.w : 80), h = 1 + rnd(kind == 0 ? p.h : 50), x = rnd(p.w), y = rnd(p.h);
						fill(&p, x, y, w, h, 0xff000000u | rnd(0xffffff));
						look[nl][0] = y; look[nl][1] = y + h; nl++;
					}
					give(&p, (const int (*)[2])look, nl, 0, max);
				} else if (kind == 4) {                      /* rectangles, all rows looked at */
					fill(&p, rnd(p.w), rnd(p.h), 1 + rnd(200), 1 + rnd(100), 0xff000000u | rnd(0xffffff));
					give(&p, NULL, -1, 0, max);
				} else if (kind == 5) {                      /* nothing changed */
					int y = rnd(p.h), h = 1 + rnd(40);
					look[0][0] = y; look[0][1] = y + h;
					int unk = any_unknown(&p, y, y + h);
					int n = give(&p, (const int (*)[2])look, 1, 0, max);
					check(n == 0 || unk, "nothing changed: nothing sent (rows not sent \"sure\" before)");
				} else if (kind == 6) {                      /* rows that changed for certain */
					int y = rnd(p.h), h = 1 + rnd(30);
					fill(&p, 0, y, p.w, h, 0xff000000u | rnd(0xffffff));
					look[0][0] = y; look[0][1] = y + h;
					give(&p, (const int (*)[2])look, 1, 1, max);
				} else if (kind == 7 && p.h >= 4) {          /* a band scrolled; the rows that came in drawn and told */
					int y = rnd(p.h / 2), h = 2 + rnd(p.h - y - 1), dy = (int)rnd(2 * h - 1) - (h - 1);
					if (y + h > p.h) h = p.h - y;
					if (!dy || h < 2) continue;
					int k = dy > 0 ? dy : -dy;
					uint32_t *src[2] = { p.app, p.comp };
					for (int c = 0; c < 2; c++) {            /* the app moves its rows; the compositor moves its copy's */
						uint32_t *r = src[c] + (size_t)y * p.w;
						if (dy > 0) memmove(r, r + (size_t)dy * p.w, (size_t)(h - dy) * p.w * 4);
						else memmove(r + (size_t)k * p.w, r, (size_t)(h - k) * p.w * 4);
					}
					vk_dmg_moved(&p.d, y, h, dy);
					if (dy > 0) memmove(p.unk + y, p.unk + y + dy, (size_t)(h - dy)); else memmove(p.unk + y + k, p.unk + y, (size_t)(h - k));
					int iy = dy > 0 ? y + h - dy : y;
					for (int j = iy; j < iy + k; j++) for (int i = 0; i < p.w; i++) p.app[(size_t)j * p.w + i] = 0xff000000u | rnd(0xffffff);
					look[0][0] = iy; look[0][1] = iy + k; nl = 1;
					if (rnd(2)) { fill(&p, rnd(p.w), rnd(p.h), 1 + rnd(50), 1 + rnd(20), 0xff123456u); look[1][0] = 0; look[1][1] = p.h; nl = 2; }
					give(&p, (const int (*)[2])look, nl, 0, max);
				} else if (kind == 8) {                      /* the same colour again where it is: no change */
					int x = rnd(p.w), y = rnd(p.h);
					uint32_t c = p.app[(size_t)y * p.w + x];
					fill(&p, x, y, 1, 1, c);
					look[0][0] = y; look[0][1] = y + 1;
					int unk = any_unknown(&p, y, y + 1);
					check(give(&p, (const int (*)[2])look, 1, 0, max) == 0 || unk, "the same pixel again: nothing sent");
				} else {                                     /* a caret: 2 px wide */
					int x = rnd(p.w), y = rnd(p.h), h = 1 + rnd(40);
					fill(&p, x, y, 2, h, 0xff000000u | rnd(0xffffff));
					look[0][0] = y; look[0][1] = y + h;
					give(&p, (const int (*)[2])look, 1, 0, max);
				}
				steps++;
				if (!same(&p)) { wrong++; if (wrong < 5) printf("FAIL size %dx%d max %d step %d kind %d: the copy differs\n", p.w, p.h, max, s, kind); memcpy(p.comp, p.app, (size_t)p.w * p.h * 4); }
				if (s % 97 == 50) { vk_dmg_forget(&p.d); check(give(&p, NULL, -1, 0, max) == -1 && same(&p), "forgotten: all of it"); }
			}
			resize(&p, p.w + 7, p.h + 3);                    /* another size: all of it */
			check(give(&p, NULL, -1, 0, max) == -1 && same(&p), "another size: all of it");
			vk_dmg_free(&p.d); free(p.app); free(p.comp); free(p.unk);
		}
	check(wrong == 0, "after every step the compositor's copy was the app's picture");
	printf("%lld steps, %lld with a wrong copy\n", steps, wrong);

	/* A caret blink in a 2880 x 1800 window: one box, at most 2 tiles wide; and the time it takes. */
	struct pic p = { 0 };
	resize(&p, 2880, 1800);
	give(&p, NULL, -1, 0, 16);
	struct vk_box b[16];
	struct timespec t0, t1;
	double worst = 0, sum = 0;
	long long total = 0;
	int ok = 1;
	for (int i = 0; i < 200; i++) {
		int x = 100 + rnd(2600), y = 100 + rnd(1600);
		fill(&p, x, y, 2, 40, i & 1 ? 0xff000000u : 0xffffffffu);
		int look[1][2] = { { y - 6, y + 46 } };              /* the field's rows, as vui asks for them */
		clock_gettime(CLOCK_MONOTONIC, &t0);
		int n = vk_dmg_find(&p.d, p.app, p.w, p.h, (const int (*)[2])look, 1, 0, b, 16);
		clock_gettime(CLOCK_MONOTONIC, &t1);
		double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
		sum += ms; if (ms > worst) worst = ms;
		long long area = 0;
		for (int k = 0; k < n; k++) { area += box_area_ll(b[k]); if (b[k].w > 2 * VK_TILE) ok = 0; }
		if (n < 1 || n > 2 || area > 2LL * VK_TILE * 40) ok = 0;
		total += area;
	}
	check(ok, "a caret blink: one or two boxes, at most 2 tiles wide and 40 rows high");
	printf("caret blink in 2880 x 1800: vk_dmg_find %.3f ms on average, %.3f ms at most; sent %lld px on average instead of %d (whole rows)\n",
	       sum / 200, worst, total / 200, 2880 * 40);
	vk_dmg_free(&p.d); free(p.app); free(p.comp); free(p.unk);
	printf("dmg-test: %d passed, %d failed\n", pass, fail);
	return fail != 0;
}
