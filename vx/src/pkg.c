/* The .vx package format (version 1).
 *
 * The whole file is one zstd stream. Inside, little-endian:
 *   magic     8 bytes  "VXPKG\0" 0x01 0x00
 *   meta_len  u32, then meta_len bytes of "key = value" text
 *   count     u32, then count entries:
 *     type u8 ('f' file, 'd' dir, 'l' symlink), mode u32, size u64,
 *     sha256 32 bytes (zero for dirs/links),
 *     path_len u16 + path (relative, e.g. "usr/bin/vx"),
 *     link_len u16 + link target (symlinks only)
 *   then the data of every 'f' entry, in entry order.
 * Entries are sorted by path; nothing time- or owner-dependent is stored,
 * so the same input always gives the same bytes (reproducible). */
#define _GNU_SOURCE
#include "vx.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zstd.h>

static const unsigned char MAGIC[8] = { 'V', 'X', 'P', 'K', 'G', 0, 1, 0 };
#define ZLEVEL 19

void pkg_add_entry(struct pkg *p, struct entry e)
{
	if (p->n == p->cap) p->ent = xrealloc(p->ent, (p->cap = p->cap ? p->cap * 2 : 64) * sizeof *p->ent);
	p->ent[p->n++] = e;
}

void pkg_free(struct pkg *p)
{
	kv_free(&p->meta);
	for (size_t i = 0; i < p->n; i++) { free(p->ent[i].path); free(p->ent[i].link); free(p->ent[i].src); }
	free(p->ent);
	memset(p, 0, sizeof *p);
}

/* ---- writing: a buffered zstd compressor ---- */
struct zw { int fd; ZSTD_CCtx *cc; unsigned char in[1 << 17]; size_t inlen; unsigned char out[1 << 17]; int err; };

static void zw_flush(struct zw *w, ZSTD_EndDirective mode)
{
	if (w->err) { w->inlen = 0; return; }            /* the file is already bad: pkg_write reports it at the end */
	ZSTD_inBuffer in = { w->in, w->inlen, 0 };
	int done;
	do {
		ZSTD_outBuffer out = { w->out, sizeof w->out, 0 };
		size_t rem = ZSTD_compressStream2(w->cc, &out, &in, mode);
		if (ZSTD_isError(rem)) die("zstd: %s", ZSTD_getErrorName(rem));
		for (size_t o = 0; o < out.pos;) {
			ssize_t r = write(w->fd, w->out + o, out.pos - o);
			if (r < 0) { if (errno == EINTR) continue; w->err = 1; w->inlen = 0; return; }   /* e.g. a full disk */
			o += r;
		}
		done = mode == ZSTD_e_end ? rem == 0 : in.pos == in.size;
	} while (!done);
	w->inlen = 0;
}

static void zw_put(struct zw *w, const void *data, size_t len)
{
	const unsigned char *p = data;
	while (len) {
		size_t n = sizeof w->in - w->inlen;
		if (n > len) n = len;
		memcpy(w->in + w->inlen, p, n);
		w->inlen += n; p += n; len -= n;
		if (w->inlen == sizeof w->in) zw_flush(w, ZSTD_e_continue);
	}
}

static void put_u16(struct zw *w, uint16_t v) { unsigned char b[2] = { v, v >> 8 }; zw_put(w, b, 2); }
static void put_u32(struct zw *w, uint32_t v) { unsigned char b[4] = { v, v >> 8, v >> 16, v >> 24 }; zw_put(w, b, 4); }
static void put_u64(struct zw *w, uint64_t v) { put_u32(w, (uint32_t)v); put_u32(w, (uint32_t)(v >> 32)); }

int pkg_write(const struct pkg *p, const char *outpath)
{
	char *tmp = xasprintf("%s.vxtmp", outpath);
	struct zw *w = xmalloc(sizeof *w);
	memset(w, 0, sizeof *w);
	w->fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (w->fd < 0) { free(tmp); free(w); return -1; }
	w->cc = ZSTD_createCCtx();
	ZSTD_CCtx_setParameter(w->cc, ZSTD_c_compressionLevel, ZLEVEL);
	ZSTD_CCtx_setParameter(w->cc, ZSTD_c_checksumFlag, 1);

	char *meta = kv_format(&p->meta);
	zw_put(w, MAGIC, sizeof MAGIC);
	put_u32(w, strlen(meta));
	zw_put(w, meta, strlen(meta));
	free(meta);
	put_u32(w, p->n);
	for (size_t i = 0; i < p->n; i++) {
		const struct entry *e = &p->ent[i];
		unsigned char t = e->type;
		zw_put(w, &t, 1);
		put_u32(w, e->mode);
		put_u64(w, e->size);
		zw_put(w, e->hash, SHA256_LEN);
		put_u16(w, strlen(e->path));
		zw_put(w, e->path, strlen(e->path));
		size_t ll = e->link ? strlen(e->link) : 0;
		put_u16(w, ll);
		if (ll) zw_put(w, e->link, ll);
	}
	static unsigned char buf[1 << 16];
	for (size_t i = 0; i < p->n; i++) {
		const struct entry *e = &p->ent[i];
		if (e->type != ENT_FILE) continue;
		int fd = open(e->src, O_RDONLY | O_CLOEXEC);
		if (fd < 0) die("cannot read %s: %s", e->src, strerror(errno));
		uint64_t left = e->size;
		while (left) {
			ssize_t r = read(fd, buf, left < sizeof buf ? left : sizeof buf);
			if (r <= 0) die("%s changed while packaging", e->src);
			zw_put(w, buf, r);
			left -= r;
		}
		close(fd);
	}
	zw_flush(w, ZSTD_e_end);
	ZSTD_freeCCtx(w->cc);
	int err = w->err || fsync(w->fd) || close(w->fd);
	free(w);
	if (err || rename(tmp, outpath)) { unlink(tmp); free(tmp); return -1; }
	free(tmp);
	return 0;
}

/* ---- reading: a buffered zstd decompressor ---- */
struct zr { int fd; ZSTD_DCtx *dc; unsigned char in[1 << 17]; ZSTD_inBuffer ib; unsigned char out[1 << 17]; size_t opos, olen; int eof; };

static int zr_fill(struct zr *r)
{
	while (r->opos == r->olen) {
		if (r->ib.pos == r->ib.size && !r->eof) {
			ssize_t n = read(r->fd, r->in, sizeof r->in);
			if (n < 0) { if (errno == EINTR) continue; return -1; }
			if (n == 0) r->eof = 1;
			r->ib.src = r->in; r->ib.size = n; r->ib.pos = 0;
		}
		/* Called even with no new input: zstd may still hold output. */
		ZSTD_outBuffer ob = { r->out, sizeof r->out, 0 };
		size_t ret = ZSTD_decompressStream(r->dc, &ob, &r->ib);
		if (ZSTD_isError(ret)) { warn("zstd: %s", ZSTD_getErrorName(ret)); return -1; }
		r->opos = 0; r->olen = ob.pos;
		if (ob.pos == 0 && r->eof && r->ib.pos == r->ib.size) return 0;
	}
	return 1;
}

static int zr_get(struct zr *r, void *dst, size_t len)
{
	unsigned char *d = dst;
	while (len) {
		int f = zr_fill(r);
		if (f <= 0) return -1;
		size_t n = r->olen - r->opos;
		if (n > len) n = len;
		memcpy(d, r->out + r->opos, n);
		r->opos += n; d += n; len -= n;
	}
	return 0;
}

static int get_u16(struct zr *r, uint16_t *v) { unsigned char b[2]; if (zr_get(r, b, 2)) return -1; *v = b[0] | b[1] << 8; return 0; }
static int get_u32(struct zr *r, uint32_t *v) { unsigned char b[4]; if (zr_get(r, b, 4)) return -1; *v = b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; return 0; }
static int get_u64(struct zr *r, uint64_t *v) { uint32_t lo, hi; if (get_u32(r, &lo) || get_u32(r, &hi)) return -1; *v = lo | (uint64_t)hi << 32; return 0; }

/* Reject paths that could escape the target root. */
static int safe_path(const char *p)
{
	if (!*p || *p == '/') return 0;
	for (const char *s = p; *s;) {
		const char *e = strchr(s, '/');
		size_t n = e ? (size_t)(e - s) : strlen(s);
		if (n == 0 || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.')) return 0;
		s += n;
		if (*s) s++;
	}
	return 1;
}

int pkg_read(const char *path, struct pkg *p, const char *extract_root)
{
	memset(p, 0, sizeof *p);
	struct zr *r = xmalloc(sizeof *r);
	memset(r, 0, sizeof *r);
	r->fd = open(path, O_RDONLY | O_CLOEXEC);
	if (r->fd < 0) { warn("%s: %s", path, strerror(errno)); free(r); return -1; }
	r->dc = ZSTD_createDCtx();
	int ret = -1;
	unsigned char magic[8];
	uint32_t mlen, count;
	if (zr_get(r, magic, 8) || memcmp(magic, MAGIC, 8)) { warn("%s: not a vx package", path); goto out; }
	if (get_u32(r, &mlen) || mlen > (1u << 20)) goto bad;
	char *meta = xmalloc(mlen + 1);
	if (zr_get(r, meta, mlen)) { free(meta); goto bad; }
	meta[mlen] = 0;
	kv_parse(&p->meta, meta, path);
	free(meta);
	if (get_u32(r, &count) || count > 10000000) goto bad;
	for (uint32_t i = 0; i < count; i++) {
		struct entry e = { 0 };
		unsigned char t;
		uint16_t pl, ll;
		if (zr_get(r, &t, 1) || get_u32(r, &e.mode) || get_u64(r, &e.size) ||
		    zr_get(r, e.hash, SHA256_LEN) || get_u16(r, &pl)) goto bad;
		e.type = t;
		e.path = xmalloc(pl + 1);
		if (zr_get(r, e.path, pl)) { free(e.path); goto bad; }
		e.path[pl] = 0;
		if (get_u16(r, &ll)) { free(e.path); goto bad; }
		if (ll) {
			e.link = xmalloc(ll + 1);
			if (zr_get(r, e.link, ll)) { free(e.path); free(e.link); goto bad; }
			e.link[ll] = 0;
		}
		if ((t != ENT_FILE && t != ENT_DIR && t != ENT_LINK) || !safe_path(e.path) ||
		    (t == ENT_LINK && !e.link) || memchr(e.path, '\n', pl) || memchr(e.path, '\t', pl)) {
			warn("%s: bad entry '%s'", path, e.path);
			free(e.path); free(e.link);
			goto out;
		}
		pkg_add_entry(p, e);
	}
	if (extract_root) {
		static unsigned char buf[1 << 16];
		for (size_t i = 0; i < p->n; i++) {
			struct entry *e = &p->ent[i];
			if (e->type != ENT_FILE) continue;
			char *dst = xasprintf("%s/%s.vxnew", extract_root, e->path);
			char *dir = xstrdup(dst);
			*strrchr(dir, '/') = 0;
			mkdir_p(dir, 0755);
			free(dir);
			int fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
			if (fd < 0) { warn("cannot write %s: %s", dst, strerror(errno)); free(dst); goto out; }
			struct sha256 h;
			sha256_init(&h);
			uint64_t left = e->size;
			while (left) {
				size_t n = left < sizeof buf ? left : sizeof buf;
				if (zr_get(r, buf, n)) { close(fd); free(dst); goto bad; }
				sha256_update(&h, buf, n);
				for (size_t o = 0; o < n;) {
					ssize_t w = write(fd, buf + o, n - o);
					if (w < 0) { if (errno == EINTR) continue; warn("write %s: %s", dst, strerror(errno)); close(fd); free(dst); goto out; }
					o += w;
				}
				left -= n;
			}
			unsigned char d[SHA256_LEN];
			sha256_final(&h, d);
			/* No fsync per file: vx_install writes everything to disk once at the end (sync_fs). */
			if (fchmod(fd, e->mode & 07777)) { warn("cannot set permissions on %s: %s", dst, strerror(errno)); close(fd); free(dst); goto out; }
			if (close(fd)) { warn("cannot write %s: %s", dst, strerror(errno)); free(dst); goto out; }
			if (memcmp(d, e->hash, SHA256_LEN)) { warn("%s: checksum mismatch for %s", path, e->path); unlink(dst); free(dst); goto out; }
			free(dst);
		}
	}
	ret = 0;
	goto out;
bad:
	warn("%s: truncated or corrupt package", path);
out:
	ZSTD_freeDCtx(r->dc);
	close(r->fd);
	free(r);
	if (ret) pkg_free(p);
	return ret;
}
