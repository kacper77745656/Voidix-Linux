/* A small PNG reader for app icons (decision of 2026-10-18): plain 8-bit PNGs only, no interlacing, no palette; grey, grey
   with alpha, RGB and RGBA. Everything else is refused with a reason. The compressed data is inflated with zlib into a buffer
   whose size is worked out from the header first, so a file can never make this code use more memory than that size
   (at most 2048 x 2048 pixels). Chunk checksums are checked. See vk.h. */
#include "vk.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define MAX_SIDE 2048
#define MAX_FILE (16u << 20)
#define BIG_SIDE 8192                /* vk_png_decode_big: wallpapers (2026-11-22) */
#define BIG_FILE (256u << 20)

static void fail(char *err, size_t n, const char *why)
{
	if (err && n) snprintf(err, n, "%s", why);
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static int paeth(int a, int b, int c)
{
	int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
	return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static struct vk_image *png_decode(const uint8_t *data, size_t len, uint32_t max_side, size_t max_file, char *err, size_t errlen)
{
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	if (len < 8 || memcmp(data, sig, 8)) { fail(err, errlen, "not a PNG file"); return NULL; }
	size_t pos = 8;
	uint32_t w = 0, h = 0;
	int ctype = -1, have_hdr = 0, seen_idat = 0, ended = 0;
	uint8_t *idat = NULL;
	size_t idat_len = 0, idat_cap = 0;
	struct vk_image *im = NULL;
	uint8_t *raw = NULL;

	while (pos + 12 <= len) {
		uint32_t n = be32(data + pos);
		const uint8_t *type = data + pos + 4, *body = data + pos + 8;
		if (n > len - pos - 12) { fail(err, errlen, "a chunk runs past the end of the file"); goto bad; }
		if (be32(body + n) != (uint32_t)crc32(crc32(0, type, 4), body, n)) { fail(err, errlen, "a chunk has a wrong checksum"); goto bad; }
		if (!memcmp(type, "IHDR", 4)) {
			if (have_hdr || n != 13) { fail(err, errlen, "bad header"); goto bad; }
			w = be32(body); h = be32(body + 4);
			ctype = body[9];
			if (!w || !h || w > max_side || h > max_side) { fail(err, errlen, max_side == MAX_SIDE ? "the picture is empty or bigger than 2048 pixels" : "the picture is empty or bigger than 8192 pixels"); goto bad; }
			if (body[8] != 8) { fail(err, errlen, "only 8 bits per channel are accepted"); goto bad; }
			if (ctype != 0 && ctype != 2 && ctype != 4 && ctype != 6) { fail(err, errlen, "only grey, grey with alpha, RGB and RGBA are accepted"); goto bad; }
			if (body[10] != 0 || body[11] != 0) { fail(err, errlen, "unknown compression or filter method"); goto bad; }
			if (body[12] != 0) { fail(err, errlen, "interlaced pictures are not accepted"); goto bad; }
			have_hdr = 1;
		} else if (!memcmp(type, "IDAT", 4)) {
			if (!have_hdr) { fail(err, errlen, "data before the header"); goto bad; }
			if (idat_len + n > max_file) { fail(err, errlen, "too much data"); goto bad; }
			if (idat_len + n > idat_cap) {
				size_t cap = (idat_len + n) * 2;
				uint8_t *g = realloc(idat, cap);
				if (!g) { fail(err, errlen, "out of memory"); goto bad; }
				idat = g; idat_cap = cap;
			}
			memcpy(idat + idat_len, body, n);
			idat_len += n;
			seen_idat = 1;
		} else if (!memcmp(type, "IEND", 4)) {
			ended = 1;
			break;
		} else if (!(type[0] & 0x20)) {
			fail(err, errlen, "a chunk that must be understood is not known (a palette?)");
			goto bad;
		}
		pos += 12 + n;
	}
	if (!have_hdr || !seen_idat || !ended) { fail(err, errlen, "the file is incomplete"); goto bad; }

	int bpp = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 4 ? 2 : 4;
	size_t stride = (size_t)w * (size_t)bpp, want = (stride + 1) * h;
	raw = malloc(want);
	if (!raw) { fail(err, errlen, "out of memory"); goto bad; }
	z_stream z;
	memset(&z, 0, sizeof z);
	if (inflateInit(&z) != Z_OK) { fail(err, errlen, "zlib did not start"); goto bad; }
	z.next_in = idat; z.avail_in = (uInt)idat_len;
	z.next_out = raw; z.avail_out = (uInt)want;
	int zr = inflate(&z, Z_FINISH);
	size_t got = z.total_out;
	inflateEnd(&z);
	if (zr != Z_STREAM_END || got != want) { fail(err, errlen, "the picture data is damaged or the wrong size"); goto bad; }

	/* Undo the row filters in place. */
	for (uint32_t y = 0; y < h; y++) {
		uint8_t *row = raw + (size_t)y * (stride + 1);
		int f = row[0];
		uint8_t *cur = row + 1, *up = y ? raw + (size_t)(y - 1) * (stride + 1) + 1 : NULL;
		if (f > 4) { fail(err, errlen, "unknown row filter"); goto bad; }
		for (size_t i = 0; i < stride; i++) {
			int a = i >= (size_t)bpp ? cur[i - (size_t)bpp] : 0, b = up ? up[i] : 0, c = (up && i >= (size_t)bpp) ? up[i - (size_t)bpp] : 0;
			int add = f == 0 ? 0 : f == 1 ? a : f == 2 ? b : f == 3 ? (a + b) / 2 : paeth(a, b, c);
			cur[i] = (uint8_t)(cur[i] + add);
		}
	}

	im = malloc(sizeof *im);
	if (!im) { fail(err, errlen, "out of memory"); goto bad; }
	im->w = (int)w; im->h = (int)h;
	im->pix = malloc((size_t)w * h * 4);
	if (!im->pix) { fail(err, errlen, "out of memory"); free(im); im = NULL; goto bad; }
	for (uint32_t y = 0; y < h; y++) {
		const uint8_t *s = raw + (size_t)y * (stride + 1) + 1;
		uint32_t *d = im->pix + (size_t)y * w;
		for (uint32_t x = 0; x < w; x++, s += bpp) {
			unsigned r, g, b, a = 255;
			if (ctype == 0) r = g = b = s[0];
			else if (ctype == 4) { r = g = b = s[0]; a = s[1]; }
			else { r = s[0]; g = s[1]; b = s[2]; if (ctype == 6) a = s[3]; }
			d[x] = (uint32_t)a << 24 | ((r * a + 127) / 255) << 16 | ((g * a + 127) / 255) << 8 | ((b * a + 127) / 255);
		}
	}
bad:
	free(idat);
	free(raw);
	return im;
}

struct vk_image *vk_png_decode(const uint8_t *data, size_t len, char *err, size_t errlen)
{
	return png_decode(data, len, MAX_SIDE, MAX_FILE, err, errlen);
}

struct vk_image *vk_png_decode_big(const uint8_t *data, size_t len, char *err, size_t errlen)
{
	return png_decode(data, len, BIG_SIDE, BIG_FILE, err, errlen);
}

struct vk_image *vk_png_load(const char *path, char *err, size_t errlen)
{
	FILE *f = fopen(path, "rb");
	if (!f) { fail(err, errlen, "cannot open the file"); return NULL; }
	uint8_t *buf = NULL;
	size_t used = 0, cap = 0;
	for (;;) {
		if (used == cap) {
			if (cap >= MAX_FILE) { fclose(f); free(buf); fail(err, errlen, "the file is too big"); return NULL; }
			cap = cap ? cap * 2 : 16384;
			uint8_t *g = realloc(buf, cap);
			if (!g) { fclose(f); free(buf); fail(err, errlen, "out of memory"); return NULL; }
			buf = g;
		}
		size_t n = fread(buf + used, 1, cap - used, f);
		if (n == 0) break;
		used += n;
	}
	fclose(f);
	struct vk_image *im = vk_png_decode(buf, used, err, errlen);
	free(buf);
	return im;
}

void vk_image_free(struct vk_image *im)
{
	if (!im) return;
	free(im->pix);
	free(im);
}

/* Scale: area average when making smaller (every source pixel counts by the part of it that lies in the new pixel),
   straight-line mixing of the four nearest pixels when making bigger. Works on premultiplied pixels. */
struct vk_image *vk_image_scaled(const struct vk_image *im, int w, int h)
{
	if (!im || w <= 0 || h <= 0 || w > 4096 || h > 4096) return NULL;
	struct vk_image *out = malloc(sizeof *out);
	if (!out) return NULL;
	out->w = w; out->h = h;
	out->pix = malloc((size_t)w * (size_t)h * 4);
	if (!out->pix) { free(out); return NULL; }
	float sx = (float)im->w / (float)w, sy = (float)im->h / (float)h;
	int up = w >= im->w && h >= im->h;
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			float acc[4] = { 0, 0, 0, 0 };
			if (up) {
				float fx = ((float)x + 0.5f) * sx - 0.5f, fy = ((float)y + 0.5f) * sy - 0.5f;
				int x0 = (int)(fx < 0 ? 0 : fx), y0 = (int)(fy < 0 ? 0 : fy);
				int x1 = x0 + 1 < im->w ? x0 + 1 : x0, y1 = y0 + 1 < im->h ? y0 + 1 : y0;
				float tx = fx < 0 ? 0 : fx - (float)x0, ty = fy < 0 ? 0 : fy - (float)y0;
				const uint32_t *p[4] = { im->pix + (size_t)y0 * im->w + x0, im->pix + (size_t)y0 * im->w + x1,
				                         im->pix + (size_t)y1 * im->w + x0, im->pix + (size_t)y1 * im->w + x1 };
				float wt[4] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty };
				for (int k = 0; k < 4; k++)
					for (int c = 0; c < 4; c++) acc[c] += wt[k] * (float)((*p[k] >> (8 * c)) & 255);
			} else {
				float xa = (float)x * sx, xb = xa + sx, ya = (float)y * sy, yb = ya + sy, tot = 0;
				for (int j = (int)ya; j < im->h && (float)j < yb; j++) {
					float wy = fminf(yb, (float)j + 1) - fmaxf(ya, (float)j);
					for (int i = (int)xa; i < im->w && (float)i < xb; i++) {
						float wx = fminf(xb, (float)i + 1) - fmaxf(xa, (float)i), wt = wx * wy;
						uint32_t px = im->pix[(size_t)j * im->w + i];
						for (int c = 0; c < 4; c++) acc[c] += wt * (float)((px >> (8 * c)) & 255);
						tot += wt;
					}
				}
				if (tot > 0) for (int c = 0; c < 4; c++) acc[c] /= tot;
			}
			uint32_t o = 0;
			for (int c = 0; c < 4; c++) {
				int v = (int)(acc[c] + 0.5f);
				o |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << (8 * c);
			}
			/* premultiplied: no channel may exceed the alpha */
			unsigned a = o >> 24;
			for (int sh = 0; sh <= 16; sh += 8) if (((o >> sh) & 255) > a) o = (o & ~(255u << sh)) | (a << sh);
			out->pix[(size_t)y * (size_t)w + (size_t)x] = o;
		}
	}
	return out;
}

void vk_image_draw(struct vk_canvas *c, const struct vk_image *im, int x, int y)
{
	if (!im) return;
	struct vk_canvas src = { im->w, im->h, im->pix, 0 };
	vk_blit(c, &src, x, y);
}
