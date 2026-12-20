/* rec_flac.c: the Screen Recorder's FLAC encoder (see rec_flac.h). Written from RFC 9639 (sections 9.1 frame header,
   9.2 subframes, 9.2.7 coded residual, 8.2 STREAMINFO). */
#include "rec_flac.h"
#include <string.h>

/* ---- bits (most significant first) --------------------------------------------------------------------------------- */

struct bw { uint8_t *p; size_t o; uint64_t acc; int n; };

static void bw_put(struct bw *w, int bits, uint32_t v)
{
	if (bits < 32) v &= (1u << bits) - 1;
	w->acc = w->acc << bits | v;
	w->n += bits;
	while (w->n >= 8) { w->n -= 8; w->p[w->o++] = (uint8_t)(w->acc >> w->n); }
}

static void bw_zeros(struct bw *w, uint32_t count)            /* (a long unary run) */
{
	while (count >= 24) { bw_put(w, 24, 0); count -= 24; }
	if (count) bw_put(w, (int)count, 0);
}

static void bw_align(struct bw *w) { if (w->n) bw_put(w, 8 - w->n, 0); }

/* ---- checks ---------------------------------------------------------------------------------------------------------- */

static uint8_t crc8(const uint8_t *p, size_t n)                /* polynomial x^8 + x^2 + x + 1 */
{
	uint8_t c = 0;
	for (size_t i = 0; i < n; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++) c = (uint8_t)(c & 0x80 ? c << 1 ^ 0x07 : c << 1);
	}
	return c;
}

static uint16_t crc16(const uint8_t *p, size_t n)              /* polynomial x^16 + x^15 + x^2 + 1 */
{
	uint16_t c = 0;
	for (size_t i = 0; i < n; i++) {
		c ^= (uint16_t)(p[i] << 8);
		for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x8005 : c << 1);
	}
	return c;
}

/* ---- choosing how to code a channel ---------------------------------------------------------------------------------- */

#define MAX_PORDER 8

/* The residual of the fixed predictor of `order` (RFC 9639 9.2.5): differences of differences. */
static void residual(const int32_t *x, uint32_t n, int order, int32_t *r)
{
	for (uint32_t i = (uint32_t)order; i < n; i++) {
		switch (order) {
		case 0: r[i] = x[i]; break;
		case 1: r[i] = x[i] - x[i - 1]; break;
		case 2: r[i] = x[i] - 2 * x[i - 1] + x[i - 2]; break;
		case 3: r[i] = x[i] - 3 * x[i - 1] + 3 * x[i - 2] - x[i - 3]; break;
		default: r[i] = x[i] - 4 * x[i - 1] + 6 * x[i - 2] - 4 * x[i - 3] + x[i - 4]; break;
		}
	}
}

static uint32_t zig(int32_t v) { return (uint32_t)(v << 1) ^ (uint32_t)(v >> 31); }

/* The best Rice parameter for a partition, and its bits. */
static uint64_t rice_best(const int32_t *r, uint32_t n, int *kout)
{
	uint64_t sum = 0;
	for (uint32_t i = 0; i < n; i++) sum += zig(r[i]);
	int est = 0;
	if (n) while (est < 30 && ((uint64_t)n << (est + 1)) <= sum) est++;
	uint64_t best = UINT64_MAX;
	for (int k = est > 0 ? est - 1 : 0; k <= est + 1 && k <= 30; k++) {
		uint64_t bits = (uint64_t)n * (uint64_t)(k + 1);
		for (uint32_t i = 0; i < n; i++) bits += zig(r[i]) >> k;
		if (bits < best) { best = bits; *kout = k; }
	}
	return best;
}

struct plan {
	int kind;                          /* 0 constant, 1 verbatim, 2 fixed */
	int order, porder;
	int k[1 << MAX_PORDER];
	uint64_t bits;
};

/* The partitioned residual of r[order..n): the best partition order, its parameters and bits. */
static void plan_residual(const int32_t *r, uint32_t n, int order, struct plan *p)
{
	p->bits = UINT64_MAX;
	for (int po = 0; po <= MAX_PORDER; po++) {
		if (n % (1u << po) || (n >> po) <= (uint32_t)order) break;
		uint32_t part = n >> po;
		uint64_t bits = 2 + 4;
		int ks[1 << MAX_PORDER], wide = 0;
		for (int j = 0; j < 1 << po; j++) {
			uint32_t a = j ? (uint32_t)j * part : (uint32_t)order, b = (uint32_t)(j + 1) * part;
			bits += rice_best(r + a, b - a, &ks[j]);
			if (ks[j] > 14) wide = 1;
		}
		bits += (uint64_t)(1 << po) * (wide ? 5 : 4);
		if (bits < p->bits) { p->bits = bits; p->porder = po; memcpy(p->k, ks, sizeof(int) * (1u << po)); }
	}
}

static void plan_channel(const int32_t *x, uint32_t n, int bps, int32_t *scratch, struct plan *best)
{
	uint32_t i = 1;
	while (i < n && x[i] == x[0]) i++;
	if (i == n) { best->kind = 0; best->bits = 8 + (uint64_t)bps; return; }
	best->kind = 1;
	best->bits = 8 + (uint64_t)bps * n;
	for (int order = 0; order <= 4 && (uint32_t)order < n; order++) {
		struct plan p;
		residual(x, n, order, scratch);
		plan_residual(scratch, n, order, &p);
		if (p.bits == UINT64_MAX) continue;
		p.bits += 8 + (uint64_t)bps * (uint64_t)order;
		if (p.bits < best->bits) { p.kind = 2; p.order = order; *best = p; }
	}
}

static void write_channel(struct bw *w, const int32_t *x, uint32_t n, int bps, const struct plan *p, int32_t *scratch)
{
	if (p->kind == 0) { bw_put(w, 8, 0x00); bw_put(w, bps, (uint32_t)x[0]); return; }
	if (p->kind == 1) { bw_put(w, 8, 0x02); for (uint32_t i = 0; i < n; i++) bw_put(w, bps, (uint32_t)x[i]); return; }
	bw_put(w, 8, (uint32_t)(0x08 | p->order) << 1);           /* 0, 001ooo, no wasted bits */
	for (int i = 0; i < p->order; i++) bw_put(w, bps, (uint32_t)x[i]);
	residual(x, n, p->order, scratch);
	int wide = 0;
	for (int j = 0; j < 1 << p->porder; j++) if (p->k[j] > 14) wide = 1;
	bw_put(w, 2, (uint32_t)wide);                              /* 00: 4-bit parameters, 01: 5-bit */
	bw_put(w, 4, (uint32_t)p->porder);
	uint32_t part = n >> p->porder;
	for (int j = 0; j < 1 << p->porder; j++) {
		int k = p->k[j];
		bw_put(w, wide ? 5 : 4, (uint32_t)k);
		uint32_t a = j ? (uint32_t)j * part : (uint32_t)p->order, b = (uint32_t)(j + 1) * part;
		for (uint32_t i = a; i < b; i++) {
			uint32_t u = zig(scratch[i]);
			bw_zeros(w, u >> k);
			bw_put(w, 1, 1);
			if (k) bw_put(w, k, u);
		}
	}
}

/* ---- frames ---------------------------------------------------------------------------------------------------------- */

void flac_init(struct flac *f) { memset(f, 0, sizeof *f); }

static void put_utf8(struct bw *w, uint64_t v)                 /* the frame number, coded like UTF-8 (9.1.5) */
{
	if (v < 0x80) { bw_put(w, 8, (uint32_t)v); return; }
	int extra = 1;
	while (extra < 6 && v >= (1ull << (5 * extra + 6))) extra++;
	bw_put(w, 8, (uint32_t)((0xff00u >> (extra + 1)) & 0xff) | (uint32_t)(v >> (6 * extra)));
	for (int i = extra - 1; i >= 0; i--) bw_put(w, 8, 0x80 | (uint32_t)((v >> (6 * i)) & 0x3f));
}

size_t flac_frame(struct flac *f, const int16_t *pcm, uint32_t n, uint8_t *out)
{
	static int32_t ch[4][FLAC_BLOCK], scratch[FLAC_BLOCK];   /* left, right, mid, side */
	if (n == 0 || n > FLAC_BLOCK) return 0;
	for (uint32_t i = 0; i < n; i++) {
		int32_t l = pcm[2 * i], r = pcm[2 * i + 1];
		ch[0][i] = l; ch[1][i] = r;
		ch[2][i] = (l + r) >> 1; ch[3][i] = l - r;
	}
	struct plan p[4];
	for (int c = 0; c < 4; c++) plan_channel(ch[c], n, c == 3 ? 17 : 16, scratch, &p[c]);
	/* channel assignment: 1 = left/right, 8 = left/side, 9 = side/right, 10 = mid/side */
	uint64_t cost[4] = { p[0].bits + p[1].bits, p[0].bits + p[3].bits, p[3].bits + p[1].bits, p[2].bits + p[3].bits };
	static const int assign[4] = { 1, 8, 9, 10 }, first[4] = { 0, 0, 3, 2 }, second[4] = { 1, 3, 1, 3 };
	int a = 0;
	for (int i = 1; i < 4; i++) if (cost[i] < cost[a]) a = i;

	struct bw w = { out, 0, 0, 0 };
	bw_put(&w, 15, 0x7ffc);                                    /* sync code, reserved 0 */
	bw_put(&w, 1, 0);                                          /* fixed block size */
	int small = n != FLAC_BLOCK;
	bw_put(&w, 4, small ? 7 : 12);                             /* 4096 frames, or the count in 16 bits after the number */
	bw_put(&w, 4, f->rate ? 0 : 10); /* STREAMINFO or 48000 Hz */
	bw_put(&w, 4, (uint32_t)assign[a]);
	bw_put(&w, 3, 4);                                          /* 16 bits a sample */
	bw_put(&w, 1, 0);
	put_utf8(&w, f->frame_no);
	if (small) bw_put(&w, 16, n - 1);
	bw_put(&w, 8, crc8(out, w.o));
	int c1 = first[a], c2 = second[a];
	write_channel(&w, ch[c1], n, c1 == 3 ? 17 : 16, &p[c1], scratch);
	write_channel(&w, ch[c2], n, c2 == 3 ? 17 : 16, &p[c2], scratch);
	bw_align(&w);
	uint16_t c = crc16(out, w.o);
	out[w.o++] = (uint8_t)(c >> 8);
	out[w.o++] = (uint8_t)c;
	f->frame_no++;
	f->samples += n;
	if (!f->min_size || w.o < f->min_size) f->min_size = (uint32_t)w.o;
	if (w.o > f->max_size) f->max_size = (uint32_t)w.o;
	return w.o;
}

void flac_streaminfo(const struct flac *f, uint8_t out[34])
{
	struct bw w = { out, 0, 0, 0 };
	bw_put(&w, 16, FLAC_BLOCK);                                /* the smallest block (the last one does not count) */
	bw_put(&w, 16, FLAC_BLOCK);
	bw_put(&w, 24, f->min_size);
	bw_put(&w, 24, f->max_size);
	bw_put(&w, 20, f->rate ? f->rate : FLAC_RATE);
	bw_put(&w, 3, 1);                                          /* 2 channels */
	bw_put(&w, 5, 15);                                         /* 16 bits */
	bw_put(&w, 4, (uint32_t)(f->samples >> 32));
	bw_put(&w, 32, (uint32_t)f->samples);
	memset(out + 18, 0, 16);                                   /* no MD5 signature (allowed: "unknown") */
}
