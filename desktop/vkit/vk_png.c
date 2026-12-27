/* A small PNG reader for app icons (decision of 2026-10-18): plain 8-bit PNGs only, no interlacing, no palette; grey, grey
   with alpha, RGB and RGBA. Everything else is refused with a reason. The compressed data is inflated (our own vk_z.c,
   zlib before 2026-12-06) into a buffer
   whose size is worked out from the header first, so a file can never make this code use more memory than that size
   (at most 2048 x 2048 pixels). Chunk checksums are checked. See vk.h. */
#include "vk.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "vk_z.h"

#define MAX_SIDE 2048
#define MAX_FILE (16u << 20)
#define BIG_SIDE 8192                /* vk_png_decode_big: wallpapers (2026-11-22) */
#define BIG_FILE (256u << 20)

static void fail(char *err, size_t n, const char *why)
{
	if (err && n) snprintf(err, n, "%s", why);
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* ---- rows ---- */

typedef uint8_t b4 __attribute__((vector_size(4)));
typedef int16_t w4 __attribute__((vector_size(8)));
typedef uint8_t b16 __attribute__((vector_size(16)));
typedef uint32_t p4 __attribute__((vector_size(16)));
typedef uint16_t w16 __attribute__((vector_size(32)));

/* W pixels of a row as the file has them (BPP bytes each: grey, grey and alpha, RGB, RGBA) as pixels of ours, with ALPHA for
   those that have none. Four at a time, which reads up to 12 bytes past the row. */
static void spread(uint32_t *d, const uint8_t *s, int w, int bpp, uint32_t alpha)
{
	static const b16 order[5] = { [1] = { 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3 }, [2] = { 0, 0, 0, 1, 2, 2, 2, 3, 4, 4, 4, 5, 6, 6, 6, 7 },
	                              [3] = { 2, 1, 0, 0, 5, 4, 3, 3, 8, 7, 6, 6, 11, 10, 9, 9 }, [4] = { 2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15 } };
	uint32_t keep = bpp & 1 ? 0xFFFFFF : 0xFFFFFFFF;
	for (int i = 0; i < w; i += 4, s += 4 * bpp) {
		b16 v;
		memcpy(&v, s, 16);
		p4 p = ((p4)__builtin_shuffle(v, order[bpp]) & keep) | alpha;
		memcpy(d + i, &p, (size_t)(w - i < 4 ? w - i : 4) * 4);
	}
}

static inline w4 wide(uint32_t v) { return __builtin_convertvector((b4)v, w4); }
static inline w4 size_of(w4 v) { w4 below = v >> 15; return (v ^ below) - below; }

/* A row's pixels are the difference from what its filter expects of those left of them, above, and above left (0 outside; or
   EDGE, whose alpha is 255 in a picture that has none, so that it stays 255). */
static int undo(int filter, uint32_t *row, const uint32_t *up, int w, uint32_t edge)
{
	if (filter == 1) {                                   /* like the one left of it */
		b4 a = (b4)edge;
		for (int i = 0; i < w; i++) row[i] = (uint32_t)(a += (b4)row[i]);
	} else if (filter == 2) {                            /* like the one above */
		int i = 0;
		for (b16 v, u; i + 4 <= w; i += 4) { memcpy(&v, row + i, 16); memcpy(&u, up + i, 16); v += u; memcpy(row + i, &v, 16); }
		for (; i < w; i++) row[i] = (uint32_t)((b4)row[i] + (b4)up[i]);
	} else if (filter == 3) {                            /* halfway between these two */
		w4 a = wide(edge);
		for (int i = 0; i < w; i++) {
			a = (wide(row[i]) + ((a + wide(up[i])) >> 1)) & 255;
			row[i] = (uint32_t)__builtin_convertvector(a, b4);
		}
	} else if (filter == 4) {                            /* whichever of the three is nearest to left + above - above left */
		w4 a = wide(edge), c = a;
		for (int i = 0; i < w; i++) {
			w4 b = wide(up[i]), da = b - c, db = a - c, dc = size_of(da + db);
			da = size_of(da);
			db = size_of(db);
			w4 take_a = (da <= db) & (da <= dc), take_b = db <= dc;
			a = (wide(row[i]) + ((a & take_a) | (((b & take_b) | (c & ~take_b)) & ~take_a))) & 255;
			c = b;
			row[i] = (uint32_t)__builtin_convertvector(a, b4);
		}
	}
	return filter <= 4;
}

static void premultiply(uint32_t *d, const uint32_t *s, int w)
{
	for (int i = 0; i < w; i += 4) {
		size_t n = (size_t)(w - i < 4 ? w - i : 4) * 4;
		b16 v = { 0 };
		memcpy(&v, s + i, n);
		w16 x = __builtin_convertvector(v, w16);
		w16 a = __builtin_shuffle(x, (w16){ 3, 3, 3, 0, 7, 7, 7, 0, 11, 11, 11, 0, 15, 15, 15, 0 }) | (w16){ 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255 };
		x = x * a + 127;
		v = __builtin_convertvector((x + 1 + (x >> 8)) >> 8, b16);      /* divided by 255 */
		memcpy(d + i, &v, n);
	}
}

static struct vk_image *png_decode(const uint8_t *data, size_t len, uint32_t max_side, size_t max_file, char *err, size_t errlen)
{
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	if (len < 8 || memcmp(data, sig, 8)) { fail(err, errlen, "not a PNG file"); return NULL; }
	size_t pos = 8;
	uint32_t w = 0, h = 0;
	int ctype = -1, have_hdr = 0, seen_idat = 0, ended = 0;
	const uint8_t *idat = NULL;                          /* the picture's data: in the file, or if it is in pieces, put together */
	size_t idat_len = 0;
	struct vk_image *im = NULL;
	uint8_t *joined = NULL, *room = NULL;
	uint32_t *lines = NULL;

	while (pos + 12 <= len) {
		uint32_t n = be32(data + pos);
		const uint8_t *type = data + pos + 4, *body = data + pos + 8;
		if (n > len - pos - 12) { fail(err, errlen, "a chunk runs past the end of the file"); goto bad; }
		if (be32(body + n) != vk_crc32(vk_crc32(0, type, 4), body, n)) { fail(err, errlen, "a chunk has a wrong checksum"); goto bad; }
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
			if (seen_idat) {
				if (!joined) {
					joined = malloc(idat_len + (len - pos));      /* (no more than that can follow) */
					if (!joined) { fail(err, errlen, "out of memory"); goto bad; }
					idat = memcpy(joined, idat, idat_len);
				}
				memcpy(joined + idat_len, body, n);
			} else idat = body;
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

	/* The rows are inflated to the end of the picture's own memory, and become pixels from the front: they stay ahead of those
	   (a pixel has as many bytes as in the file, or more). Rows with alpha take the way over `lines`. */
	int bpp = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 4 ? 2 : 4, soft = !(bpp & 1), iw = (int)w;
	size_t stride = (size_t)w * (size_t)bpp + 1, want = stride * h, px = (size_t)w * h, ahead = (size_t)(4 - bpp) * px + 16;
	room = malloc(ahead + want + 16);
	lines = malloc((size_t)w * (soft ? 8 : 4));
	im = malloc(sizeof *im);
	if (!room || !lines || !im) { fail(err, errlen, "out of memory"); goto bad; }
	uint8_t *raw = room + ahead;
	if (vk_inflate(idat, idat_len, raw, want, 1) != (long)want) { fail(err, errlen, "the picture data is damaged or the wrong size"); goto bad; }
	uint32_t *pix = (uint32_t *)room, edge = soft ? 0 : 0xFF000000;
	const uint32_t *up = lines;
	for (uint32_t x = 0; x < w; x++) lines[x] = edge;
	for (uint32_t y = 0; y < h; y++, raw += stride, pix += w) {
		uint32_t *row = soft ? lines + (y & 1 ? 0 : w) : pix;
		int f = raw[0];
		spread(row, raw + 1, iw, bpp, f ? 0 : edge);
		if (!undo(f, row, up, iw, edge)) { fail(err, errlen, "unknown row filter"); goto bad; }
		if (soft) premultiply(pix, row, iw);
		up = row;
	}
	*im = (struct vk_image){ .w = iw, .h = (int)h, .pix = (uint32_t *)room };
	free(joined);
	free(lines);
	return im;
bad:
	free(joined);
	free(room);
	free(lines);
	free(im);
	return NULL;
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
	struct stat st;
	struct vk_image *im = NULL;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) fail(err, errlen, "cannot open the file");
	else if (st.st_size > MAX_FILE) fail(err, errlen, "the file is too big");
	else {
		size_t used = 0, size = (size_t)st.st_size;
		uint8_t *buf = malloc(size + 1);
		if (!buf) fail(err, errlen, "out of memory");
		for (ssize_t n; buf && used < size && (n = read(fd, buf + used, size - used)) > 0;) used += (size_t)n;
		if (buf) im = vk_png_decode(buf, used, err, errlen);
		free(buf);
	}
	if (fd >= 0) close(fd);
	return im;
}
