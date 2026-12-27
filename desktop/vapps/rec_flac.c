/* rec_flac.c: the Screen Recorder's FLAC encoder (see rec_flac.h). Written from RFC 9639 (sections 9.1 frame header,
   9.2 subframes, 9.2.7 coded residual, 8.2 STREAMINFO). */
#include "rec_flac.h"
#include <string.h>

/* ---- bits (most significant first) --------------------------------------------------------------------------------- */

struct bw { uint8_t *p; size_t o; uint64_t acc; int n; };

static inline void bw_put(struct bw *w, int bits, uint32_t v)
{
	if (bits < 32) v &= (1u << bits) - 1;
	w->acc = w->acc << bits | v;
	w->n += bits;
	if (w->n < 32) return;
	w->n -= 32;
	uint32_t four = __builtin_bswap32((uint32_t)(w->acc >> w->n));
	memcpy(w->p + w->o, &four, 4);
	w->o += 4;
}

static void bw_flush(struct bw *w)                             /* all whole bytes */
{
	while (w->n >= 8) { w->n -= 8; w->p[w->o++] = (uint8_t)(w->acc >> w->n); }
}

static void bw_zeros(struct bw *w, uint32_t count)            /* (a long unary run) */
{
	while (count >= 24) { bw_put(w, 24, 0); count -= 24; }
	if (count) bw_put(w, (int)count, 0);
}

static void bw_align(struct bw *w) { bw_flush(w); if (w->n) bw_put(w, 8 - w->n, 0); bw_flush(w); }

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
	static uint16_t table[256];                                /* what a byte does (two threads making it make the same) */
	static int made;
	if (!__atomic_load_n(&made, __ATOMIC_ACQUIRE)) {
		for (int i = 0; i < 256; i++) {
			uint16_t c = (uint16_t)(i << 8);
			for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x8005 : c << 1);
			__atomic_store_n(&table[i], c, __ATOMIC_RELAXED);
		}
		__atomic_store_n(&made, 1, __ATOMIC_RELEASE);
	}
	uint16_t c = 0;
	for (size_t i = 0; i < n; i++) c = (uint16_t)(c << 8 ^ table[c >> 8 ^ p[i]]);
	return c;
}

/* ---- choosing how to code a channel ---------------------------------------------------------------------------------- */

#define MAX_PORDER 8

/* The fixed predictors (RFC 9639 9.2.5): the residual of each order is the differences of the one before, from its own first
   sample on. From order `from` to `to`. */
typedef int32_t i8 __attribute__((vector_size(32), aligned(4), may_alias));
typedef uint32_t u8x __attribute__((vector_size(32), aligned(4), may_alias));
typedef uint64_t u4x __attribute__((vector_size(32)));

static void residual(int32_t *r, uint32_t n, int from, int to)
{
	for (int order = from + 1; order <= to; order++) {
		uint32_t i = n;                                        /* (from the end: each needs the one before it unchanged) */
		for (; i >= (uint32_t)order + 8; i -= 8) *(i8 *)(r + i - 8) -= *(const i8 *)(r + i - 9);
		for (; i > (uint32_t)order; i--) r[i - 1] -= r[i - 2];
	}
}

static uint32_t zig(int32_t v) { return (uint32_t)(v << 1) ^ (uint32_t)(v >> 31); }

/* The sum of z[0..n) >> k. */
static uint64_t shifted(const uint32_t *z, uint32_t n, int k)
{
	uint64_t sum = 0;
	while (n >= 8) {                                           /* (512 values of 23 bits at most fit in 32) */
		uint32_t m = (n < 512 ? n : 512) & ~7u;
		u8x a = { 0 };
		for (uint32_t i = 0; i < m; i += 8) a += *(const u8x *)(z + i) >> k;
		u4x two = ((u4x)a & 0xffffffff) + ((u4x)a >> 32);
		sum += two[0] + two[1] + two[2] + two[3];
		z += m; n -= m;
	}
	while (n--) sum += *z++ >> k;
	return sum;
}

/* The Rice parameter the mean of n values with this sum asks for: the best one is it or a neighbour. */
static int estimate(uint64_t sum, uint32_t n)
{
	if (sum < 2 * (uint64_t)n) return 0;
	int est = __builtin_clzll(n) - __builtin_clzll(sum);
	if ((uint64_t)n << est > sum) est--;
	return est < 30 ? est : 30;
}

struct plan {
	int kind;                          /* 0 constant, 1 verbatim, 2 fixed */
	int order, porder;
	int k[1 << MAX_PORDER];
	uint64_t bits;
};

/* The partitioned residual z[order..n) (folded to 0, 1, 2 ...): the best partition order, its parameters and bits. The sums
   are taken once, over the smallest partitions; those of a bigger one are the sums of its two halves. (Until 2026-12-27 each
   of the 9 partition orders went over all samples four times.) */
static void plan_residual(const uint32_t *z, uint32_t n, int order, struct plan *p)
{
	static _Thread_local uint64_t sums[33][2 << MAX_PORDER];   /* [k]: partition order po from 1 << po on */
	uint8_t est[2 << MAX_PORDER];
	int most = 0, low = 30, high = 0;
	p->bits = UINT64_MAX;
	if (n <= (uint32_t)order) return;
	while (most < MAX_PORDER && !(n % (2u << most)) && n >> (most + 1) > (uint32_t)order) most++;
	for (int k = 0; k <= high; k++) {
		if (k && k < low) continue;
		uint32_t part = n >> most;
		for (uint32_t j = 0; j < 1u << most; j++) {
			uint32_t a = j ? j * part : (uint32_t)order;
			sums[k][(1u << most) + j] = shifted(z + a, (j + 1) * part - a, k);
		}
		for (uint32_t j = (1u << most) - 1; j; j--) sums[k][j] = sums[k][2 * j] + sums[k][2 * j + 1];
		if (k) continue;
		for (int po = 0; po <= most; po++) for (uint32_t j = 0; j < 1u << po; j++) {
			int e = est[(1u << po) + j] = (uint8_t)estimate(sums[0][(1u << po) + j], (n >> po) - (j ? 0 : (uint32_t)order));
			if (e - 1 < low) low = e - 1;
			if (e + 1 > high) high = e + 1 < 30 ? e + 1 : 30;
		}
	}
	for (int po = 0; po <= most; po++) {
		uint64_t bits = 2 + 4;
		int ks[1 << MAX_PORDER], wide = 0;
		for (uint32_t j = 0; j < 1u << po; j++) {
			uint32_t at = (1u << po) + j, count = (n >> po) - (j ? 0 : (uint32_t)order);
			uint64_t best = UINT64_MAX;
			for (int k = est[at] ? est[at] - 1 : 0; k <= est[at] + 1 && k <= 30; k++) {
				uint64_t b = (uint64_t)count * (uint64_t)(k + 1) + sums[k][at];
				if (b < best) { best = b; ks[j] = k; }
			}
			bits += best;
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
	memcpy(scratch, x, n * sizeof *x);
	for (int order = 0; order <= 4 && (uint32_t)order < n; order++) {
		static _Thread_local uint32_t z[FLAC_BLOCK];
		struct plan p;
		residual(scratch, n, order ? order - 1 : 0, order);
		uint32_t at = 0;
		for (; at + 8 <= n; at += 8) { i8 v = *(const i8 *)(scratch + at); *(u8x *)(z + at) = (u8x)(v << 1) ^ (u8x)(v >> 31); }
		for (; at < n; at++) z[at] = zig(scratch[at]);
		plan_residual(z, n, order, &p);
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
	memcpy(scratch, x, n * sizeof *x);
	residual(scratch, n, 0, p->order);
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
			uint32_t u = zig(scratch[i]), zeros = u >> k;
			if (zeros + (uint32_t)k < 32) { bw_put(w, (int)zeros + 1 + k, 1u << k | (u & ((1u << k) - 1))); continue; }
			bw_zeros(w, zeros);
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
	bw_flush(&w);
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
	bw_flush(&w);
	memset(out + 18, 0, 16);                                   /* no MD5 signature (allowed: "unknown") */
}
