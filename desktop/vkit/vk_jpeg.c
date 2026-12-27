/* Our own small JPEG reader, for wallpapers made from the
 * user's photos. Baseline and extended sequential JPEGs with Huffman coding and 8-bit samples (what cameras and phones
 * write): grey or YCbCr, any sampling up to 2 x 2, restart markers, the Exif orientation (a photo taken with the phone turned
 * comes out the right way up). Refused with a reason: progressive JPEGs, arithmetic coding, 12-bit samples, lossless, CMYK.
 *
 * How it works (ITU-T T.81): the markers give the quantisation tables (DQT), the Huffman tables (DHT), the picture's size
 * and components (SOF0/SOF1) and the restart interval (DRI); after SOS the entropy-coded data follows: for each MCU, each
 * component's 8 x 8 blocks in order, each block a DC difference and up to 63 AC coefficients in zig-zag order. Each block is
 * dequantised and turned back into 64 samples (the inverse DCT, separable, in floating point with a table of cosines, eight
 * samples at a time and only for the coefficients there are), and written into the component's plane, which holds one row of
 * MCUs; then that row is turned into RGB (chroma picked from the nearest sample when it is subsampled: light, and invisible
 * once the picture is made the screen's size), and the next one takes its place.
 *
 * Damaged data never reads outside the file or the planes: the bit reader returns zeros past the end, Huffman codes that
 * match nothing stop the picture, and every size is checked before anything is allocated (at most `max_side` pixels on a side
 * and 64 million pixels in all). Safe for untrusted files in that sense; Settings still decodes them in a process without
 * rights (see settings.c). See vk.h. */
#include "vk.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PIXELS (64u << 20)

static const uint8_t zigzag[64] = {
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

struct huff {
	int have;
	uint8_t vals[256];
	int maxcode[18];                  /* the largest code of each length, -1 if none */
	int valptr[17];                   /* where the values of each length start in vals */
	int mincode[17];
	uint16_t fast[512];               /* codes of up to 9 bits: (length << 8) | value, 0 = longer or none */
	int16_t whole[512];               /* a code and the coefficient after it, if both are in 9 bits: coefficient << 8 | run << 4 | bits */
};

struct comp {
	int id, h, v, tq, td, ta;
	int line;                         /* samples across (whole MCUs) */
	uint8_t *plane;                   /* line x v*cell samples: one row of MCUs */
	int dc;
};

struct jpg {
	const uint8_t *p, *end;           /* the file */
	char *err; size_t errlen;
	uint16_t q[4][64];
	int have_q[4];
	struct huff dc[4], ac[4];
	struct comp c[3];
	int nc, w, h, hmax, vmax, mcux, mcuy;
	int cell;                         /* 8: a block becomes 8 x 8 samples; 1: one, its average (vk_jpeg_decode_small) */
	int restart;
	int orient;
	/* the bit reader over the entropy-coded data */
	const uint8_t *bp;
	uint64_t bits;                    /* the next one on top */
	int nbits;
	int marker;                       /* a marker was met in the data: no more bits from it */
};

static int fail(struct jpg *j, const char *why)
{
	if (j->err && j->errlen) snprintf(j->err, j->errlen, "%s", why);
	return -1;
}

static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

/* A value of n bits, with the sign rule of JPEG (a leading 0 bit means negative). */
static int extend(int v, int n) { return n && v < (1 << (n - 1)) ? v - (1 << n) + 1 : v; }

/* ---- Huffman tables ------------------------------------------------------------------------------------------------------ */

static int build_huff(struct huff *t, const uint8_t *counts, const uint8_t *vals, int n)
{
	memcpy(t->vals, vals, (size_t)n);
	memset(t->fast, 0, sizeof t->fast);
	int code = 0, k = 0;
	for (int len = 1; len <= 16; len++) {
		t->valptr[len] = k;
		t->mincode[len] = code;
		if (code + counts[len - 1] > (1 << len)) return -1;  /* more codes than fit in this many bits: a broken table */
		if (counts[len - 1]) {
			for (int i = 0; i < counts[len - 1]; i++, k++, code++) {
				if (len <= 9) {
					int shift = 9 - len;
					for (int f = code << shift; f < (code + 1) << shift; f++) t->fast[f] = (uint16_t)(len << 8 | t->vals[k]);
				}
			}
			t->maxcode[len] = code - 1;
		} else t->maxcode[len] = -1;
		code <<= 1;
	}
	for (int f = 0; f < 512; f++) {                         /* (for the AC tables) */
		int len = t->fast[f] >> 8, run = t->fast[f] >> 4 & 15, sz = t->fast[f] & 15;
		t->whole[f] = 0;
		if (!len || !sz || len + sz > 9) continue;
		int v = extend(f >> (9 - len - sz) & ((1 << sz) - 1), sz);
		if (v >= -128 && v < 128) t->whole[f] = (int16_t)(v * 256 + run * 16 + len + sz);
	}
	t->maxcode[17] = 0x7fffffff;
	t->have = 1;
	return 0;
}

/* ---- the bit reader --------------------------------------------------------------------------------------------------------- */

/* At least 48 bits: enough for a code (16) and a value (16), and often for the next ones too. */
static void fill(struct jpg *j)
{
	if (j->end - j->bp >= 8) {                                /* whole bytes at once if none of them is 0xFF */
		uint64_t v;
		memcpy(&v, j->bp, 8);
		if (!((~v - 0x0101010101010101u) & v & 0x8080808080808080u)) {
			int n = (64 - j->nbits) >> 3;
			j->bits |= __builtin_bswap64(v) >> j->nbits;
			j->bp += n;
			j->nbits += 8 * n;                                /* (a byte that did not fit whole left some bits too: the same come again) */
			return;
		}
	}
	while (j->nbits <= 56) {
		int b = 0;
		if (!j->marker && j->bp < j->end) {
			b = *j->bp++;
			if (b == 0xff) {
				int nx = j->bp < j->end ? *j->bp : 0;
				if (nx == 0) j->bp++;                          /* a stuffed zero: the byte is a real 0xFF */
				else { j->marker = 1; j->bp--; b = 0; }        /* a marker: stop here (it is read by its owner) */
			}
		}
		j->bits |= (uint64_t)b << (56 - j->nbits);
		j->nbits += 8;
	}
}

static int getbits(struct jpg *j, int n)                      /* (after decode, which has filled up) */
{
	if (!n) return 0;
	int v = (int)(j->bits >> (64 - n));
	j->bits <<= n;
	j->nbits -= n;
	return v;
}

static int decode(struct jpg *j, const struct huff *t)
{
	if (j->nbits < 32) fill(j);
	int look = (int)(j->bits >> 55);
	if (t->fast[look]) {
		int len = t->fast[look] >> 8;
		j->bits <<= len;
		j->nbits -= len;
		return t->fast[look] & 255;
	}
	int code = 0;
	for (int len = 1; len <= 16; len++) {
		code = code << 1 | (int)(j->bits >> 63);
		j->bits <<= 1;
		j->nbits--;
		if (code <= t->maxcode[len]) return t->vals[t->valptr[len] + code - t->mincode[len]];
	}
	return -1;                                                  /* no code matches: the data is broken */
}

/* ---- blocks ------------------------------------------------------------------------------------------------------------- */

typedef float f8 __attribute__((vector_size(32)));
typedef int32_t i8 __attribute__((vector_size(32)));
typedef uint8_t b8 __attribute__((vector_size(8)));

static f8 idct_cos[8];                                        /* [u][x]: c(u) cos((2x + 1) u pi / 16) / 2 */

static void idct_init(void)
{
	if (idct_cos[0][0] != 0) return;
	for (int x = 0; x < 8; x++)
		for (int u = 0; u < 8; u++)
			idct_cos[u][x] = (u ? 1.0f : (float)M_SQRT1_2) * cosf((float)((2 * x + 1) * u) * (float)M_PI / 16.0f) / 2.0f;
}

static inline b8 samples(f8 s)                                /* rounded to the nearest whole number and kept in 0 ... 255 */
{
	i8 p = (i8)(s + 128.0f + 12582912.0f) - 0x4B400000;       /* (1.5 * 2^23: the whole number is in the last bits then) */
	p &= p > 0;
	p |= p > 255;
	return __builtin_convertvector(p & 255, b8);
}

/* A block's 64 samples from its coefficients; ROWS and COLS: bit n is set if row (column) n may have others than 0. */
static void idct_put(const f8 *in, unsigned rows, unsigned cols, uint8_t *out, int stride)
{
	if (rows == 1 && cols == 1) {                             /* one colour */
		b8 p = samples(idct_cos[0] * in[0][0] * idct_cos[0][0]);
		for (int y = 0; y < 8; y++) memcpy(out + y * stride, &p, 8);
		return;
	}
	f8 half[8] = { 0 };
	for (; rows; rows &= rows - 1) {                          /* the columns, all eight side by side */
		int v = __builtin_ctz(rows);
		for (int y = 0; y < 8; y++) half[y] += idct_cos[v][y] * in[v];
	}
	for (int y = 0; y < 8; y++) {                             /* then each row */
		f8 s = { 0 };
		for (unsigned c = cols; c; c &= c - 1) {
			int u = __builtin_ctz(c);
			s += half[y][u] * idct_cos[u];
		}
		b8 p = samples(s);
		memcpy(out + y * stride, &p, 8);
	}
}

static int block(struct jpg *j, struct comp *c, uint8_t *out, int stride)
{
	f8 coef[8] = { 0 };
	unsigned rows = 1, cols = 1;
	const uint16_t *q = j->q[c->tq];
	const struct huff *ac = &j->ac[c->ta];
	int s = decode(j, &j->dc[c->td]);
	if (s < 0 || s > 11) return fail(j, "the picture data is damaged (DC)");
	c->dc += extend(getbits(j, s), s);
	coef[0][0] = (float)(c->dc * q[0]);
	for (int k = 1; k < 64; k++) {
		if (j->nbits < 32) fill(j);
		int v = ac->whole[j->bits >> 55];
		if (v) {
			j->bits <<= v & 15;
			j->nbits -= v & 15;
			k += v >> 4 & 15;
			v >>= 8;
		} else {
			int rs = decode(j, ac);
			if (rs < 0) return fail(j, "the picture data is damaged (AC)");
			k += rs >> 4;
			if (!(rs & 15)) {
				if (rs != 0xf0) break;                        /* end of block */
				continue;
			}
			v = extend(getbits(j, rs & 15), rs & 15);
		}
		if (k > 63) return fail(j, "the picture data is damaged (too many coefficients)");
		if (j->cell == 1) continue;
		int z = zigzag[k];
		coef[z >> 3][z & 7] = (float)(v * q[k]);
		rows |= 1u << (z >> 3);
		cols |= 1u << (z & 7);
	}
	if (j->cell == 1) *out = samples(coef[0] / 8)[0];
	else idct_put(coef, rows, cols, out, stride);
	return 0;
}

/* After each restart interval the data is byte-aligned, a marker RST0..7 follows and the DC predictions start again. */
static int restart(struct jpg *j)
{
	j->bits = 0;
	j->nbits = 0;
	if (j->bp + 1 < j->end && j->bp[0] == 0xff && j->bp[1] >= 0xd0 && j->bp[1] <= 0xd7) j->bp += 2;
	else {                                                    /* look a little further for it (some encoders pad) */
		const uint8_t *p = j->bp;
		while (p + 1 < j->end && !(p[0] == 0xff && p[1] >= 0xd0 && p[1] <= 0xd7) && p - j->bp < 16) p++;
		if (p + 1 >= j->end || !(p[0] == 0xff && p[1] >= 0xd0 && p[1] <= 0xd7)) return fail(j, "a restart marker is missing");
		j->bp = p + 2;
	}
	j->marker = 0;
	for (int i = 0; i < j->nc; i++) j->c[i].dc = 0;
	return 0;
}

/* One row of a component's samples as wide as the picture (`wide` has room for that). */
static const uint8_t *row_of(const struct jpg *j, const struct comp *c, int y, uint8_t *wide)
{
	const uint8_t *s = c->plane + (size_t)(y * c->v / j->vmax) * (size_t)c->line;
	if (c->h == j->hmax) return s;
	for (int i = 0; i < c->line; i += 8) {
		b8 v;
		memcpy(&v, s + i, 8);
		b8 a = __builtin_shuffle(v, (b8){ 0, 0, 1, 1, 2, 2, 3, 3 }), b = __builtin_shuffle(v, (b8){ 4, 4, 5, 5, 6, 6, 7, 7 });
		memcpy(wide + 2 * i, &a, 8);
		memcpy(wide + 2 * i + 8, &b, 8);
	}
	return wide;
}

static inline i8 ints(const uint8_t *p) { b8 v; memcpy(&v, p, 8); return __builtin_convertvector(v, i8); }
static inline i8 inside(i8 v) { v &= v > 0; return (v | (v > 255)) & 255; }

/* A row's pixels, eight at a time (up to seven more than the picture is wide). */
static void colours(const struct jpg *j, int y, uint8_t *wide, uint32_t *out)
{
	int room = j->mcux * j->hmax * j->cell + 16;
	const uint8_t *a = row_of(j, &j->c[0], y, wide), *b = j->nc == 1 ? NULL : row_of(j, &j->c[1], y, wide + room), *c = b ? row_of(j, &j->c[2], y, wide + 2 * room) : NULL;
	for (int x = 0; x < j->w; x += 8) {
		i8 Y = ints(a + x), p;
		if (!b) p = Y * 0x010101;
		else {
			i8 cb = ints(b + x) - 128, cr = ints(c + x) - 128;
			p = inside(Y + ((91881 * cr + 32768) >> 16)) << 16 | inside(Y - ((22554 * cb + 46802 * cr - 32768) >> 16)) << 8 | inside(Y + ((116130 * cb + 32768) >> 16));
		}
		p |= (int32_t)0xff000000;
		memcpy(out + x, &p, 32);
	}
}

/* Where the pixel (x, y) goes for the Exif orientation: to first + x * dx + y * dy. (2: mirrored, 3: turned round, 4: upside
   down mirrored, 5: mirrored along the diagonal, 6: turned a quarter clockwise, 7: the other diagonal, 8: a quarter
   anticlockwise.) */
struct way { ptrdiff_t first, dx, dy; };

static struct way way_of(int orient, ptrdiff_t w, ptrdiff_t h)
{
	switch (orient) {
	case 2: return (struct way){ w - 1, -1, w };
	case 3: return (struct way){ w * h - 1, -1, -w };
	case 4: return (struct way){ w * (h - 1), 1, -w };
	case 5: return (struct way){ 0, h, 1 };
	case 6: return (struct way){ h - 1, h, -1 };
	case 7: return (struct way){ w * h - 1, -h, -1 };
	case 8: return (struct way){ h * (w - 1), -h, 1 };
	}
	return (struct way){ 0, 1, w };
}

/* Each row of MCUs: its blocks, then its pixels (turned the right way up by way of `band`). */
static int scan(struct jpg *j, uint32_t *pix, uint8_t *wide, uint32_t *band)
{
	struct way way = way_of(j->orient, j->w, j->h);
	int n = 0, high = j->cell * j->vmax, bw = j->mcux * j->hmax * j->cell;
	idct_init();
	for (int my = 0; my < j->mcuy; my++) {
		for (int mx = 0; mx < j->mcux; mx++) {
			if (j->restart && n && n % j->restart == 0 && restart(j)) return -1;
			n++;
			for (int ci = 0; ci < j->nc; ci++) {
				struct comp *c = &j->c[ci];
				int stride = c->line;
				for (int by = 0; by < c->v; by++)
					for (int bx = 0; bx < c->h; bx++)
						if (block(j, c, c->plane + (size_t)(by * j->cell) * (size_t)stride + (mx * c->h + bx) * j->cell, stride)) return -1;
			}
		}
		int y0 = my * high, rows = j->h - y0 < high ? j->h - y0 : high;
		for (int y = 0; y < rows; y++) colours(j, y, wide, band ? band + y * bw : pix + (size_t)(y0 + y) * (size_t)j->w);
		for (int x = 0; band && x < j->w; x++)
			for (int y = 0; y < rows; y++) pix[way.first + x * way.dx + (y0 + y) * way.dy] = band[y * bw + x];
	}
	return 0;
}

/* ---- the markers ---------------------------------------------------------------------------------------------------------- */

/* The Exif orientation (APP1 "Exif\0\0", the TIFF header, IFD0's tag 0x0112): 1 is upright. */
static void exif(struct jpg *j, const uint8_t *d, int n)
{
	if (n < 14 || memcmp(d, "Exif\0\0", 6)) return;
	const uint8_t *t = d + 6;
	int tl = n - 6, le = t[0] == 'I';
	if (!(le && t[1] == 'I') && !(t[0] == 'M' && t[1] == 'M')) return;
#define U16(p) (le ? (p)[0] | (p)[1] << 8 : (p)[0] << 8 | (p)[1])
#define U32(p) (le ? (uint32_t)(p)[0] | (uint32_t)(p)[1] << 8 | (uint32_t)(p)[2] << 16 | (uint32_t)(p)[3] << 24 : (uint32_t)(p)[0] << 24 | (uint32_t)(p)[1] << 16 | (uint32_t)(p)[2] << 8 | (uint32_t)(p)[3])
	uint32_t off = U32(t + 4);
	if (off + 2 > (uint32_t)tl) return;
	int count = U16(t + off);
	for (int i = 0; i < count && off + 2 + (uint32_t)(i + 1) * 12 <= (uint32_t)tl; i++) {
		const uint8_t *e = t + off + 2 + i * 12;
		if (U16(e) == 0x0112) { int v = U16(e + 8); if (v >= 1 && v <= 8) j->orient = v; return; }
	}
#undef U16
#undef U32
}

static int read_markers(struct jpg *j, int max_side)
{
	const uint8_t *p = j->p;
	if (j->end - p < 4 || p[0] != 0xff || p[1] != 0xd8) return fail(j, "not a JPEG file");
	p += 2;
	int have_sof = 0;
	for (;;) {
		while (p < j->end && *p != 0xff) p++;                  /* (junk between markers is skipped, as other readers do) */
		while (p < j->end && *p == 0xff) p++;
		if (p >= j->end) return fail(j, "the file ends before the picture data");
		int m = *p++;
		if (m == 0xd8 || (m >= 0xd0 && m <= 0xd7) || m == 0x01) continue;
		if (m == 0xd9) return fail(j, "the file has no picture data");
		if (j->end - p < 2) return fail(j, "a marker runs past the end of the file");
		int len = be16(p);
		if (len < 2 || len > j->end - p) return fail(j, "a marker runs past the end of the file");
		const uint8_t *d = p + 2;
		int n = len - 2;
		p += len;
		if (m == 0xe1) exif(j, d, n);
		else if (m == 0xdb) {                                  /* DQT */
			while (n > 0) {
				int pq = d[0] >> 4, tq = d[0] & 15, sz = pq ? 128 : 64;
				if (tq > 3 || n < 1 + sz) return fail(j, "a quantisation table is damaged");
				for (int k = 0; k < 64; k++) j->q[tq][k] = pq ? (uint16_t)be16(d + 1 + 2 * k) : d[1 + k];
				j->have_q[tq] = 1;
				d += 1 + sz; n -= 1 + sz;
			}
		} else if (m == 0xc4) {                                /* DHT */
			while (n > 0) {
				if (n < 17) return fail(j, "a Huffman table is damaged");
				int tc = d[0] >> 4, th = d[0] & 15, total = 0;
				for (int i = 0; i < 16; i++) total += d[1 + i];
				if (tc > 1 || th > 3 || total > 256 || n < 17 + total) return fail(j, "a Huffman table is damaged");
				if (build_huff(tc ? &j->ac[th] : &j->dc[th], d + 1, d + 17, total)) return fail(j, "a Huffman table is damaged");
				d += 17 + total; n -= 17 + total;
			}
		} else if (m == 0xdd) {                                /* DRI */
			if (n < 2) return fail(j, "the restart interval is damaged");
			j->restart = be16(d);
		} else if (m == 0xc0 || m == 0xc1) {                   /* SOF0, SOF1 */
			if (n < 6 || d[0] != 8) return fail(j, "only 8-bit JPEGs are read");
			j->h = be16(d + 1); j->w = be16(d + 3); j->nc = d[5];
			if (j->nc != 1 && j->nc != 3) return fail(j, "only grey and colour (YCbCr) JPEGs are read (not CMYK)");
			if (n < 6 + 3 * j->nc) return fail(j, "the picture header is damaged");
			if (j->w < 1 || j->h < 1) return fail(j, "the picture has no size");
			if (j->w > max_side || j->h > max_side || (unsigned)j->w * (unsigned)j->h > MAX_PIXELS) return fail(j, "the picture is too big");
			j->hmax = j->vmax = 1;
			for (int i = 0; i < j->nc; i++) {
				struct comp *c = &j->c[i];
				c->id = d[6 + 3 * i];
				c->h = d[7 + 3 * i] >> 4; c->v = d[7 + 3 * i] & 15;
				c->tq = d[8 + 3 * i];
				if (c->h < 1 || c->h > 2 || c->v < 1 || c->v > 2 || c->tq > 3) return fail(j, "this kind of colour sampling is not read");
				if (c->h > j->hmax) j->hmax = c->h;
				if (c->v > j->vmax) j->vmax = c->v;
			}
			have_sof = 1;
		} else if (m == 0xc2 || m == 0xc6 || m == 0xca || m == 0xce) return fail(j, "progressive JPEGs are not read yet");
		else if ((m >= 0xc3 && m <= 0xcf) && m != 0xc4 && m != 0xc8 && m != 0xcc) return fail(j, "this kind of JPEG (lossless or arithmetic coding) is not read");
		else if (m == 0xda) {                                  /* SOS: the picture data follows */
			if (!have_sof) return fail(j, "picture data before the picture header");
			if (n < 1 || d[0] != j->nc || n < 1 + 2 * j->nc + 3) return fail(j, "only JPEGs with all colours in one scan are read");
			for (int i = 0; i < j->nc; i++) {
				int id = d[1 + 2 * i], k;
				for (k = 0; k < j->nc && j->c[k].id != id; k++) {}
				if (k != i) return fail(j, "the scan's colours are not in the header's order");
				j->c[i].td = d[2 + 2 * i] >> 4; j->c[i].ta = d[2 + 2 * i] & 15;
				if (j->c[i].td > 3 || j->c[i].ta > 3 || !j->dc[j->c[i].td].have || !j->ac[j->c[i].ta].have || !j->have_q[j->c[i].tq])
					return fail(j, "a table the picture needs is missing");
			}
			j->bp = p;
			return 0;
		}
	}
}

/* ---- the whole picture ---------------------------------------------------------------------------------------------------- */

struct vk_image *vk_jpeg_decode(const uint8_t *data, size_t len, int max_side, char *err, size_t errlen)
{
	return vk_jpeg_decode_small(data, len, max_side, 0, err, errlen);
}

struct vk_image *vk_jpeg_decode_small(const uint8_t *data, size_t len, int max_side, int side, char *err, size_t errlen)
{
	struct jpg *j = calloc(1, sizeof *j);
	if (!j) { if (err && errlen) snprintf(err, errlen, "out of memory"); return NULL; }
	j->p = data; j->end = data + len; j->err = err; j->errlen = errlen; j->orient = 1;
	struct vk_image *im = NULL;
	uint32_t *pix = NULL, *band = NULL;
	uint8_t *wide = NULL;
	if (read_markers(j, max_side)) goto out;
	j->mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
	j->mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
	j->cell = 8;
	if (side > 0 && (j->w < j->h ? j->w : j->h) / 8 >= side) { j->cell = 1; j->w = (j->w + 7) / 8; j->h = (j->h + 7) / 8; }
	size_t across = (size_t)j->mcux * (size_t)j->hmax * (size_t)j->cell + 16;      /* (what is done eight at a time runs over) */
	int ok = (pix = malloc(((size_t)j->w * (size_t)j->h + 8) * 4)) && (wide = malloc(across * 3)) &&
	         (j->orient < 2 || (band = malloc(across * (size_t)j->cell * (size_t)j->vmax * 4 + 32)));
	for (int i = 0; ok && i < j->nc; i++) {
		struct comp *c = &j->c[i];
		c->line = j->mcux * c->h * j->cell;
		ok = (c->plane = malloc((size_t)c->line * (size_t)(c->v * j->cell) + 8)) != NULL;
	}
	if (!ok) { fail(j, "out of memory"); goto out; }
	if (scan(j, pix, wide, band)) goto out;
	if (!(im = calloc(1, sizeof *im))) { fail(j, "out of memory"); goto out; }
	int turned = j->orient >= 5;                              /* 5..8: the sides swap */
	im->w = turned ? j->h : j->w;
	im->h = turned ? j->w : j->h;
	im->pix = pix;
	pix = NULL;
out:
	for (int i = 0; i < 3; i++) free(j->c[i].plane);
	free(pix);
	free(band);
	free(wide);
	free(j);
	return im;
}
