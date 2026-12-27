/* rec_mp4.c: the Screen Recorder's MP4 file (see rec_mp4.h). */
#define _GNU_SOURCE
#include "rec_mp4.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define BUF_SIZE (4u << 20)
#define VIDEO_SCALE 90000u
#define MOVIE_SCALE 1000u

/* ---- writing the file -------------------------------------------------------------------------------------------------- */

static void flush(struct mp4 *m)
{
	size_t done = 0;
	while (done < m->used && !m->err) {
		ssize_t r = write(m->fd, m->buf + done, m->used - done);
		if (r < 0) { if (errno == EINTR) continue; m->err = errno; break; }
		done += (size_t)r;
	}
	m->used = 0;
}

static void out(struct mp4 *m, const void *p, size_t n)
{
	const unsigned char *s = p;
	m->pos += n;
	while (n) {
		if (m->used == BUF_SIZE) flush(m);
		size_t k = BUF_SIZE - m->used < n ? BUF_SIZE - m->used : n;
		memcpy(m->buf + m->used, s, k);
		m->used += k; s += k; n -= k;
	}
}

static int grow(struct mp4 *m, struct mp4_track *t)
{
	if (t->n < t->cap) return 0;
	size_t c = t->cap ? t->cap * 2 : 4096;
	uint64_t *o = realloc(t->off, c * sizeof *o), *tt;
	if (o) t->off = o;
	uint32_t *s = realloc(t->size, c * sizeof *s);
	if (s) t->size = s;
	tt = realloc(t->t, c * sizeof *tt);
	if (tt) t->t = tt;
	uint8_t *y = realloc(t->sync, c);
	if (y) t->sync = y;
	if (!o || !s || !tt || !y) { if (!m->err) m->err = ENOMEM; return -1; }
	t->cap = c;
	return 0;
}

int mp4_begin(struct mp4 *m, int fd, int width, int height, int sound)
{
	memset(m, 0, sizeof *m);
	m->fd = fd;
	m->width = width; m->height = height; m->sound = sound;
	m->buf = malloc(BUF_SIZE);
	if (!m->buf) return -ENOMEM;
	static const unsigned char ftyp[] = { 0, 0, 0, 28, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 2, 0,
	                                      'i', 's', 'o', 'm', 'i', 's', 'o', '2', 'a', 'v', 'c', '1' };
	out(m, ftyp, sizeof ftyp);
	m->mdat = m->pos;
	static const unsigned char mdat[] = { 0, 0, 0, 1, 'm', 'd', 'a', 't', 0, 0, 0, 0, 0, 0, 0, 0 };   /* 64-bit size, filled in at the end */
	out(m, mdat, sizeof mdat);
	return 0;
}

uint64_t mp4_bytes(const struct mp4 *m) { return m->pos; }

static void be32(unsigned char *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* The next start code (0 0 1) from s[i] on; n when there is none. A byte above 1 cannot be in one: the two after it are
   passed over as well, so that of a picture only every third byte is looked at. */
static size_t start_code(const uint8_t *s, size_t n, size_t i)
{
	while (i + 3 <= n) {
		if (s[i + 2] > 1) i += 3;
		else if (s[i + 2] == 1 && !s[i] && !s[i + 1]) return i;
		else i++;
	}
	return n;
}

void mp4_video(struct mp4 *m, const uint8_t *s, size_t n, int sync, uint64_t t_us)
{
	if (m->err || grow(m, &m->v)) return;
	uint64_t start = m->pos;
	for (size_t i = start_code(s, n, 0); i < n;) {              /* each NAL unit: from after a start code to the next one */
		size_t a = i + 3, b = start_code(s, n, a), e = b;
		while (e > a && s[e - 1] == 0) e--;                     /* (the zero before a 4-byte start code is not the NAL's) */
		i = b;
		if (e <= a) continue;
		int type = s[a] & 0x1f;
		if (type == 7 || type == 8) {                           /* parameter sets: into the index (avcC) */
			uint8_t *dst = type == 7 ? m->sps : m->pps;
			size_t *len = type == 7 ? &m->sps_len : &m->pps_len;
			if (e - a <= sizeof m->sps) { memcpy(dst, s + a, e - a); *len = e - a; }
			continue;
		}
		if (type == 9) continue;                                /* access unit delimiters are not used in MP4 */
		unsigned char L[4];
		be32(L, (uint32_t)(e - a));
		out(m, L, 4);
		out(m, s + a, e - a);
	}
	struct mp4_track *t = &m->v;
	t->off[t->n] = start;
	t->size[t->n] = (uint32_t)(m->pos - start);
	t->t[t->n] = t_us;
	t->sync[t->n] = (uint8_t)(sync != 0);
	t->n++;
}

void mp4_audio(struct mp4 *m, const uint8_t *frame, size_t n, uint32_t frames)
{
	if (m->err || grow(m, &m->a)) return;
	struct mp4_track *t = &m->a;
	t->off[t->n] = m->pos;
	t->size[t->n] = (uint32_t)n;
	t->t[t->n] = frames;
	t->sync[t->n] = 1;
	t->n++;
	out(m, frame, n);
}

/* ---- the index ----------------------------------------------------------------------------------------------------- */

struct box { unsigned char *p; size_t n, cap; int err; size_t open[16]; int depth; };

static void put(struct box *b, const void *s, size_t n)
{
	if (b->err) return;
	if (b->n + n > b->cap) {
		size_t c = b->cap ? b->cap : 65536;
		while (c < b->n + n) c *= 2;
		unsigned char *p = realloc(b->p, c);
		if (!p) { b->err = 1; return; }
		b->p = p; b->cap = c;
	}
	memcpy(b->p + b->n, s, n);
	b->n += n;
}
static void u8(struct box *b, unsigned v) { unsigned char c = (unsigned char)v; put(b, &c, 1); }
static void u16(struct box *b, unsigned v) { u8(b, v >> 8); u8(b, v); }
static void u32(struct box *b, uint32_t v) { unsigned char c[4]; be32(c, v); put(b, c, 4); }
static void u64(struct box *b, uint64_t v) { u32(b, (uint32_t)(v >> 32)); u32(b, (uint32_t)v); }
static void zeros(struct box *b, size_t n) { while (n--) u8(b, 0); }

static void open_box(struct box *b, const char *type)
{
	b->open[b->depth++] = b->n;
	u32(b, 0);
	put(b, type, 4);
}
static void open_full(struct box *b, const char *type, unsigned version, uint32_t flags)
{
	open_box(b, type);
	u32(b, (uint32_t)version << 24 | flags);
}
static void close_box(struct box *b)
{
	size_t at = b->open[--b->depth];
	if (!b->err) be32(b->p + at, (uint32_t)(b->n - at));
}

static void matrix(struct box *b)                               /* the unit matrix (16.16 and 2.30 numbers) */
{
	static const uint32_t mx[9] = { 0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000 };
	for (int i = 0; i < 9; i++) u32(b, mx[i]);
}

static uint64_t to_scale(uint64_t us, uint32_t scale) { return (us * scale + 500000) / 1000000; }

/* The time-to-sample table: runs of equal lengths. */
static void stts(struct box *b, const uint64_t *len, size_t n)
{
	open_full(b, "stts", 0, 0);
	size_t at = b->n, runs = 0;
	u32(b, 0);
	for (size_t i = 0; i < n;) {
		size_t j = i + 1;
		while (j < n && len[j] == len[i]) j++;
		u32(b, (uint32_t)(j - i));
		u32(b, (uint32_t)len[i]);
		runs++;
		i = j;
	}
	if (!b->err) be32(b->p + at, (uint32_t)runs);
	close_box(b);
}

static void sample_tables(struct box *b, const struct mp4_track *t, int video)
{
	open_full(b, "stsc", 0, 0);                                 /* every sample is a chunk of its own */
	u32(b, 1); u32(b, 1); u32(b, 1); u32(b, 1);
	close_box(b);
	open_full(b, "stsz", 0, 0);
	u32(b, 0);
	u32(b, (uint32_t)t->n);
	for (size_t i = 0; i < t->n; i++) u32(b, t->size[i]);
	close_box(b);
	open_full(b, "co64", 0, 0);
	u32(b, (uint32_t)t->n);
	for (size_t i = 0; i < t->n; i++) u64(b, t->off[i]);
	close_box(b);
	if (video) {
		size_t k = 0;
		for (size_t i = 0; i < t->n; i++) k += t->sync[i];
		open_full(b, "stss", 0, 0);
		u32(b, (uint32_t)k);
		for (size_t i = 0; i < t->n; i++) if (t->sync[i]) u32(b, (uint32_t)(i + 1));
		close_box(b);
	}
}

static void track_head(struct box *b, uint64_t now, int id, uint64_t movie_len, int sound, int w, int h)
{
	open_full(b, "tkhd", 1, 3);                                 /* enabled, in the movie */
	u64(b, now); u64(b, now);
	u32(b, (uint32_t)id);
	u32(b, 0);
	u64(b, movie_len);
	zeros(b, 8);
	u16(b, 0);                                                  /* layer */
	u16(b, sound ? 1 : 0);                                      /* alternate group */
	u16(b, sound ? 0x100 : 0);                                  /* volume */
	u16(b, 0);
	matrix(b);
	u32(b, (uint32_t)w << 16);
	u32(b, (uint32_t)h << 16);
	close_box(b);
}

static void media_head(struct box *b, uint64_t now, uint32_t scale, uint64_t len, const char *handler, const char *name)
{
	open_full(b, "mdhd", 1, 0);
	u64(b, now); u64(b, now);
	u32(b, scale);
	u64(b, len);
	u16(b, 0x55c4);                                             /* language: und */
	u16(b, 0);
	close_box(b);
	open_full(b, "hdlr", 0, 0);
	u32(b, 0);
	put(b, handler, 4);
	zeros(b, 12);
	put(b, name, strlen(name) + 1);
	close_box(b);
}

static void data_info(struct box *b)
{
	open_box(b, "dinf");
	open_full(b, "dref", 0, 0);
	u32(b, 1);
	open_full(b, "url ", 0, 1);                                 /* the data is in this file */
	close_box(b);
	close_box(b);
	close_box(b);
}

static void video_entry(struct box *b, const struct mp4 *m)
{
	open_full(b, "stsd", 0, 0);
	u32(b, 1);
	open_box(b, "avc1");
	zeros(b, 6); u16(b, 1);                                     /* data_reference_index */
	zeros(b, 16);
	u16(b, (unsigned)m->width); u16(b, (unsigned)m->height);
	u32(b, 0x00480000); u32(b, 0x00480000);                     /* 72 dpi */
	u32(b, 0);
	u16(b, 1);                                                  /* frame_count */
	static const char name[32] = "\x0fVoidix recorder";
	put(b, name, 32);
	u16(b, 0x18);
	u16(b, 0xffff);
	open_box(b, "avcC");
	u8(b, 1);
	u8(b, m->sps_len > 3 ? m->sps[1] : 100);                    /* profile, its constraints, level: from the SPS */
	u8(b, m->sps_len > 3 ? m->sps[2] : 0);
	u8(b, m->sps_len > 3 ? m->sps[3] : 51);
	u8(b, 0xfc | 3);                                            /* 4-byte lengths */
	u8(b, 0xe0 | 1);
	u16(b, (unsigned)m->sps_len); put(b, m->sps, m->sps_len);
	u8(b, 1);
	u16(b, (unsigned)m->pps_len); put(b, m->pps, m->pps_len);
	u8(b, 0xfc | 1);                                            /* (High profile) 4:2:0 */
	u8(b, 0xf8); u8(b, 0xf8);                                   /* 8-bit */
	u8(b, 0);
	close_box(b);
	open_box(b, "colr");                                        /* BT.709, limited range, as the SPS says */
	put(b, "nclx", 4);
	u16(b, 1); u16(b, 1); u16(b, 1);
	u8(b, 0);
	close_box(b);
	open_box(b, "pasp");
	u32(b, 1); u32(b, 1);
	close_box(b);
	close_box(b);
	close_box(b);
}

static void sound_entry(struct box *b, const uint8_t streaminfo[34])
{
	open_full(b, "stsd", 0, 0);
	u32(b, 1);
	open_box(b, "fLaC");
	zeros(b, 6); u16(b, 1);
	zeros(b, 8);
	u16(b, 2); u16(b, 16);                                      /* channels, bits */
	zeros(b, 4);
	u32(b, 48000u << 16);
	open_full(b, "dfLa", 0, 0);
	u8(b, 0x80); u8(b, 0); u8(b, 0); u8(b, 34);                 /* the last (and only) metadata block: STREAMINFO */
	put(b, streaminfo, 34);
	close_box(b);
	close_box(b);
	close_box(b);
}

int mp4_end(struct mp4 *m, uint64_t end_us, const uint8_t streaminfo[34])
{
	struct box b = { 0 };
	uint64_t now = (uint64_t)time(NULL) + 2082844800u;          /* seconds since 1904 */
	/* the pictures' lengths, in 90 kHz: until the next one, the last until the end */
	size_t nv = m->v.n;
	uint64_t *vlen = calloc(nv ? nv : 1, sizeof *vlen), vtotal = 0;
	uint64_t end90 = to_scale(end_us, VIDEO_SCALE);
	for (size_t i = 0; i < nv && vlen; i++) {
		uint64_t a = i ? to_scale(m->v.t[i], VIDEO_SCALE) : 0;   /* (the first picture starts the movie) */
		uint64_t z = i + 1 < nv ? to_scale(m->v.t[i + 1], VIDEO_SCALE) : end90;
		vlen[i] = z > a ? z - a : 1;
		vtotal += vlen[i];
	}
	uint64_t atotal = 0;
	for (size_t i = 0; i < m->a.n; i++) atotal += m->a.t[i];
	uint64_t movie_v = (vtotal * MOVIE_SCALE + VIDEO_SCALE / 2) / VIDEO_SCALE, movie_a = (atotal * MOVIE_SCALE + 24000) / 48000;
	uint64_t movie = movie_v > movie_a ? movie_v : movie_a;
	int sound = m->sound && m->a.n;

	open_box(&b, "moov");
	open_full(&b, "mvhd", 1, 0);
	u64(&b, now); u64(&b, now);
	u32(&b, MOVIE_SCALE);
	u64(&b, movie);
	u32(&b, 0x10000); u16(&b, 0x100);                           /* rate 1.0, volume 1.0 */
	zeros(&b, 10);
	matrix(&b);
	zeros(&b, 24);
	u32(&b, sound ? 3 : 2);                                     /* next_track_ID */
	close_box(&b);

	open_box(&b, "trak");
	track_head(&b, now, 1, movie_v, 0, m->width, m->height);
	open_box(&b, "mdia");
	media_head(&b, now, VIDEO_SCALE, vtotal, "vide", "Screen");
	open_box(&b, "minf");
	open_full(&b, "vmhd", 0, 1);
	zeros(&b, 8);
	close_box(&b);
	data_info(&b);
	open_box(&b, "stbl");
	video_entry(&b, m);
	if (vlen) stts(&b, vlen, nv);
	sample_tables(&b, &m->v, 1);
	close_box(&b);
	close_box(&b);
	close_box(&b);
	close_box(&b);

	if (sound) {
		open_box(&b, "trak");
		track_head(&b, now, 2, movie_a, 1, 0, 0);
		open_box(&b, "mdia");
		media_head(&b, now, 48000, atotal, "soun", "Sound");
		open_box(&b, "minf");
		open_full(&b, "smhd", 0, 0);
		zeros(&b, 4);
		close_box(&b);
		data_info(&b);
		open_box(&b, "stbl");
		sound_entry(&b, streaminfo);
		stts(&b, m->a.t, m->a.n);
		sample_tables(&b, &m->a, 0);
		close_box(&b);
		close_box(&b);
		close_box(&b);
		close_box(&b);
	}
	close_box(&b);
	free(vlen);

	uint64_t mdat_len = m->pos - m->mdat;
	if (b.err && !m->err) m->err = ENOMEM;
	if (!m->err) out(m, b.p, b.n);
	flush(m);
	unsigned char sz[8];
	be32(sz, (uint32_t)(mdat_len >> 32));
	be32(sz + 4, (uint32_t)mdat_len);
	if (!m->err && pwrite(m->fd, sz, 8, (off_t)(m->mdat + 8)) != 8) m->err = errno ? errno : EIO;
	if (!m->err && fsync(m->fd) < 0) m->err = errno;
	if (close(m->fd) < 0 && !m->err) m->err = errno;
	free(b.p);
	free(m->buf);
	free(m->v.off); free(m->v.size); free(m->v.t); free(m->v.sync);
	free(m->a.off); free(m->a.size); free(m->a.t); free(m->a.sync);
	int e = m->err;
	memset(m, 0, sizeof *m);
	m->fd = -1;
	return -e;
}
