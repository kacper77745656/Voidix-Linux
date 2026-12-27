/* vk_page: see vk_page.h. */
#include "vk_page.h"
#include <stdlib.h>
#include <string.h>

/* The last bit of a cell's number says that it is not the same all over: something was drawn there that depends on the place.
   (Two even cells with one number look alike, whichever they are and wherever in them one looks.) */
#define UNEVEN 1ull
#define EMPTY 0x9e3779b97f4a7c14ull  /* the number of a cell nothing was drawn in */
#define FLAT 0x2545f4914f6cdd1dull
#define AREA 0x61c8864680b583ebull
#define CELL (1 << VK_CELL_BITS)
#define BANDS 48                     /* bands of rows with different changed cells kept apart */

static inline uint64_t lay(uint64_t cell, uint64_t v) { return (vk_mix(cell, v) & ~UNEVEN) | (cell & UNEVEN); }      /* v all over the cell */
static inline int lo(int a, int b) { return a < b ? a : b; }
static inline int hi(int a, int b) { return a > b ? a : b; }

uint64_t vk_number(uint64_t h, const void *data, size_t n)
{
	const unsigned char *p = data;
	uint64_t v[4], a = h, b = h + 1, c = h + 2, d = h + 3;
	size_t left = n;
	for (; left >= sizeof v; left -= sizeof v, p += sizeof v) {     /* (four side by side: none waits for another) */
		memcpy(v, p, sizeof v);
		a = vk_mix(a, v[0]); b = vk_mix(b, v[1]); c = vk_mix(c, v[2]); d = vk_mix(d, v[3]);
	}
	if (n >= sizeof v) a = vk_mix(vk_mix(a, b), vk_mix(c, d));
	while (left) {
		size_t k = left < 8 ? left : 8;
		v[0] = 0;
		memcpy(v, p, k);
		a = vk_mix(a, v[0]);
		p += k; left -= k;
	}
	return vk_mix(a, n);
}

struct vk_page *vk_page_new(void) { return calloc(1, sizeof(struct vk_page)); }

static void give_back(struct vk_page *g)
{
	for (int i = 0; i < VK_AREAS; i++) { free(g->now.area[i].cell); free(g->was.area[i].cell); }
	free(g->now.cell);
	free(g->was.cell);
	free(g->edge);
	free(g->band);
	free(g->shift);
	memset(g, 0, sizeof *g);
}

void vk_page_free(struct vk_page *g) { if (g) { give_back(g); free(g); } }
void vk_page_forget(struct vk_page *g) { g->known = 0; }

void vk_page_forget_box(struct vk_page *g, struct vk_box b)
{
	struct vk_clip r = vk_cut((struct vk_clip){ b.x, b.y, b.x + b.w, b.y + b.h }, (struct vk_clip){ 0, 0, g->w, g->h });
	if (!g->known || r.x0 >= r.x1) return;
	for (int ty = r.y0 >> VK_CELL_BITS; ty * CELL < r.y1; ty++)
		for (int tx = r.x0 >> VK_CELL_BITS; tx * CELL < r.x1; tx++) {
			uint64_t *v = &g->was.cell[ty * g->tw + tx];
			*v = vk_mix(~*v, AREA) | UNEVEN;
		}
}

static void start(struct vk_page *g, struct vk_canvas *c, int drawing)
{
	for (int i = 0; i < g->tw * g->th; i++) g->now.cell[i] = EMPTY;
	g->now.nareas = 0;
	g->drawing = drawing;
	c->page = g;
	c->page_x = c->page_y = c->part = 0;
}

int vk_page_note(struct vk_page *g, struct vk_canvas *c)
{
	if (g->w != c->w || g->h != c->h || !g->now.cell) {
		give_back(g);
		g->w = c->w; g->h = c->h;
		g->tw = (c->w + CELL - 1) >> VK_CELL_BITS;
		g->th = (c->h + CELL - 1) >> VK_CELL_BITS;
		size_t n = (size_t)g->tw * g->th * sizeof *g->now.cell;
		g->now.cell = malloc(n);
		g->was.cell = malloc(n);
		g->edge = malloc((size_t)c->h + 1);
		g->band = malloc((size_t)g->tw * (BANDS + 1));
		g->shift = malloc((size_t)g->tw);
		if (!g->now.cell || !g->was.cell || !g->edge || !g->band || !g->shift) { give_back(g); return -1; }
	}
	start(g, c, 0);
	return 0;
}

void vk_page_draw(struct vk_page *g, struct vk_canvas *c) { start(g, c, 1); }

struct vk_canvas vk_part_of(const struct vk_canvas *c, struct vk_clip r)
{
	r = vk_cut(r, (struct vk_clip){ 0, 0, c->w, c->h });
	if (r.x1 < r.x0) r.x1 = r.x0;
	if (r.y1 < r.y0) r.y1 = r.y0;
	struct vk_canvas p = *c;
	p.w = r.x1 - r.x0; p.h = r.y1 - r.y0;
	p.pix = vk_row(c, r.y0) + r.x0;
	p.stride = c->stride ? c->stride : c->w;
	p.clip_y0 -= r.y0; p.clip_y1 -= r.y0;
	p.page_x += r.x0; p.page_y += r.y0;
	return p;
}

/* ---- leaving numbers ---- */

void vk_page_area(struct vk_canvas *c, int off)
{
	struct vk_page *g = c->page;
	if (!g || c->part || c->w < 1 || c->h < 1 || g->now.nareas == VK_AREAS) return;
	struct vk_area *a = &g->now.area[g->now.nareas];
	a->r = (struct vk_clip){ c->page_x, c->page_y, c->page_x + c->w, c->page_y + c->h };
	a->off = off;
	a->first = (a->r.y0 + off) >> VK_CELL_BITS;
	a->rows = ((a->r.y1 - 1 + off) >> VK_CELL_BITS) - a->first + 1;
	int need = a->rows * g->tw;
	uint64_t *cell = vk_grow(a->cell, &a->cap, need, sizeof *cell);
	if (!cell) return;
	a->cell = cell;
	for (int i = 0; i < need; i++) cell[i] = EMPTY;
	/* The window's cells know that it lies over them, those at its edges where. */
	uint64_t n = AREA + (uint64_t)g->now.nareas, at = vk_mix(vk_mix(n, vk_two(a->r.x0, a->r.y0)), vk_two(a->r.x1, a->r.y1));
	for (int ty = a->r.y0 >> VK_CELL_BITS; ty <= (a->r.y1 - 1) >> VK_CELL_BITS; ty++)
		for (int tx = a->r.x0 >> VK_CELL_BITS; tx <= (a->r.x1 - 1) >> VK_CELL_BITS; tx++) {
			int whole = tx * CELL >= a->r.x0 && lo((tx + 1) * CELL, g->w) <= a->r.x1 && ty * CELL >= a->r.y0 && lo((ty + 1) * CELL, g->h) <= a->r.y1;
			uint64_t *v = &g->now.cell[ty * g->tw + tx];
			*v = whole ? lay(*v, n) : vk_mix(*v, at + vk_two(ty, tx)) | UNEVEN;
		}
	c->part = ++g->now.nareas;
}

int vk_note(struct vk_canvas *c, uint64_t look, struct vk_clip b, struct vk_clip flat, uint32_t col)
{
	struct vk_page *g = c->page;
	struct vk_clip lim = { 0, vk_top(c), c->w, vk_bottom(c) }, in = vk_cut(b, lim);
	if (in.x0 >= in.x1 || in.y0 >= in.y1) return !g->drawing;
	const struct vk_area *a = c->part ? &g->now.area[c->part - 1] : NULL;
	int ox = c->page_x, oy = c->page_y + (a ? a->off : 0);    /* from c to the window, or to what the area shows */
	uint64_t at = vk_mix(vk_mix(vk_mix(look, col), vk_two(b.x0 + ox, b.y0 + oy)), vk_two(b.x1 + ox, b.y1 + oy));
	/* Cut off at an edge of c: where that is says what is seen of it. (An area's own top and bottom: band_changes.) */
	if (b.x0 < 0) at = vk_mix(at, vk_two(1, ox));
	if (b.x1 > c->w) at = vk_mix(at, vk_two(2, ox + c->w));
	if (b.y0 < lim.y0 && !(a && lim.y0 + c->page_y == a->r.y0)) at = vk_mix(at, vk_two(3, lim.y0 + oy));
	if (b.y1 > lim.y1 && !(a && lim.y1 + c->page_y == a->r.y1)) at = vk_mix(at, vk_two(4, lim.y1 + oy));
	uint64_t even = vk_mix(FLAT, col) & ~UNEVEN, *cell = a ? a->cell : g->now.cell;
	int nothing = !(col >> 24), covers = col >> 24 == 255, first = a ? a->first : 0;
	struct vk_clip seen = { 0, 0, g->w, g->h };               /* what there is of the cells */
	if (a) seen = (struct vk_clip){ a->r.x0, a->r.y0 + a->off, a->r.x1, a->r.y1 + a->off };
	flat = vk_cut(flat, lim);
	flat = (struct vk_clip){ flat.x0 + ox, flat.y0 + oy, flat.x1 + ox, flat.y1 + oy };
	int tx0 = (in.x0 + ox) >> VK_CELL_BITS, tx1 = (in.x1 - 1 + ox) >> VK_CELL_BITS;
	for (int ty = (in.y0 + oy) >> VK_CELL_BITS; ty <= (in.y1 - 1 + oy) >> VK_CELL_BITS; ty++) {
		int level = hi(ty * CELL, seen.y0) >= flat.y0 && lo((ty + 1) * CELL, seen.y1) <= flat.y1;
		uint64_t *row = cell + (ty - first) * g->tw;
		for (int tx = tx0; tx <= tx1; tx++) {
			if (level && hi(tx * CELL, seen.x0) >= flat.x0 && lo((tx + 1) * CELL, seen.x1) <= flat.x1) {
				if (nothing) continue;
				row[tx] = covers ? even : lay(row[tx], even);         /* (what it covers does not matter) */
			} else row[tx] = vk_mix(row[tx], at + vk_two(ty, tx)) | UNEVEN;
		}
	}
	return !g->drawing;
}

/* ---- what changed ---- */

static const uint64_t *area_row(const struct vk_page *g, const struct vk_area *a, int row)      /* the cells of a row of the content */
{
	return a->cell + (size_t)((row >> VK_CELL_BITS) - a->first) * g->tw;
}

/* The area of the last picture that this one is; NULL: it was not there. */
static const struct vk_area *same_area(const struct vk_page *g, int k)
{
	const struct vk_area *a = &g->now.area[k], *b = &g->was.area[k];
	return k < g->was.nareas && a->r.x0 == b->r.x0 && a->r.x1 == b->r.x1 ? b : NULL;
}

/* Was most of what the area shows in the last picture too, `d` rows further down? */
static int mostly_there(const struct vk_page *g, const struct vk_area *a, const struct vk_area *b)
{
	int same = 0, all = a->rows * (((a->r.x1 - 1) >> VK_CELL_BITS) - (a->r.x0 >> VK_CELL_BITS) + 1);
	for (int r = hi(a->first, b->first); r < lo(a->first + a->rows, b->first + b->rows); r++) {
		const uint64_t *p = a->cell + (r - a->first) * g->tw, *q = b->cell + (r - b->first) * g->tw;
		for (int tx = a->r.x0 >> VK_CELL_BITS; tx <= (a->r.x1 - 1) >> VK_CELL_BITS; tx++) same += p[tx] == q[tx];
	}
	return same * 2 > all;
}

static void mark(struct vk_page *g, int y) { if (y > 0 && y < g->h) g->edge[y] = 1; }

/* Which cells of rows y0 .. y1 - 1 (between two edges) changed, in chg. moved: the area whose rows are moved by d. */
static void band_changes(const struct vk_page *g, int y0, int y1, int moved, int d, unsigned char *chg)
{
	const uint64_t *p = g->now.cell + (y0 >> VK_CELL_BITS) * g->tw, *q = g->was.cell + (y0 >> VK_CELL_BITS) * g->tw;
	for (int tx = 0; tx < g->tw; tx++) chg[tx] = p[tx] != q[tx];
	for (int k = 0; k < g->now.nareas; k++) {
		const struct vk_area *a = &g->now.area[k], *b = same_area(g, k);
		if (y1 <= a->r.y0 || y0 >= a->r.y1) continue;
		int tx0 = a->r.x0 >> VK_CELL_BITS, tx1 = (a->r.x1 - 1) >> VK_CELL_BITS, m = k == moved ? d : 0;
		/* Rows that show other content, or some that was not seen, are new. */
		if (!b || a->off - b->off != m || y0 + m < b->r.y0 || y1 + m > b->r.y1) { memset(chg + tx0, 1, (size_t)(tx1 - tx0 + 1)); continue; }
		const uint64_t *u = area_row(g, a, y0 + a->off), *v = area_row(g, b, y0 + a->off);
		const uint64_t *under = m ? g->was.cell + ((y0 + m) >> VK_CELL_BITS) * g->tw : p;     /* the window's own there, and where the rows came from */
		for (int tx = tx0; tx <= tx1; tx++) chg[tx] |= u[tx] != v[tx] || p[tx] != under[tx] || (m && (p[tx] & UNEVEN));
	}
}

/* Of rows y0 .. y1 - 1, whose changed cells are in chg: the columns where the row d further down did not look the same all over
   as this one, in g->shift. */
static void band_shift(struct vk_page *g, int y0, int y1, int moved, int d, const unsigned char *chg)
{
	const struct vk_area *a = &g->now.area[moved], *b = &g->was.area[moved];
	if (y1 <= a->r.y0 || y0 >= a->r.y1) return;
	const uint64_t *from = area_row(g, b, y0 + d + b->off), *here = area_row(g, b, y0 + b->off), *here2 = area_row(g, b, y1 - 1 + b->off);
	const uint64_t *under = g->was.cell + ((y0 + d) >> VK_CELL_BITS) * g->tw, *over = g->was.cell + (y0 >> VK_CELL_BITS) * g->tw;
	for (int tx = a->r.x0 >> VK_CELL_BITS; tx <= (a->r.x1 - 1) >> VK_CELL_BITS; tx++)
		if (!chg[tx]) g->shift[tx] |= (from[tx] & UNEVEN) || from[tx] != here[tx] || from[tx] != here2[tx] || under[tx] != over[tx];
}

/* Boxes over the changed cells of n bands (at[i]: their first row; band i's cells: g->band). few: one box a band. */
static int boxes(struct vk_page *g, const int (*at)[2], int n, int few, struct vk_clip *out, int max)
{
	int m = 0;
	for (int i = 0; i < n; i++) {
		const unsigned char *c = g->band + (size_t)i * g->tw;
		for (int tx = 0; tx < g->tw; tx++) {
			if (!c[tx]) continue;
			int a = tx, e = tx;
			for (; tx < g->tw && (few || tx <= e + 2); tx++) if (c[tx]) e = tx;     /* (one cell between two is taken in) */
			struct vk_clip b = { a * CELL, at[i][0], lo((e + 1) * CELL, g->w), at[i][1] };
			int j = 0;
			while (j < m && !(out[j].x0 == b.x0 && out[j].x1 == b.x1 && out[j].y1 == b.y0)) j++;
			if (j < m) out[j].y1 = b.y1;             /* right under one as wide: that one grows down */
			else if (m == max) return -1;
			else out[m++] = b;
			tx--;
		}
	}
	return m;
}

static int find_parts(struct vk_page *g, int moved, int d, int max)
{
	int at[BANDS][2], n = 0;
	memset(g->edge, 0, (size_t)g->h + 1);
	memset(g->shift, 0, (size_t)g->tw);
	for (int ty = 1; ty < g->th; ty++) g->edge[ty * CELL] = 1;
	for (int k = 0; k < g->now.nareas; k++) {
		const struct vk_area *a = &g->now.area[k], *b = same_area(g, k);
		int m = k == moved ? d : 0;
		mark(g, a->r.y0);
		mark(g, a->r.y1);
		for (int r = 1; r < a->rows; r++) mark(g, (a->first + r) * CELL - a->off);
		if (b) { mark(g, b->r.y0 - m); mark(g, b->r.y1 - m); }
		if (m) for (int ty = (a->r.y0 + m) >> VK_CELL_BITS; ty * CELL - m < a->r.y1; ty++) mark(g, ty * CELL - m);
	}
	g->edge[g->h] = 1;
	for (int y = 0; y < g->h;) {
		int e = y + 1;
		while (!g->edge[e]) e++;
		unsigned char *c = g->band + (size_t)n * g->tw;
		band_changes(g, y, e, moved, d, c);
		if (moved >= 0) band_shift(g, y, e, moved, d, c);
		if (memchr(c, 1, (size_t)g->tw)) {
			if (n && at[n - 1][1] == y && !memcmp(c, c - g->tw, (size_t)g->tw)) at[n - 1][1] = e;
			else if (n < BANDS) { at[n][0] = y; at[n][1] = e; n++; }
			else {                                   /* too many: the last one takes it in */
				for (int tx = 0; tx < g->tw; tx++) c[tx - g->tw] |= c[tx];
				at[n - 1][1] = e;
			}
		}
		y = e;
	}
	int m = boxes(g, at, n, 0, g->part, max);
	if (m < 0) m = boxes(g, at, n, 1, g->part, max);
	if (m < 0) {
		struct vk_clip u = { g->w, at[0][0], 0, at[n - 1][1] };
		for (int i = 0; i < n * g->tw; i++) if (g->band[i]) { u.x0 = lo(u.x0, i % g->tw * CELL); u.x1 = hi(u.x1, lo((i % g->tw + 1) * CELL, g->w)); }
		g->part[0] = u;
		m = 1;
	}
	return m;
}

static long pixels(const struct vk_clip *p, int n)
{
	long a = 0;
	for (int i = 0; i < n; i++) a += (long)(p[i].x1 - p[i].x0) * (p[i].y1 - p[i].y0);
	return a;
}

int vk_page_changes(struct vk_page *g, int can_move, struct vk_box *box, int max, struct vk_move *mv)
{
	*mv = (struct vk_move){ 0 };
	max = lo(max, VK_PARTS);
	if (!g->known) { g->part[0] = (struct vk_clip){ 0, 0, g->w, g->h }; g->nparts = 1; }
	else {
		int moved = -1, d = 0;
		for (int k = 0; can_move && moved < 0 && k < g->now.nareas; k++) {
			const struct vk_area *a = &g->now.area[k], *b = same_area(g, k);
			if (!b || a->off == b->off || a->r.y0 != b->r.y0 || a->r.y1 != b->r.y1) continue;
			if ((a->r.x1 - a->r.x0) * 2 < g->w || abs(a->off - b->off) * 2 > a->r.y1 - a->r.y0 || !mostly_there(g, a, b)) continue;
			moved = k;
			d = a->off - b->off;
		}
		g->nparts = find_parts(g, moved, d, moved < 0 ? max : max - 2);      /* (2: what lies beside the moved rows, vwin.c) */
		if (moved >= 0) {
			struct vk_clip r = g->now.area[moved].r;
			if (pixels(g->part, g->nparts) * 3 > pixels(&r, 1) * 2) g->nparts = find_parts(g, -1, 0, max);     /* (no gain) */
			else *mv = (struct vk_move){ r, d };
		}
	}
	struct vk_notes t = g->was;
	g->was = g->now;
	g->now = t;
	g->known = 1;
	for (int i = 0; i < g->nparts; i++) {
		struct vk_clip p = g->part[i];
		box[i] = (struct vk_box){ p.x0, p.y0, p.x1 - p.x0, p.y1 - p.y0 };
	}
	return g->nparts;
}

void vk_page_move(const struct vk_page *g, const struct vk_canvas *c, const struct vk_move *mv)
{
	int d = mv->dy, n = mv->r.y1 - mv->r.y0 - abs(d), step = d > 0 ? 1 : -1, y = d > 0 ? mv->r.y0 : mv->r.y1 - 1;
	int run[VK_PARTS * 4][2], runs = 0;                      /* the columns, as pixels */
	for (int tx = 0; tx < g->tw; tx++) {
		if (!g->shift[tx]) continue;
		int x0 = hi(tx * CELL, mv->r.x0), x1 = lo((tx + 1) * CELL, mv->r.x1);
		if (runs && (run[runs - 1][1] == x0 || runs == VK_PARTS * 4)) run[runs - 1][1] = x1;
		else { run[runs][0] = x0; run[runs++][1] = x1; }
	}
	for (; n-- > 0; y += step)
		for (int i = 0; i < runs; i++) memcpy(vk_row(c, y) + run[i][0], vk_row(c, y + d) + run[i][0], (size_t)(run[i][1] - run[i][0]) * 4);
}

/* The cells that lie wholly in what was drawn hold what the last run left there; is it what was noted? */
static int settle(struct vk_page *g, const struct vk_area *a, const uint64_t *now, uint64_t *was, int first, int rows, struct vk_clip seen, int off)
{
	int other = 0;
	for (int i = 0; i < g->nparts; i++) {
		struct vk_clip p = a ? vk_cut(g->part[i], a->r) : g->part[i];
		if (p.x0 >= p.x1 || p.y0 >= p.y1) continue;
		for (int r = first; r < first + rows; r++) {
			int y0 = hi(r * CELL - off, seen.y0), y1 = lo((r + 1) * CELL - off, seen.y1);
			if (y0 < p.y0 || y1 > p.y1) continue;
			for (int tx = p.x0 >> VK_CELL_BITS; tx * CELL < p.x1; tx++) {
				size_t c = (size_t)(r - first) * g->tw + tx;
				if (hi(tx * CELL, seen.x0) < p.x0 || lo((tx + 1) * CELL, seen.x1) > p.x1 || now[c] == was[c]) continue;
				was[c] = now[c];
				other = 1;
			}
		}
	}
	return other;
}

int vk_page_end(struct vk_page *g)
{
	int other = settle(g, NULL, g->now.cell, g->was.cell, 0, g->th, (struct vk_clip){ 0, 0, g->w, g->h }, 0);
	if (g->now.nareas != g->was.nareas) { g->known = 0; return 1; }
	for (int k = 0; k < g->now.nareas; k++) {
		struct vk_area *a = &g->now.area[k], *b = &g->was.area[k];
		if (memcmp(&a->r, &b->r, sizeof a->r) || a->off != b->off) { g->known = 0; return 1; }
		other |= settle(g, a, a->cell, b->cell, a->first, a->rows, a->r, a->off);
	}
	return other;
}
