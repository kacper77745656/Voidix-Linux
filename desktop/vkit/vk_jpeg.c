/* Our own small JPEG reader (maintainer, 2026-11-22: "our own decoder, as light as possible"), for wallpapers made from the
 * user's photos. Baseline and extended sequential JPEGs with Huffman coding and 8-bit samples (what cameras and phones
 * write): grey or YCbCr, any sampling up to 2 x 2, restart markers, the Exif orientation (a photo taken with the phone turned
 * comes out the right way up). Refused with a reason: progressive JPEGs, arithmetic coding, 12-bit samples, lossless, CMYK.
 *
 * How it works (ITU-T T.81): the markers give the quantisation tables (DQT), the Huffman tables (DHT), the picture's size
 * and components (SOF0/SOF1) and the restart interval (DRI); after SOS the entropy-coded data follows: for each MCU, each
 * component's 8 x 8 blocks in order, each block a DC difference and up to 63 AC coefficients in zig-zag order. Each block is
 * dequantised and turned back into 64 samples (the inverse DCT, separable, in floating point with a table of cosines), and
 * written into the component's plane; then the planes are turned into RGB (chroma picked from the nearest sample when it is
 * subsampled: light, and invisible once the picture is made the screen's size).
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
};

struct comp {
	int id, h, v, tq, td, ta;
	int bw, bh;                       /* blocks across and down in the plane (whole MCUs) */
	uint8_t *plane;                   /* bw*8 x bh*8 samples */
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
	int restart;
	int orient;
	/* the bit reader over the entropy-coded data */
	const uint8_t *bp;
	uint32_t bits;
	int nbits;
	int marker;                       /* a marker was met in the data: no more bits from it */
};

static int fail(struct jpg *j, const char *why)
{
	if (j->err && j->errlen) snprintf(j->err, j->errlen, "%s", why);
	return -1;
}

static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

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
	t->maxcode[17] = 0x7fffffff;
	t->have = 1;
	return 0;
}

/* ---- the bit reader --------------------------------------------------------------------------------------------------------- */

static void fill(struct jpg *j)
{
	while (j->nbits <= 24) {
		int b = 0;
		if (!j->marker && j->bp < j->end) {
			b = *j->bp++;
			if (b == 0xff) {
				int nx = j->bp < j->end ? *j->bp : 0;
				if (nx == 0) j->bp++;                          /* a stuffed zero: the byte is a real 0xFF */
				else { j->marker = 1; j->bp--; b = 0; }        /* a marker: stop here (it is read by its owner) */
			}
		}
		j->bits |= (uint32_t)b << (24 - j->nbits);
		j->nbits += 8;
	}
}

static int getbits(struct jpg *j, int n)
{
	if (!n) return 0;
	fill(j);
	int v = (int)(j->bits >> (32 - n));
	j->bits <<= n;
	j->nbits -= n;
	return v;
}

/* A value of n bits, with the sign rule of JPEG (a leading 0 bit means negative). */
static int extend(int v, int n) { return n && v < (1 << (n - 1)) ? v - (1 << n) + 1 : v; }

static int decode(struct jpg *j, const struct huff *t)
{
	fill(j);
	int look = (int)(j->bits >> 23);
	if (t->fast[look]) {
		int len = t->fast[look] >> 8;
		j->bits <<= len;
		j->nbits -= len;
		return t->fast[look] & 255;
	}
	int code = 0;
	for (int len = 1; len <= 16; len++) {
		code = code << 1 | (int)(j->bits >> 31);
		j->bits <<= 1;
		j->nbits--;
		if (code <= t->maxcode[len]) return t->vals[t->valptr[len] + code - t->mincode[len]];
	}
	return -1;                                                  /* no code matches: the data is broken */
}

/* ---- blocks ------------------------------------------------------------------------------------------------------------- */

static float idct_cos[8][8];                                  /* c(u) cos((2x + 1) u pi / 16) / 2 */

static void idct_init(void)
{
	static int done;
	if (done) return;
	for (int x = 0; x < 8; x++)
		for (int u = 0; u < 8; u++)
			idct_cos[x][u] = (u ? 1.0f : (float)M_SQRT1_2) * cosf((float)((2 * x + 1) * u) * (float)M_PI / 16.0f) / 2.0f;
	done = 1;
}

static void idct_put(const float *in, uint8_t *out, int stride)
{
	float tmp[64];
	for (int y = 0; y < 8; y++)                               /* rows: each row of coefficients to 8 values */
		for (int x = 0; x < 8; x++) {
			float s = 0;
			for (int u = 0; u < 8; u++) s += idct_cos[x][u] * in[y * 8 + u];
			tmp[y * 8 + x] = s;
		}
	for (int x = 0; x < 8; x++)                               /* then the columns */
		for (int y = 0; y < 8; y++) {
			float s = 0;
			for (int v = 0; v < 8; v++) s += idct_cos[y][v] * tmp[v * 8 + x];
			int p = (int)lrintf(s + 128.0f);
			out[y * stride + x] = (uint8_t)(p < 0 ? 0 : p > 255 ? 255 : p);
		}
}

static int block(struct jpg *j, struct comp *c, uint8_t *out, int stride)
{
	float coef[64] = { 0 };
	const uint16_t *q = j->q[c->tq];
	int s = decode(j, &j->dc[c->td]);
	if (s < 0 || s > 11) return fail(j, "the picture data is damaged (DC)");
	c->dc += extend(getbits(j, s), s);
	coef[0] = (float)(c->dc * q[0]);
	for (int k = 1; k < 64;) {
		int rs = decode(j, &j->ac[c->ta]);
		if (rs < 0) return fail(j, "the picture data is damaged (AC)");
		int r = rs >> 4, sz = rs & 15;
		if (!sz) {
			if (r != 15) break;                               /* end of block */
			k += 16;
			continue;
		}
		k += r;
		if (k > 63) return fail(j, "the picture data is damaged (too many coefficients)");
		coef[zigzag[k]] = (float)(extend(getbits(j, sz), sz) * q[k]);
		k++;
	}
	idct_put(coef, out, stride);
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

static int scan(struct jpg *j)
{
	idct_init();
	int n = 0;
	for (int my = 0; my < j->mcuy; my++)
		for (int mx = 0; mx < j->mcux; mx++) {
			if (j->restart && n && n % j->restart == 0 && restart(j)) return -1;
			n++;
			for (int ci = 0; ci < j->nc; ci++) {
				struct comp *c = &j->c[ci];
				int stride = c->bw * 8;
				for (int by = 0; by < c->v; by++)
					for (int bx = 0; bx < c->h; bx++) {
						int x = (mx * c->h + bx) * 8, y = (my * c->v + by) * 8;
						if (block(j, c, c->plane + (size_t)y * stride + x, stride)) return -1;
					}
			}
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
	struct jpg *j = calloc(1, sizeof *j);
	if (!j) { if (err && errlen) snprintf(err, errlen, "out of memory"); return NULL; }
	j->p = data; j->end = data + len; j->err = err; j->errlen = errlen; j->orient = 1;
	struct vk_image *im = NULL;
	if (read_markers(j, max_side)) goto out;
	j->mcux = (j->w + 8 * j->hmax - 1) / (8 * j->hmax);
	j->mcuy = (j->h + 8 * j->vmax - 1) / (8 * j->vmax);
	for (int i = 0; i < j->nc; i++) {
		struct comp *c = &j->c[i];
		c->bw = j->mcux * c->h; c->bh = j->mcuy * c->v;
		c->plane = malloc((size_t)c->bw * 8 * (size_t)c->bh * 8);
		if (!c->plane) { fail(j, "out of memory"); goto out; }
	}
	if (scan(j)) goto out;
	int rot = j->orient >= 5;                                 /* 5..8: the sides swap */
	int ow = rot ? j->h : j->w, oh = rot ? j->w : j->h;
	im = malloc(sizeof *im);
	if (im) im->pix = malloc((size_t)ow * oh * 4);
	if (!im || !im->pix) { free(im); im = NULL; fail(j, "out of memory"); goto out; }
	im->w = ow; im->h = oh;
	for (int y = 0; y < j->h; y++)
		for (int x = 0; x < j->w; x++) {
			int r, g, b;
			const struct comp *c0 = &j->c[0];
			int Y = c0->plane[(size_t)(y * c0->v / j->vmax) * c0->bw * 8 + x * c0->h / j->hmax];
			if (j->nc == 1) r = g = b = Y;
			else {
				const struct comp *c1 = &j->c[1], *c2 = &j->c[2];
				int cb = c1->plane[(size_t)(y * c1->v / j->vmax) * c1->bw * 8 + x * c1->h / j->hmax] - 128;
				int cr = c2->plane[(size_t)(y * c2->v / j->vmax) * c2->bw * 8 + x * c2->h / j->hmax] - 128;
				r = Y + ((91881 * cr + 32768) >> 16);
				g = Y - ((22554 * cb + 46802 * cr - 32768) >> 16);
				b = Y + ((116130 * cb + 32768) >> 16);
				r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
			}
			/* where (x, y) goes for the Exif orientation (2: mirrored, 3: turned round, 4: upside down mirrored,
			   5: mirrored along the diagonal, 6: turned a quarter clockwise, 7: the other diagonal, 8: a quarter anticlockwise) */
			int X = x, Yy = y, W = j->w, H = j->h;
			switch (j->orient) {
			case 2: X = W - 1 - x; break;
			case 3: X = W - 1 - x; Yy = H - 1 - y; break;
			case 4: Yy = H - 1 - y; break;
			case 5: X = y; Yy = x; break;
			case 6: X = H - 1 - y; Yy = x; break;
			case 7: X = H - 1 - y; Yy = W - 1 - x; break;
			case 8: X = y; Yy = W - 1 - x; break;
			}
			im->pix[(size_t)Yy * ow + X] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
		}
out:
	for (int i = 0; i < 3; i++) free(j->c[i].plane);
	free(j);
	return im;
}
