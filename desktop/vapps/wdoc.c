/* wdoc: see wdoc.h. */
#define _GNU_SOURCE
#include "wdoc.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const struct wd_style WD_DEFAULT_STYLE = { 0, WD_DEF_SIZE, 0, 0 };

struct wsnap {
	char *buf;
	struct wd_style *sty;
	size_t len, cap;
	struct wd_para *para;
	int npara, cap_para;
	size_t caret, anchor, bytes;
};

static int same_style(struct wd_style a, struct wd_style b) { return a.flags == b.flags && a.size == b.size && a.col == b.col && a.image == b.image; }

/* ---- characters ------------------------------------------------------------------------------------------------------- */

int wd_u8len(const unsigned char *s, size_t n)
{
	if (!n) return 0;
	unsigned c = s[0];
	if (c < 0x80) return 1;
	if (c >= 0xc2 && c <= 0xdf) return n >= 2 && (s[1] & 0xc0) == 0x80 ? 2 : 0;
	if (c >= 0xe0 && c <= 0xef) {
		if (n < 3 || (s[1] & 0xc0) != 0x80 || (s[2] & 0xc0) != 0x80) return 0;
		if (c == 0xe0 && s[1] < 0xa0) return 0;                  /* too long a form */
		if (c == 0xed && s[1] >= 0xa0) return 0;                 /* a surrogate */
		return 3;
	}
	if (c >= 0xf0 && c <= 0xf4) {
		if (n < 4 || (s[1] & 0xc0) != 0x80 || (s[2] & 0xc0) != 0x80 || (s[3] & 0xc0) != 0x80) return 0;
		if (c == 0xf0 && s[1] < 0x90) return 0;
		if (c == 0xf4 && s[1] >= 0x90) return 0;
		return 4;
	}
	return 0;
}

static uint32_t decode(const unsigned char *s, int l)
{
	switch (l) {
	case 1: return s[0];
	case 2: return ((uint32_t)(s[0] & 0x1f) << 6) | (s[1] & 0x3f);
	case 3: return ((uint32_t)(s[0] & 0x0f) << 12) | ((uint32_t)(s[1] & 0x3f) << 6) | (s[2] & 0x3f);
	default: return ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3f) << 12) | ((uint32_t)(s[2] & 0x3f) << 6) | (s[3] & 0x3f);
	}
}

uint32_t wd_cp(const struct wdoc *d, size_t pos)
{
	if (pos >= d->len) return 0;
	int l = wd_u8len((const unsigned char *)d->buf + pos, d->len - pos);
	return l ? decode((const unsigned char *)d->buf + pos, l) : 0xfffd;
}

/* Clean `n` bytes into out / os (room for 3 * n + 4). nl_ok: newlines (and what turns into one) are kept, else dropped. */
static size_t clean(const char *src, size_t n, const struct wd_style *ss, int per_byte, struct wd_style one, char *out,
                    struct wd_style *os, int nl_ok)
{
	size_t o = 0;
#define EMIT(b) do { out[o] = (char)(b); os[o] = st; o++; } while (0)
	for (size_t i = 0; i < n;) {
		const unsigned char *s = (const unsigned char *)src + i;
		struct wd_style st = per_byte ? ss[i] : one;
		int l = wd_u8len(s, n - i);
		if (l != 3 || memcmp(s, WD_OBJECT, 3)) st.image = 0;
		if (!l) { EMIT(0xef); EMIT(0xbf); EMIT(0xbd); i++; continue; }
		if (l == 1) {
			unsigned c = s[0];
			i++;
			if (c == '\r') { if (i < n && s[1] == '\n') continue; c = '\n'; }
			if (c == '\n') { if (nl_ok) EMIT('\n'); }
			else if (c == '\t' || (c >= 32 && c != 127)) EMIT(c);
			continue;
		}
		uint32_t cp = decode(s, l);
		if ((cp >= 0x80 && cp <= 0x9f) || cp == 0xfeff) { i += (size_t)l; continue; }
		if (cp == 0x2028 || cp == 0x2029) { if (nl_ok) EMIT('\n'); i += (size_t)l; continue; }
		for (int k = 0; k < l; k++) EMIT(s[k]);
		i += (size_t)l;
	}
#undef EMIT
	return o;
}

/* ---- the buffers ------------------------------------------------------------------------------------------------------ */

static int grow(struct wdoc *d, size_t need)
{
	if (need <= d->cap) return 0;
	size_t nc = d->cap ? d->cap : 256;
	while (nc < need) nc *= 2;
	char *b = realloc(d->buf, nc);
	if (!b) return -1;
	d->buf = b;
	struct wd_style *s = realloc(d->sty, nc * sizeof *s);
	if (!s) return -1;
	d->sty = s;
	d->cap = nc;
	return 0;
}

static int grow_para(struct wdoc *d, int need)
{
	if ((size_t)need <= (size_t)d->cap_para) return 0;
	int nc = d->cap_para ? d->cap_para : 16;
	while (nc < need) nc *= 2;
	struct wd_para *p = realloc(d->para, (size_t)nc * sizeof *p);
	if (!p) return -1;
	d->para = p;
	d->cap_para = nc;
	return 0;
}

static int init_empty(struct wdoc *d)
{
	memset(d, 0, sizeof *d);
	if (grow(d, 1) || grow_para(d, 1)) return -1;
	d->buf[0] = '\n';
	d->sty[0] = WD_DEFAULT_STYLE;
	d->len = 1;
	d->para[0] = (struct wd_para){ 0, WA_LEFT, WD_DEF_SPACING, WL_NONE, 0 };
	d->npara = 1;
	return 0;
}

static void snap_free(struct wsnap *s)
{
	if (!s) return;
	free(s->buf); free(s->sty); free(s->para);
	free(s);
}

static void drop_stacks(struct wdoc *d)
{
	for (int i = 0; i < d->nundo; i++) snap_free(d->undo[i]);
	for (int i = 0; i < d->nredo; i++) snap_free(d->redo[i]);
	d->nundo = d->nredo = 0;
	d->undo_bytes = 0;
	d->undo_key = 0;
}

struct wdoc *wd_new(void)
{
	struct wdoc *d = malloc(sizeof *d);
	if (!d) return NULL;
	if (init_empty(d)) { free(d->buf); free(d->sty); free(d->para); free(d); return NULL; }
	return d;
}

static void free_media(struct wdoc *d)
{
	for (int i = 0; i < WD_IMAGES; i++) free(d->images[i].data);
}

void wd_free(struct wdoc *d)
{
	if (!d) return;
	drop_stacks(d);
	free_media(d);
	free(d->buf); free(d->sty); free(d->para);
	free(d);
}

/* ---- looking ---------------------------------------------------------------------------------------------------------- */

int wd_para_of(const struct wdoc *d, size_t pos)
{
	int lo = 0, hi = d->npara - 1;
	while (lo < hi) {
		int mid = (lo + hi + 1) / 2;
		if ((size_t)d->para[mid].start <= pos) lo = mid; else hi = mid - 1;
	}
	return lo;
}

size_t wd_para_end(const struct wdoc *d, int p) { return p + 1 < d->npara ? (size_t)d->para[p + 1].start - 1 : d->len - 1; }

size_t wd_prev(const struct wdoc *d, size_t pos)
{
	if (pos > d->len) pos = d->len;
	if (!pos) return 0;
	pos--;
	while (pos > 0 && ((unsigned char)d->buf[pos] & 0xc0) == 0x80) pos--;
	return pos;
}

size_t wd_next(const struct wdoc *d, size_t pos)
{
	if (pos + 1 >= d->len) return d->len - 1;
	int l = wd_u8len((const unsigned char *)d->buf + pos, d->len - pos);
	size_t q = pos + (size_t)(l ? l : 1);
	return q > d->len - 1 ? d->len - 1 : q;
}

/* 0 space or tab, 1 letter / digit / underscore (and anything outside ASCII), 2 a sign, 3 newline */
static int cls_at(const struct wdoc *d, size_t p)
{
	uint32_t c = wd_cp(d, p);
	if (c == '\n') return 3;
	if (c == ' ' || c == '\t') return 0;
	if (c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z')) return 1;
	return 2;
}

size_t wd_word_prev(const struct wdoc *d, size_t pos)
{
	if (pos > d->len - 1) pos = d->len - 1;
	if (!pos) return 0;
	size_t p = pos, q = wd_prev(d, p);
	if (cls_at(d, q) == 3) return q;                        /* back into the paragraph before */
	while (p > 0) { q = wd_prev(d, p); if (cls_at(d, q) != 0) break; p = q; }
	if (!p) return 0;
	q = wd_prev(d, p);
	int c = cls_at(d, q);
	if (c == 3) return p;
	while (p > 0) { q = wd_prev(d, p); if (cls_at(d, q) != c) break; p = q; }
	return p;
}

size_t wd_word_next(const struct wdoc *d, size_t pos)
{
	size_t last = d->len - 1;
	if (pos >= last) return last;
	if (cls_at(d, pos) == 3) return pos + 1;
	size_t p = pos;
	int c = cls_at(d, p);
	if (c != 0) while (p < last && cls_at(d, p) == c) p = wd_next(d, p);
	while (p < last && cls_at(d, p) == 0) p = wd_next(d, p);
	return p;
}

void wd_word_at(const struct wdoc *d, size_t pos, size_t *from, size_t *to)
{
	int pi = wd_para_of(d, pos);
	size_t ps = (size_t)d->para[pi].start, pe = wd_para_end(d, pi), p = pos;
	if (p >= pe) {                                           /* at the end of the paragraph: the last word in it */
		if (pe == ps) { *from = *to = pos; return; }
		p = wd_prev(d, pe);
	}
	int c = cls_at(d, p);
	size_t a = p, b = p;
	while (a > ps && cls_at(d, wd_prev(d, a)) == c) a = wd_prev(d, a);
	while (b < pe && cls_at(d, b) == c) b = wd_next(d, b);
	*from = a; *to = b;
}

struct wd_style wd_style_at(const struct wdoc *d, size_t pos)
{
	if (pos >= d->len) pos = d->len - 1;
	if (pos > 0 && d->buf[pos - 1] != '\n') pos = wd_prev(d, pos);
	struct wd_style st = d->sty[pos];
	st.image = 0;
	return st;
}

char *wd_text(const struct wdoc *d, size_t from, size_t to, size_t *n)
{
	if (to > d->len) to = d->len;
	if (from > to) from = to;
	char *o = malloc(to - from + 1);
	if (!o) return NULL;
	memcpy(o, d->buf + from, to - from);
	o[to - from] = 0;
	if (n) *n = to - from;
	return o;
}

size_t wd_words(const struct wdoc *d)
{
	size_t n = 0;
	int in = 0;
	for (size_t i = 0; i < d->len; i++) {
		char c = d->buf[i];
		int sp = d->sty[i].image || c == ' ' || c == '\t' || c == '\n';
		if (!sp && !in) n++;
		in = !sp;
	}
	return n;
}

int wd_has_format(const struct wdoc *d)
{
	for (size_t i = 0; i < d->len; i++) if (!same_style(d->sty[i], WD_DEFAULT_STYLE)) return 1;
	for (int i = 0; i < d->npara; i++) {
		const struct wd_para *p = &d->para[i];
		if (p->align != WA_LEFT || p->spacing != WD_DEF_SPACING || p->list != WL_NONE || p->head != 0 || p->cols || p->page) return 1;
	}
	return 0;
}

/* ---- changing --------------------------------------------------------------------------------------------------------- */

/* Flatten only a row whose cell boundaries were removed by a multi-cell edit. */
static int check_rows(struct wdoc *d, int repair)
{
	for (int p = 0; p < d->npara;) {
		struct wd_para *a = d->para+p;
		int n = a->cols;
		if (!n && !a->cell) { p++; continue; }
		int valid = n >= 2 && n <= 8 && p+n <= d->npara;
		for (int k = 0; valid && k < n; k++)
			valid = a[k].cols == n && a[k].cell == k && !a[k].page;
		if (valid) { p += n; continue; }
		if (!repair) return -1;
		a->cols = a->cell = 0;
		p++;
	}
	return 0;
}

int wd_insert(struct wdoc *d, size_t pos, const char *text, size_t n, const struct wd_style *sty, int per_byte)
{
	if (pos > d->len - 1) pos = d->len - 1;
	if (!n) return 0;
	if (n > WD_MAX_TEXT) return -1;
	char *cb = malloc(n * 3 + 4);
	struct wd_style *cs = malloc((n * 3 + 4) * sizeof *cs);
	if (!cb || !cs) { free(cb); free(cs); return -1; }
	size_t m = clean(text, n, sty, per_byte, per_byte ? WD_DEFAULT_STYLE : *sty, cb, cs, 1);
	if (!m) { free(cb); free(cs); return 0; }
	for (size_t i=0; i<m; i++)
		if (cs[i].image && (cs[i].image > WD_IMAGES || !d->images[cs[i].image-1].data)) cs[i].image = 0;
	/* Count repeated images only when inserting objects, never on normal typing. */
	int pictures = 0;
	for (size_t i=0; i<m; i++) if (cs[i].image) pictures++;
	if (pictures) {
		for (size_t i=0; i<d->len; i++) if (d->sty[i].image) pictures++;
		if (pictures > 3*WD_MAX_PICTURES) { free(cb); free(cs); return -1; }
	}
	int k = 0;
	for (size_t i = 0; i < m; i++) if (cb[i] == '\n') k++;
	if (d->len + m > WD_MAX_TEXT || d->npara + k > WD_MAX_PARAS || grow(d, d->len + m + 1) || grow_para(d, d->npara + k)) {
		free(cb); free(cs);
		return -1;
	}
	int p = wd_para_of(d, pos);
	int at_heading_end = d->para[p].head && pos == wd_para_end(d, p);
	memmove(d->buf + pos + m, d->buf + pos, d->len - pos);
	memmove(d->sty + pos + m, d->sty + pos, (d->len - pos) * sizeof *d->sty);
	memcpy(d->buf + pos, cb, m);
	memcpy(d->sty + pos, cs, m * sizeof *cs);
	d->len += m;
	if (k) {
		memmove(d->para + p + 1 + k, d->para + p + 1, (size_t)(d->npara - p - 1) * sizeof *d->para);
		for (int i = p + 1 + k; i < d->npara + k; i++) d->para[i].start += (int)m;
		struct wd_para base = d->para[p];
		if (at_heading_end) base.head = 0;
		base.page = base.cols = base.cell = 0;
		int idx = p;
		for (size_t i = 0; i < m; i++) {
			if (cb[i] != '\n') continue;
			idx++;
			d->para[idx] = base;
			d->para[idx].start = (int)(pos + i + 1);
		}
		d->npara += k;
		if (d->para[p].cols) check_rows(d, 1);
	} else {
		for (int i = p + 1; i < d->npara; i++) d->para[i].start += (int)m;
	}
	free(cb); free(cs);
	d->version++;
	d->modified = 1;
	return (int)m;
}

size_t wd_delete(struct wdoc *d, size_t from, size_t to)
{
	if (to > d->len - 1) to = d->len - 1;
	if (from >= to) return 0;
	int pf = wd_para_of(d, from), pt = wd_para_of(d, to), m = pt - pf;
	size_t cut = to - from;
	if (m > 0) {
		if (from == (size_t)d->para[pf].start) {                 /* nothing of the first paragraph is left: the later look wins */
			int st = d->para[pf].start;
			int page = d->para[pf].page;
			d->para[pf] = d->para[pt];
			d->para[pf].page = page && !d->para[pf].cols;
			d->para[pf].start = st;
		}
		memmove(d->para + pf + 1, d->para + pt + 1, (size_t)(d->npara - pt - 1) * sizeof *d->para);
		d->npara -= m;
		check_rows(d, 1);
	}
	for (int i = pf + 1; i < d->npara; i++) d->para[i].start -= (int)cut;
	memmove(d->buf + from, d->buf + to, d->len - to);
	memmove(d->sty + from, d->sty + to, (d->len - to) * sizeof *d->sty);
	d->len -= cut;
	d->version++;
	d->modified = 1;
	return cut;
}

int wd_table(struct wdoc *d, size_t pos, int rows, int cols)
{
	if (pos >= d->len || cols < 2 || cols > 8 || rows < 1 || rows > 20) return -1;
	int p = wd_para_of(d, pos);
	if (d->para[p].cols && (d->para[p].cell || pos != (size_t)d->para[p].start)) return -1;
	/* A manual break belongs before the table, never after it. */
	int split = pos != (size_t)d->para[p].start || d->para[p].page;
	int count = rows * cols + split;
	char lines[161];
	memset(lines, '\n', count);
	struct wd_para old = d->para[p];
	if (wd_insert(d, pos, lines, count, &WD_DEFAULT_STYLE, 0) < 0) return -1;
	for (int i = split; i < count; i++) {
		struct wd_para *a = d->para + p + i;
		*a = (struct wd_para){ .start = a->start, .spacing = WD_DEF_SPACING, .cols = cols, .cell = (i-split)%cols };
	}
	if (!split) {
		old.start = d->para[p+count].start;
		d->para[p+count] = old;
		for (int k=1; k<old.cols; k++) {
			d->para[p+count+k].cols = old.cols;
			d->para[p+count+k].cell = k;
		}
	}
	return d->para[p+split].start;
}

int wd_break(struct wdoc *d, size_t pos)
{
	if (pos >= d->len) return -1;
	int p = wd_para_of(d,pos);
	if (d->para[p].cols || wd_insert(d,pos,"\n",1,&WD_DEFAULT_STYLE,0) != 1) return -1;
	d->para[p+1].page = 1;
	return 0;
}

static int add_image(struct wdoc *d, int id, const void *data, size_t n, int w, int h)
{
	if (id < 1 || id > WD_IMAGES || n < 8 || n > WD_MEDIA_MAX-d->media_bytes ||
	    w < 1 || w > 8192 || h < 1 || h > 8192) return -1;
	if (memcmp(data,"\x89PNG\r\n\x1a\n",8) && memcmp(data,"\xff\xd8\xff",3)) return -1;
	struct wd_image *im = &d->images[id-1];
	if (im->data || !(im->data = malloc(n))) return -1;
	memcpy(im->data,data,n);
	im->width = w; im->height = h; im->len = n;
	d->media_bytes += n;
	return 0;
}

void wd_image_size(const struct wd_image *im, int available, int *w, int *h)
{
	*w = im->width < available ? im->width : available;
	*h = *w * im->height / im->width;
	if (*h > 420) { *h = 420; *w = *h * im->width / im->height; }
	if (*w < 1) *w = 1;
	if (*h < 1) *h = 1;
}

int wd_picture(struct wdoc *d, size_t pos, const void *data, size_t n, int w, int h)
{
	int i = 0;
	while (i < WD_IMAGES && d->images[i].data) i++;
	if (add_image(d,i+1,data,n,w,h)) return -1;
	struct wd_style st = WD_DEFAULT_STYLE;
	st.image = i+1;
	if (wd_insert(d,pos,WD_OBJECT,3,&st,0) == 3) return 0;
	free(d->images[i].data);
	d->images[i] = (struct wd_image){0};
	d->media_bytes -= n;
	return -1;
}

void wd_apply(struct wdoc *d, size_t from, size_t to, int what, int val)
{
	if (to > d->len) to = d->len;
	if (from >= to) return;
	for (size_t i = from; i < to; i++) {
		struct wd_style *s = &d->sty[i];
		switch (what) {
		case WD_FLAG_ON: s->flags |= (uint8_t)(val & 7); break;
		case WD_FLAG_OFF: s->flags &= (uint8_t)~val; break;
		case WD_SIZE: s->size = (uint8_t)(val < WD_MIN_SIZE ? WD_MIN_SIZE : val > WD_MAX_SIZE ? WD_MAX_SIZE : val); break;
		case WD_COLOUR: s->col = (uint8_t)(val < 0 || val >= WD_NCOLOURS ? 0 : val); break;
		}
	}
	d->version++;
	d->modified = 1;
}

void wd_para_range(const struct wdoc *d, size_t from, size_t to, int *p0, int *p1)
{
	if (to < from) { size_t t = from; from = to; to = t; }
	*p0 = wd_para_of(d, from);
	*p1 = wd_para_of(d, to);
	if (to > from && *p1 > *p0 && (size_t)d->para[*p1].start == to) (*p1)--;
}

void wd_para_set(struct wdoc *d, int p0, int p1, int what, int val)
{
	if (p0 < 0) p0 = 0;
	if (p1 >= d->npara) p1 = d->npara - 1;
	for (int i = p0; i <= p1; i++) {
		struct wd_para *p = &d->para[i];
		switch (what) {
		case WP_ALIGN: p->align = (uint8_t)(val < 0 || val > WA_JUSTIFY ? WA_LEFT : val); break;
		case WP_SPACING: p->spacing = (uint8_t)(val == 100 || val == 115 || val == 150 || val == 200 ? val : WD_DEF_SPACING); break;
		case WP_LIST: p->list = (uint8_t)(val < 0 || val > WL_NUMBER ? WL_NONE : val); break;
		case WP_HEAD: p->head = (uint8_t)(val < 0 || val > 3 ? 0 : val); break;
		}
	}
	d->version++;
	d->modified = 1;
}

/* ---- undo ------------------------------------------------------------------------------------------------------------- */

static struct wsnap *snap_take(const struct wdoc *d, size_t caret, size_t anchor)
{
	struct wsnap *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	s->buf = malloc(d->len);
	s->sty = malloc(d->len * sizeof *s->sty);
	s->para = malloc((size_t)d->npara * sizeof *s->para);
	if (!s->buf || !s->sty || !s->para) { snap_free(s); return NULL; }
	memcpy(s->buf, d->buf, d->len);
	memcpy(s->sty, d->sty, d->len * sizeof *s->sty);
	memcpy(s->para, d->para, (size_t)d->npara * sizeof *s->para);
	s->len = s->cap = d->len;
	s->npara = s->cap_para = d->npara;
	s->caret = caret;
	s->anchor = anchor;
	s->bytes = d->len * (1 + sizeof *s->sty) + (size_t)d->npara * sizeof *s->para + sizeof *s;
	return s;
}

static void snap_restore(struct wdoc *d, struct wsnap *s)
{
	free(d->buf); free(d->sty); free(d->para);
	d->buf = s->buf; d->sty = s->sty; d->len = s->len; d->cap = s->cap;
	d->para = s->para; d->npara = s->npara; d->cap_para = s->cap_para;
	free(s);
}

static void trim_undo(struct wdoc *d)
{
	while (d->nundo > 0 && (d->nundo >= WD_UNDO_MAX || d->undo_bytes > WD_UNDO_BYTES)) {
		d->undo_bytes -= d->undo[0]->bytes;
		snap_free(d->undo[0]);
		memmove(d->undo, d->undo + 1, (size_t)(d->nundo - 1) * sizeof d->undo[0]);
		d->nundo--;
	}
}

static void clear_redo(struct wdoc *d)
{
	for (int i = 0; i < d->nredo; i++) { d->undo_bytes -= d->redo[i]->bytes; snap_free(d->redo[i]); }
	d->nredo = 0;
}

static void remember_undo(struct wdoc *d, struct wsnap *s, int key)
{
	clear_redo(d);
	d->undo_bytes += s->bytes;
	trim_undo(d);
	d->undo[d->nundo++] = s;
	d->undo_key = key;
}

void wd_checkpoint(struct wdoc *d, size_t caret, size_t anchor, int key)
{
	if (key && key == d->undo_key && d->nundo) return;
	struct wsnap *s = snap_take(d, caret, anchor);
	if (s) remember_undo(d, s, key);
}

void wd_undo_break(struct wdoc *d) { d->undo_key = 0; }

int wd_undo(struct wdoc *d, size_t *caret, size_t *anchor)
{
	if (!d->nundo) return 0;
	struct wsnap *cur = snap_take(d, *caret, *anchor);
	if (!cur) return 0;
	struct wsnap *s = d->undo[--d->nundo];
	d->undo_bytes -= s->bytes;
	if (d->nredo >= WD_UNDO_MAX) { d->undo_bytes -= d->redo[0]->bytes; snap_free(d->redo[0]); memmove(d->redo, d->redo + 1, (size_t)(d->nredo - 1) * sizeof d->redo[0]); d->nredo--; }
	d->undo_bytes += cur->bytes;
	d->redo[d->nredo++] = cur;
	*caret = s->caret; *anchor = s->anchor;
	snap_restore(d, s);
	if (*caret > d->len - 1) *caret = d->len - 1;
	if (*anchor > d->len - 1) *anchor = d->len - 1;
	d->version++;
	d->modified = 1;
	d->undo_key = 0;
	return 1;
}

int wd_redo(struct wdoc *d, size_t *caret, size_t *anchor)
{
	if (!d->nredo) return 0;
	struct wsnap *cur = snap_take(d, *caret, *anchor);
	if (!cur) return 0;
	struct wsnap *s = d->redo[--d->nredo];
	d->undo_bytes -= s->bytes;
	d->undo_bytes += cur->bytes;
	d->undo[d->nundo++] = cur;
	trim_undo(d);
	*caret = s->caret; *anchor = s->anchor;
	snap_restore(d, s);
	if (*caret > d->len - 1) *caret = d->len - 1;
	if (*anchor > d->len - 1) *anchor = d->len - 1;
	d->version++;
	d->modified = 1;
	d->undo_key = 0;
	return 1;
}

/* ---- find and replace ------------------------------------------------------------------------------------------------ */

static int inline_text(const char *text, size_t n)
{
	for (size_t i = 0; i < n;) {
		const unsigned char *p = (const unsigned char *)text + i;
		int len = wd_u8len(p, n - i);
		if (!len) return 0;
		uint32_t cp = decode(p, len);
		if ((cp < 32 && cp != '\t') || (cp >= 127 && cp <= 159) || cp == 0x2028 || cp == 0x2029 || cp == 0xfeff) return 0;
		i += (size_t)len;
	}
	return 1;
}

static unsigned char lower_ascii(unsigned char c)
{
	return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int matches(const char *p, const char *find, size_t n, int match_case)
{
	if (match_case) return !memcmp(p, find, n);
	for (size_t i = 0; i < n; i++) if (lower_ascii(p[i]) != lower_ascii(find[i])) return 0;
	return 1;
}

static size_t find_forward(const char *buf, size_t start, size_t end, const char *find, size_t n, int match_case)
{
	if (n > end || start > end - n) return SIZE_MAX;
	if (match_case) {
		const char *p = memmem(buf + start, end - start, find, n);
		return p ? (size_t)(p - buf) : SIZE_MAX;
	}
	for (size_t i = start; i <= end - n; i++) if (matches(buf + i, find, n, 0)) return i;
	return SIZE_MAX;
}

size_t wd_find(const struct wdoc *d, const char *text, size_t start, int match_case, int backward)
{
	size_t n = strlen(text), end = d->len - 1;
	if (!n || n > end || !inline_text(text, n)) return SIZE_MAX;
	if (!backward) return find_forward(d->buf, start, end, text, n, match_case);
	if (start > end - n + 1) start = end - n + 1;
	while (start) {
		start--;
		if (matches(d->buf + start, text, n, match_case)) return start;
	}
	return SIZE_MAX;
}

int wd_replace(struct wdoc *d, const char *find, const char *replace, int match_case, int all,
               size_t *caret, size_t *anchor)
{
	size_t qn = strlen(find), rn = strlen(replace), end = d->len - 1;
	if (!qn || qn > end) return 0;
	if (rn > WD_MAX_TEXT || !inline_text(find, qn) || !inline_text(replace, rn)) return -1;
	size_t lo = *caret < *anchor ? *caret : *anchor, hi = *caret > *anchor ? *caret : *anchor;
	int count = 0;
	if (all) {
		for (size_t at = 0; (at = find_forward(d->buf, at, end, find, qn, match_case)) != SIZE_MAX; at += qn)
			count++;
	} else if (hi <= end && hi - lo == qn && matches(d->buf + lo, find, qn, match_case)) count = 1;
	if (!count) return 0;
	if (rn > qn && (rn - qn) > (WD_MAX_TEXT - d->len) / (size_t)count) return -1;
	size_t len = d->len - (size_t)count * qn + (size_t)count * rn;
	char *buf = malloc(len);
	struct wd_style *style = malloc(len * sizeof *style);
	struct wd_para *para = malloc((size_t)d->npara * sizeof *para);
	struct wsnap *before = malloc(sizeof *before);
	if (!buf || !style || !para || !before) { free(buf); free(style); free(para); free(before); return -1; }
	size_t out = 0, first = SIZE_MAX;
	for (int p = 0; p < d->npara; p++) {
		para[p] = d->para[p];
		para[p].start = (int)out;
		size_t pos = (size_t)d->para[p].start, pe = wd_para_end(d, p);
		while (pos <= pe) {
			size_t at = all ? find_forward(d->buf, pos, pe, find, qn, match_case) :
			            pos <= lo && lo < pe ? lo : SIZE_MAX;
			size_t copy = (at == SIZE_MAX ? pe + 1 : at) - pos;
			memcpy(buf + out, d->buf + pos, copy);
			memcpy(style + out, d->sty + pos, copy * sizeof *style);
			out += copy;
			if (at == SIZE_MAX) break;
			memcpy(buf + out, replace, rn);
			for (size_t j = 0; j < rn; j++) { style[out + j] = d->sty[at]; style[out + j].image = 0; }
			out += rn;
			if (first == SIZE_MAX) first = out;
			pos = at + qn;
		}
	}
	*before = (struct wsnap){
		.buf = d->buf, .sty = d->sty, .len = d->len, .cap = d->cap,
		.para = d->para, .npara = d->npara, .cap_para = d->cap_para, .caret = *caret, .anchor = *anchor,
		.bytes = d->cap * (1 + sizeof *style) + (size_t)d->cap_para * sizeof *para + sizeof *before,
	};
	remember_undo(d, before, 0);
	d->buf = buf; d->sty = style; d->len = d->cap = len;
	d->para = para; d->cap_para = d->npara;
	d->modified = 1;
	d->version++;
	*caret = *anchor = first;
	return count;
}

/* ---- files ------------------------------------------------------------------------------------------------------------ */

struct mb { char *p; size_t n, cap; int bad; };

static void mb_put(struct mb *m, const char *s, size_t n)
{
	if (m->bad) return;
	if (m->n + n + 1 > m->cap) {
		size_t nc = m->cap ? m->cap : 4096;
		while (nc < m->n + n + 1) nc *= 2;
		char *p = realloc(m->p, nc);
		if (!p) { m->bad = 1; return; }
		m->p = p; m->cap = nc;
	}
	memcpy(m->p + m->n, s, n);
	m->n += n;
	m->p[m->n] = 0;
}

static void mb_printf(struct mb *m, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void mb_printf(struct mb *m, const char *fmt, ...)
{
	char t[160];
	va_list ap;
	va_start(ap, fmt);
	int l = vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	if (l > 0) mb_put(m, t, (size_t)l < sizeof t ? (size_t)l : sizeof t - 1);
}

static char *save_vxd(const struct wdoc *d, size_t *n)
{
	struct mb m = { 0 };
	int rich = 0;
	unsigned char used[WD_IMAGES+1] = {0};
	for (int i=0; i<d->npara; i++) if (d->para[i].cols || d->para[i].page) rich = 1;
	if (d->media_bytes)
		for (size_t i=0; i<d->len; i++) if (d->sty[i].image) used[d->sty[i].image] = rich = 1;
	mb_put(&m, rich ? "VXD2\n" : "VXD1\n", 5);
	for (int i=1; i<=WD_IMAGES; i++) if (used[i]) {
		const struct wd_image *im = &d->images[i-1];
		mb_printf(&m,"image %d %d %d %zu\n",i,im->width,im->height,im->len);
		mb_put(&m,(const char *)im->data,im->len);
		mb_put(&m,"\n",1);
	}
	for (int p = 0; p < d->npara; p++) {
		size_t s = (size_t)d->para[p].start, e = wd_para_end(d, p);
		struct wd_style mk = d->sty[e];
		mb_printf(&m, "p %d %d %d %d %d %d %d\n", d->para[p].align, d->para[p].spacing, d->para[p].list, d->para[p].head, mk.flags, mk.size, mk.col);
		if (rich) mb_printf(&m,"layout %d %d %d\n",d->para[p].cols,d->para[p].cell,d->para[p].page);
		for (size_t i = s; i < e;) {
			if (d->sty[i].image) {
				mb_printf(&m,"picture %d\n",d->sty[i].image);
				i += 3;
				continue;
			}
			size_t j = i + 1;
			while (j < e && (same_style(d->sty[j], d->sty[i]) || ((unsigned char)d->buf[j] & 0xc0) == 0x80)) j++;
			mb_printf(&m, "r %d %d %d ", d->sty[i].flags, d->sty[i].size, d->sty[i].col);
			size_t from = i;
			for (size_t k = i; k < j; k++) {
				if (d->buf[k] == '\\' || d->buf[k] == '\t') {
					mb_put(&m, d->buf + from, k - from);
					mb_put(&m, d->buf[k] == '\\' ? "\\\\" : "\\t", 2);
					from = k + 1;
				}
			}
			mb_put(&m, d->buf + from, j - from);
			mb_put(&m, "\n", 1);
			i = j;
		}
	}
	if (m.bad) { free(m.p); return NULL; }
	*n = m.n;
	return m.p;
}

static char *save_txt(const struct wdoc *d, size_t *n)
{
	struct mb m = { 0 };
	if (d->len == 1) { m.p = calloc(1, 1); *n = 0; return m.p; }          /* one empty paragraph: an empty file */
	int num = 0;
	for (int p = 0; p < d->npara; p++) {
		size_t s = (size_t)d->para[p].start, e = wd_para_end(d, p);
		if (d->para[p].list == WL_BULLET) { mb_put(&m, "\xe2\x80\xa2 ", 4); num = 0; }
		else if (d->para[p].list == WL_NUMBER) { mb_printf(&m, "%d. ", ++num); }
		else num = 0;
		for (size_t i=s; i<e;) {
			if (d->sty[i].image) { mb_put(&m,"[Image]",7); i+=3; }
			else { size_t j=i+1; while (j<e && !d->sty[j].image) j++; mb_put(&m,d->buf+i,j-i); i=j; }
		}
		mb_put(&m, d->para[p].cell+1 < d->para[p].cols ? "\t" : "\n", 1);
	}
	if (m.bad) { free(m.p); return NULL; }
	*n = m.n;
	return m.p;
}

char *wd_save(const struct wdoc *d, int kind, size_t *n) { return kind == WF_VXD ? save_vxd(d, n) : save_txt(d, n); }

/* Appending to a document that is being built. */
static int add_text(struct wdoc *t, const char *src, size_t n, struct wd_style st, int nl_ok)
{
	if (n > WD_MAX_TEXT) return -1;
	if (grow(t, t->len + n * 3 + 8)) return -1;
	size_t m = clean(src, n, NULL, 0, st, t->buf + t->len, t->sty + t->len, nl_ok);
	t->len += m;
	return t->len > WD_MAX_TEXT ? -1 : 0;
}

static int add_para(struct wdoc *t, struct wd_para p)
{
	if (t->npara >= WD_MAX_PARAS || grow_para(t, t->npara + 1)) return -1;
	p.start = (int)t->len;
	t->para[t->npara++] = p;
	return 0;
}

static int add_newline(struct wdoc *t, struct wd_style st)
{
	if (t->len + 1 > WD_MAX_TEXT || grow(t, t->len + 2)) return -1;
	t->buf[t->len] = '\n';
	t->sty[t->len++] = st;
	return 0;
}

static void finish_load(struct wdoc *d, struct wdoc *t)
{
	drop_stacks(d);
	free_media(d);
	free(d->buf); free(d->sty); free(d->para);
	t->version = d->version + 1;
	t->modified = 0;
	*d = *t;
}

static void discard(struct wdoc *t) { free_media(t); free(t->buf); free(t->sty); free(t->para); }

static int load_txt(struct wdoc *d, const char *data, size_t n, char *err, size_t el)
{
	struct wdoc t = { 0 };
	if (add_text(&t, data, n, WD_DEFAULT_STYLE, 1)) { snprintf(err, el, "The file is too big for Writer."); discard(&t); return -1; }
	if (!t.len || t.buf[t.len - 1] != '\n') {
		if (add_newline(&t, WD_DEFAULT_STYLE)) { snprintf(err, el, "The file is too big for Writer."); discard(&t); return -1; }
	}
	struct wd_para base = { 0, WA_LEFT, WD_DEF_SPACING, WL_NONE, 0 };
	if (grow_para(&t, 1)) goto nomem;
	t.para[t.npara++] = base;                                   /* start 0 */
	for (size_t i = 0; i < t.len; i++) {
		if (t.buf[i] == '\n' && i + 1 < t.len) {
			if (t.npara >= WD_MAX_PARAS) { snprintf(err, el, "The file has too many lines for Writer (the most is %d).", WD_MAX_PARAS); discard(&t); return -1; }
			base.start = (int)i + 1;
			if (grow_para(&t, t.npara + 1)) goto nomem;
			t.para[t.npara++] = base;
		}
	}
	finish_load(d, &t);
	return 0;
nomem:
	snprintf(err, el, "Out of memory.");
	discard(&t);
	return -1;
}

/* A whole number from s (digits, then a space or the end of the line, which is not used up). */
static int pint(const char **s, const char *end, int *v)
{
	const char *p = *s;
	int x = 0, nd = 0;
	while (p < end && *p >= '0' && *p <= '9' && nd < 5) { x = x * 10 + (*p - '0'); p++; nd++; }
	if (!nd) return -1;
	if (p < end) { if (*p != ' ') return -1; p++; }
	*s = p;
	*v = x;
	return 0;
}

static int style_ok(int f, int s, int c) { return f >= 0 && f <= 7 && s >= WD_MIN_SIZE && s <= WD_MAX_SIZE && c >= 0 && c < WD_NCOLOURS; }

static int load_vxd(struct wdoc *d, const char *data, size_t n, char *err, size_t el)
{
	struct wdoc t = { 0 };
	const char *p = data, *end = data + n;
	int lineno = 0, open = 0, rich = 0, pictures = 0;
	struct wd_para cur = { 0 };
	struct wd_style mark = WD_DEFAULT_STYLE;
	char *tmp = NULL;
	size_t tmpcap = 0;
#define FAIL(...) do { snprintf(err, el, __VA_ARGS__); free(tmp); discard(&t); return -1; } while (0)
	if (n >= 3 && !memcmp(data, "\xef\xbb\xbf", 3)) p += 3;               /* a byte order mark some editors add */
	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p)), *le = nl ? nl : end, *next = nl ? nl + 1 : end;
		if (le > p && le[-1] == '\r') le--;
		lineno++;
		if (lineno == 1) {
			if (le-p == 4 && !memcmp(p,"VXD2",4)) { rich = 1; p = next; continue; }
			if (le - p == 4 && !memcmp(p, "VXD1", 4)) { p = next; continue; }
			if (le - p >= 3 && !memcmp(p, "VXD", 3)) FAIL("This document was made by a newer version of Writer.");
			FAIL("This is not a Writer document (it does not start with VXD1 or VXD2).");
		}
		if (le == p || *p == '#') { p = next; continue; }
		if (rich && le-p >= 6 && !memcmp(p,"image ",6)) {
			const char *s = p+6;
			int id,w,h;
			if (open || pint(&s,le,&id) || pint(&s,le,&w) || pint(&s,le,&h) || s==le) FAIL("Bad image header.");
			size_t len = 0;
			for (; s<le; s++) {
				if (*s<'0' || *s>'9' || len > WD_MEDIA_MAX) FAIL("Bad image length.");
				len = len*10 + (*s-'0');
			}
			if (len >= (size_t)(end-next) || next[len]!='\n' || add_image(&t,id,next,len,w,h)) FAIL("Invalid embedded image.");
			next += len+1;
		} else if (rich && open && le-p >= 7 && !memcmp(p,"layout ",7)) {
			const char *s = p+7;
			int cols,cell,page;
			if (pint(&s,le,&cols) || pint(&s,le,&cell) || pint(&s,le,&page) || s!=le || cols>8 || cell>7 || page>1)
				FAIL("Invalid layout.");
			struct wd_para *a = &t.para[t.npara-1];
			a->cols = cols; a->cell = cell; a->page = page;
		} else if (rich && open && le-p >= 8 && !memcmp(p,"picture ",8)) {
			const char *s = p+8;
			int id;
			if (pint(&s,le,&id) || s!=le || id<1 || id>WD_IMAGES || !t.images[id-1].data) FAIL("Missing image.");
			struct wd_style st = WD_DEFAULT_STYLE;
			st.image = id;
			if (++pictures > WD_MAX_PICTURES || add_text(&t,WD_OBJECT,3,st,0)) FAIL("Document too large.");
		} else if (*p == 'p' && p + 1 < le && p[1] == ' ') {
			const char *s = p + 2;
			int a, sp, li, he, f, sz, c;
			if (pint(&s, le, &a) || pint(&s, le, &sp) || pint(&s, le, &li) || pint(&s, le, &he) || pint(&s, le, &f) || pint(&s, le, &sz) ||
			    pint(&s, le, &c) || s != le)
				FAIL("Line %d: the paragraph line is damaged.", lineno);
			if (a > WA_JUSTIFY || !(sp == 100 || sp == 115 || sp == 150 || sp == 200) || li > WL_NUMBER || he > 3 || !style_ok(f, sz, c))
				FAIL("Line %d: a paragraph setting is out of range.", lineno);
			if (open && add_newline(&t, mark)) FAIL("The document is too big for Writer.");
			cur = (struct wd_para){ 0, (uint8_t)a, (uint8_t)sp, (uint8_t)li, (uint8_t)he };
			mark = (struct wd_style){ (uint8_t)f, (uint8_t)sz, (uint8_t)c };
			if (t.npara >= WD_MAX_PARAS) FAIL("The document has too many paragraphs for Writer.");
			if (add_para(&t, cur)) FAIL("Out of memory.");
			open = 1;
		} else if (*p == 'r' && p + 1 < le && p[1] == ' ') {
			const char *s = p + 2;
			int f, sz, c;
			if (!open) FAIL("Line %d: text before the first paragraph.", lineno);
			if (pint(&s, le, &f) || pint(&s, le, &sz) || pint(&s, le, &c)) FAIL("Line %d: the text line is damaged.", lineno);
			if (!style_ok(f, sz, c)) FAIL("Line %d: a letter setting is out of range.", lineno);
			size_t room = (size_t)(le - s);
			if (room + 1 > tmpcap) { char *q = realloc(tmp, room + 1); if (!q) FAIL("Out of memory."); tmp = q; tmpcap = room + 1; }
			size_t o = 0;
			for (const char *q = s; q < le; q++) {
				if (*q == '\\') {
					if (q + 1 >= le) FAIL("Line %d: a backslash at the end of the line.", lineno);
					q++;
					if (*q == '\\') tmp[o++] = '\\';
					else if (*q == 't') tmp[o++] = '\t';
					else FAIL("Line %d: a backslash must be followed by \\ or t.", lineno);
				} else tmp[o++] = *q;
			}
			if (add_text(&t, tmp, o, (struct wd_style){ (uint8_t)f, (uint8_t)sz, (uint8_t)c }, 0)) FAIL("The document is too big for Writer.");
		} else FAIL("Line %d: not understood.", lineno);
		p = next;
	}
	if (!lineno) FAIL("The file is empty.");
	if (!open) FAIL("The document has no paragraphs.");
	if (check_rows(&t,0)) FAIL("Incomplete table row.");
	if (add_newline(&t, mark)) FAIL("The document is too big for Writer.");
#undef FAIL
	free(tmp);
	finish_load(d, &t);
	return 0;
}

int wd_load(struct wdoc *d, const char *data, size_t n, int kind, char *err, size_t errlen)
{
	if (errlen) err[0] = 0;
	return kind == WF_VXD ? load_vxd(d, data, n, err, errlen) : load_txt(d, data, n, err, errlen);
}
