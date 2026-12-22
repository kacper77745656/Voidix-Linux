/* vk_dmg: which parts of a picture changed (see vk_dmg.h). */
#include "vk_dmg.h"
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define MIX(h, v) do { (h) = ((h) ^ (v)) * 0xff51afd7ed558ccdull; (h) ^= (h) >> 29; } while (0)
#define MAX_RUNS 64                  /* runs of changed rows kept apart; more: the last one takes in the rows up to the next */
#define MAX_LOOK 64                  /* rows to look at kept apart; more: all rows are looked at */

/* A row's number is made of its chunks' numbers (a chunk: the row's part in one tile), so that one pass over the pixels gives
   both the row's number and, folded in row by row, the numbers of the tiles of a band looked at whole. */
static inline uint64_t chunk_number(const uint32_t *row, int x, int x1)
{
	uint64_t h = 0x9e3779b97f4a7c15ull;
	if (x1 - x >= 8) {                       /* four numbers side by side: none waits for another (2.5 times as fast) */
		uint64_t a = h, b = h + 1, c = h + 2, d = h + 3;
		for (; x + 8 <= x1; x += 8) {
			uint64_t v[4];
			memcpy(v, row + x, sizeof v);
			MIX(a, v[0]); MIX(b, v[1]); MIX(c, v[2]); MIX(d, v[3]);
		}
		MIX(a, b); MIX(c, d); MIX(a, c);
		h = a;
	}
	for (; x + 1 < x1; x += 2) MIX(h, (uint64_t)row[x] | (uint64_t)row[x + 1] << 32);
	if (x < x1) MIX(h, row[x]);
	return h;
}

/* The row's number; with acc, each chunk's number is also folded into its tile's. */
static uint64_t row_number(const struct vk_dmg *d, const uint32_t *row, uint64_t *acc)
{
	uint64_t h = 0x2545f4914f6cdd1dull;
	for (int tx = 0; tx < d->tw; tx++) {
		int x = tx * VK_TILE, x1 = x + VK_TILE < d->w ? x + VK_TILE : d->w;
		uint64_t c = chunk_number(row, x, x1);
		MIX(h, c);
		if (acc) MIX(acc[tx], c);
	}
	return h ? h : 1;                /* (0 means "not known") */
}

static void band_start(struct vk_dmg *d)
{
	for (int tx = 0; tx < d->tw; tx++) d->acc[tx] = 0x9e3779b97f4a7c15ull + (uint64_t)tx;
}

/* The band's tiles' new numbers (in acc) put in place of the old ones; chg[] says which differ (one not known: changed). */
static void band_end(struct vk_dmg *d, int ty)
{
	uint64_t *t = d->tiles + (size_t)ty * d->tw;
	for (int tx = 0; tx < d->tw; tx++) {
		uint64_t v = d->acc[tx] ? d->acc[tx] : 1;
		d->chg[tx] = t[tx] != v;
		t[tx] = v;
	}
}

/* The numbers of band ty's tiles, from all its rows (for a band only partly looked at). */
static void band_numbers(struct vk_dmg *d, const uint32_t *pix, int ty)
{
	int y0 = ty * VK_TILE, y1 = y0 + VK_TILE < d->h ? y0 + VK_TILE : d->h;
	band_start(d);
	for (int y = y0; y < y1; y++) row_number(d, pix + (size_t)y * d->w, d->acc);
	band_end(d, ty);
}

static void forget_bands(struct vk_dmg *d, int y0, int y1)
{
	for (int ty = y0 / VK_TILE; ty * VK_TILE < y1 && ty < d->th; ty++)
		memset(d->tiles + (size_t)ty * d->tw, 0, sizeof *d->tiles * (size_t)d->tw);
}

/* ---- the boxes ---- */

struct boxes { struct vk_box *b; int n, max; };

static long long box_area(struct vk_box a) { return (long long)a.w * a.h; }

static struct vk_box box_join(struct vk_box a, struct vk_box b)
{
	int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
	int x1 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w, y1 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
	return (struct vk_box){ x0, y0, x1 - x0, y1 - y0 };
}

static void box_add(struct boxes *L, struct vk_box a)
{
	for (int i = L->n - 1; i >= 0; i--)                       /* right under one with the same columns: that one grows down */
		if (L->b[i].x == a.x && L->b[i].w == a.w && L->b[i].y + L->b[i].h == a.y) { L->b[i].h += a.h; return; }
	if (L->n < L->max) { L->b[L->n++] = a; return; }
	/* Full: of the boxes and the new one, the two whose joining adds the least area are joined (the new one stands at n). */
	int bi = -1, bj = -1;
	long long best = LLONG_MAX;
	for (int i = 0; i <= L->n; i++)
		for (int j = i + 1; j <= L->n; j++) {
			struct vk_box p = i < L->n ? L->b[i] : a, q = j < L->n ? L->b[j] : a;
			long long waste = box_area(box_join(p, q)) - box_area(p) - box_area(q);
			if (waste < best) { best = waste; bi = i; bj = j; }
		}
	if (bj < L->n) { L->b[bi] = box_join(L->b[bi], L->b[bj]); L->b[bj] = a; }   /* two old ones joined; the new one in the gap */
	else L->b[bi] = box_join(L->b[bi], a);                                      /* the new one joined to an old one */
}

/* Rows s0 .. s1 - 1 of a band whose chg[] is worked out: a box over each run of changed tiles. Rows whose numbers changed
   though none of the band's tiles did (rows that changed while not looked at, when the tiles were worked out): the whole
   width, as before tiles. */
static void band_boxes(struct vk_dmg *d, struct boxes *L, int s0, int s1)
{
	int any = 0;
	for (int tx = 0; tx < d->tw;) {
		if (!d->chg[tx]) { tx++; continue; }
		int a = tx;
		while (tx < d->tw && d->chg[tx]) tx++;
		int x0 = a * VK_TILE, x1 = tx * VK_TILE < d->w ? tx * VK_TILE : d->w;
		box_add(L, (struct vk_box){ x0, s0, x1 - x0, s1 - s0 });
		any = 1;
	}
	if (!any) box_add(L, (struct vk_box){ 0, s0, d->w, s1 - s0 });
}

/* ---- finding the changes ---- */

void vk_dmg_free(struct vk_dmg *d)
{
	free(d->rows);
	free(d->tiles);
	free(d->acc);
	free(d->chg);
	memset(d, 0, sizeof *d);
}

void vk_dmg_forget(struct vk_dmg *d)
{
	d->known = 0;
	if (d->tiles) memset(d->tiles, 0, sizeof *d->tiles * (size_t)d->tw * d->th);
}

void vk_dmg_moved(struct vk_dmg *d, int y, int h, int dy)
{
	if (!d->known || !d->rows) return;
	if (y < 0 || h <= 0 || y + h > d->h || !dy || dy >= h || dy <= -h) { vk_dmg_forget(d); return; }
	uint64_t *r = d->rows + y;
	int k = dy > 0 ? dy : -dy;
	if (dy > 0) memmove(r, r + dy, sizeof *r * (size_t)(h - dy));
	else memmove(r + k, r, sizeof *r * (size_t)(h - k));
	memset(dy > 0 ? r + h - dy : r, 0, sizeof *r * (size_t)k);   /* the rows that came in: not known */
	forget_bands(d, y, y + h);
}

int vk_dmg_find(struct vk_dmg *d, const uint32_t *pix, int w, int h, const int (*look)[2], int nlook, int sure,
                struct vk_box *box, int max)
{
	if (w < 1 || h < 1 || max < 1) return -1;
	if (d->w != w || d->h != h || !d->rows) {
		vk_dmg_free(d);
		d->w = w; d->h = h;
		d->tw = (w + VK_TILE - 1) / VK_TILE;
		d->th = (h + VK_TILE - 1) / VK_TILE;
		d->rows = malloc(sizeof *d->rows * (size_t)h);
		d->tiles = calloc((size_t)d->tw * d->th, sizeof *d->tiles);
		d->acc = malloc(sizeof *d->acc * (size_t)d->tw);
		d->chg = malloc((size_t)d->tw);
		if (!d->rows || !d->tiles || !d->acc || !d->chg) { vk_dmg_free(d); return -1; }
	}
	int known = d->known;
	/* The rows to look at, in order, joined where they overlap or touch. */
	int rg[MAX_LOOK][2], nrg = 0;
	if (!known || nlook < 0 || nlook > MAX_LOOK) { rg[0][0] = 0; rg[0][1] = h; nrg = 1; sure = 0; }
	else
		for (int k = 0; k < nlook; k++) {
			int a = look[k][0] < 0 ? 0 : look[k][0], b = look[k][1] > h ? h : look[k][1];
			if (b <= a) continue;
			int j = nrg++;
			while (j > 0 && rg[j - 1][0] > a) { rg[j][0] = rg[j - 1][0]; rg[j][1] = rg[j - 1][1]; j--; }
			rg[j][0] = a; rg[j][1] = b;
		}
	int m = 0;
	for (int k = 0; k < nrg; k++) {
		if (m && rg[k][0] <= rg[m - 1][1]) { if (rg[k][1] > rg[m - 1][1]) rg[m - 1][1] = rg[k][1]; }
		else { rg[m][0] = rg[k][0]; rg[m][1] = rg[k][1]; m++; }
	}
	nrg = m;
	/* The rows that changed. A band of 64 rows looked at whole gets its tiles' numbers in the same pass (and its boxes at
	   once); the changed rows of the other bands are kept as runs, and their bands' tiles worked out after. */
	struct boxes L = { box, 0, max };
	int run[MAX_RUNS][2], nr = 0, brun[VK_TILE][2], nb;
	for (int k = 0; k < nrg; k++)
		for (int y = rg[k][0]; y < rg[k][1];) {
			int ty = y / VK_TILE, by0 = ty * VK_TILE, by1 = by0 + VK_TILE < h ? by0 + VK_TILE : h;
			int whole = !sure && by0 >= rg[k][0] && by1 <= rg[k][1], end = by1 < rg[k][1] ? by1 : rg[k][1];
			if (whole) band_start(d);
			nb = 0;
			for (; y < end; y++) {
				uint64_t v = 0;
				if (!sure) {
					v = row_number(d, pix + (size_t)y * w, whole ? d->acc : NULL);
					if (known && v == d->rows[y]) continue;
				}
				d->rows[y] = v;
				if (whole) {
					if (nb && brun[nb - 1][1] == y) brun[nb - 1][1]++;
					else { brun[nb][0] = y; brun[nb][1] = y + 1; nb++; }
				} else if (nr && run[nr - 1][1] == y) run[nr - 1][1]++;
				else if (nr < MAX_RUNS) { run[nr][0] = y; run[nr][1] = y + 1; nr++; }
				else run[nr - 1][1] = y + 1;
			}
			if (whole) {                                 /* (learnt even when nothing changed: free here) */
				band_end(d, ty);
				if (known) for (int i = 0; i < nb; i++) band_boxes(d, &L, brun[i][0], brun[i][1]);
			}
		}
	if (!known) { d->known = 1; return -1; }
	if (sure) {                                              /* the whole width; the bands' tiles hold other pixels now */
		for (int i = 0; i < nr; i++) {
			forget_bands(d, run[i][0], run[i][1]);
			box_add(&L, (struct vk_box){ 0, run[i][0], w, run[i][1] - run[i][0] });
		}
		return L.n;
	}
	int done = -1;
	for (int i = 0; i < nr; i++)
		for (int ty = run[i][0] / VK_TILE; ty * VK_TILE < run[i][1]; ty++) {
			if (ty != done) { band_numbers(d, pix, ty); done = ty; }
			int s0 = run[i][0] > ty * VK_TILE ? run[i][0] : ty * VK_TILE;
			int s1 = run[i][1] < (ty + 1) * VK_TILE ? run[i][1] : (ty + 1) * VK_TILE;
			band_boxes(d, &L, s0, s1);
		}
	return L.n;
}
