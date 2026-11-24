/* vzip: see vzip.h. The layout is PKWARE's APPNOTE: a local header and the data for each entry, then the central
 * directory, then the end record. Times are a fixed 1 January 2026 00:00, so the same document gives the same file. */
#include "vzip.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define DOS_TIME 0
#define DOS_DATE (((2026 - 1980) << 9) | (1 << 5) | 1)

static void grow(unsigned char **p, size_t *len, size_t *cap, int *failed, const void *d, size_t n)
{
	if (*failed) return;
	if (*len + n > *cap) {
		size_t c = *cap ? *cap : 4096;
		while (c < *len + n) c *= 2;
		unsigned char *q = realloc(*p, c);
		if (!q) { *failed = 1; return; }
		*p = q;
		*cap = c;
	}
	memcpy(*p + *len, d, n);
	*len += n;
}

static void le16(unsigned char *o, unsigned v) { o[0] = (unsigned char)v; o[1] = (unsigned char)(v >> 8); }
static void le32(unsigned char *o, uint32_t v) { le16(o, v & 0xffff); le16(o + 2, v >> 16); }

void vzip_init(struct vzip *z) { memset(z, 0, sizeof *z); }

void vzip_add(struct vzip *z, const char *name, const void *data, size_t n)
{
	if (z->failed) return;
	size_t nl = strlen(name);
	uint32_t crc = (uint32_t)crc32(0L, data, (uInt)n);
	/* deflate, raw (no zlib header), as zip wants */
	unsigned char *out = NULL;
	size_t outn = 0;
	int method = 0;
	z_stream s;
	memset(&s, 0, sizeof s);
	if (n > 64 && deflateInit2(&s, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) == Z_OK) {
		uLong bound = deflateBound(&s, (uLong)n);
		out = malloc(bound);
		if (out) {
			s.next_in = (Bytef *)data;
			s.avail_in = (uInt)n;
			s.next_out = out;
			s.avail_out = (uInt)bound;
			if (deflate(&s, Z_FINISH) == Z_STREAM_END && s.total_out < n) { outn = s.total_out; method = 8; }
		}
		deflateEnd(&s);
	}
	const void *body = method ? (const void *)out : data;
	size_t bodyn = method ? outn : n;
	uint32_t off = (uint32_t)z->len;
	unsigned char h[30];
	le32(h, 0x04034b50); le16(h + 4, 20); le16(h + 6, 0x0800); le16(h + 8, (unsigned)method);
	le16(h + 10, DOS_TIME); le16(h + 12, DOS_DATE); le32(h + 14, crc); le32(h + 18, (uint32_t)bodyn); le32(h + 22, (uint32_t)n);
	le16(h + 26, (unsigned)nl); le16(h + 28, 0);
	grow(&z->buf, &z->len, &z->cap, &z->failed, h, 30);
	grow(&z->buf, &z->len, &z->cap, &z->failed, name, nl);
	grow(&z->buf, &z->len, &z->cap, &z->failed, body, bodyn);
	unsigned char c[46];
	le32(c, 0x02014b50); le16(c + 4, 20); le16(c + 6, 20); le16(c + 8, 0x0800); le16(c + 10, (unsigned)method);
	le16(c + 12, DOS_TIME); le16(c + 14, DOS_DATE); le32(c + 16, crc); le32(c + 20, (uint32_t)bodyn); le32(c + 24, (uint32_t)n);
	le16(c + 28, (unsigned)nl); le16(c + 30, 0); le16(c + 32, 0); le16(c + 34, 0); le16(c + 36, 0); le32(c + 38, 0); le32(c + 42, off);
	grow(&z->dir, &z->dlen, &z->dcap, &z->failed, c, 46);
	grow(&z->dir, &z->dlen, &z->dcap, &z->failed, name, nl);
	z->n++;
	free(out);
}

unsigned char *vzip_finish(struct vzip *z, size_t *n)
{
	uint32_t doff = (uint32_t)z->len;
	grow(&z->buf, &z->len, &z->cap, &z->failed, z->dir, z->dlen);
	unsigned char e[22];
	le32(e, 0x06054b50); le16(e + 4, 0); le16(e + 6, 0); le16(e + 8, (unsigned)z->n); le16(e + 10, (unsigned)z->n);
	le32(e + 12, (uint32_t)z->dlen); le32(e + 16, doff); le16(e + 20, 0);
	grow(&z->buf, &z->len, &z->cap, &z->failed, e, 22);
	free(z->dir);
	z->dir = NULL;
	if (z->failed) { free(z->buf); z->buf = NULL; return NULL; }
	*n = z->len;
	return z->buf;
}

void vbuf_put(struct vbuf *b, const char *s, size_t n)
{
	if (b->failed) return;
	if (b->len + n + 1 > b->cap) {
		size_t c = b->cap ? b->cap : 4096;
		while (c < b->len + n + 1) c *= 2;
		char *q = realloc(b->p, c);
		if (!q) { b->failed = 1; return; }
		b->p = q;
		b->cap = c;
	}
	memcpy(b->p + b->len, s, n);
	b->len += n;
	b->p[b->len] = 0;
}

void vbuf_puts(struct vbuf *b, const char *s) { vbuf_put(b, s, strlen(s)); }

void vbuf_printf(struct vbuf *b, const char *fmt, ...)
{
	char t[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	if (n < 0) { b->failed = 1; return; }
	if ((size_t)n < sizeof t) { vbuf_put(b, t, (size_t)n); return; }
	char *big = malloc((size_t)n + 1);
	if (!big) { b->failed = 1; return; }
	va_start(ap, fmt);
	vsnprintf(big, (size_t)n + 1, fmt, ap);
	va_end(ap);
	vbuf_put(b, big, (size_t)n);
	free(big);
}

void vbuf_xml(struct vbuf *b, const char *s, size_t n)
{
	size_t from = 0;
	for (size_t i = 0; i < n; i++) {
		const char *r = s[i] == '&' ? "&amp;" : s[i] == '<' ? "&lt;" : s[i] == '>' ? "&gt;" : s[i] == '"' ? "&quot;" : NULL;
		if (!r) continue;
		vbuf_put(b, s + from, i - from);
		vbuf_puts(b, r);
		from = i + 1;
	}
	vbuf_put(b, s + from, n - from);
}
