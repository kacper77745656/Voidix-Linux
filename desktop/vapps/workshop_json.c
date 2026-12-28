/* JSON for Workshop (workshop_json.h). */
#include "workshop_json.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEPTH 64

/* All of a tree lies in a few big pieces of memory: the first one starts with the root. */
struct piece { struct piece *next; size_t n, cap; _Alignas(16) char data[]; };
struct reader { const unsigned char *pos, *end; struct piece *first, *last; size_t want; };

static void *take_mem(struct reader *r, size_t n, size_t align)
{
	struct piece *p = r->last;
	size_t at = p ? (p->n + align - 1) & ~(align - 1) : 0;
	if (!p || at + n > p->cap) {
		size_t cap = r->want > n ? r->want : n;
		if (!(p = malloc(sizeof *p + cap))) return NULL;
		*p = (struct piece){ .cap = cap };
		if (r->last) r->last->next = p;
		else r->first = p;
		r->last = p;
		at = 0;
	}
	p->n = at + n;
	return p->data + at;
}

static struct wj *node(struct reader *r, int type)
{
	struct wj *j = take_mem(r, sizeof *j, 16);
	if (j) *j = (struct wj){ .type = type, .key = "", .str = "" };
	return j;
}

static void space(struct reader *r)
{
	while (r->pos < r->end && (*r->pos == ' ' || *r->pos == '\t' || *r->pos == '\n' || *r->pos == '\r')) r->pos++;
}

static int take(struct reader *r, unsigned char c)
{
	if (r->pos == r->end || *r->pos != c) return 0;
	r->pos++;
	return 1;
}

static int hex4(struct reader *r, uint32_t *out)
{
	uint32_t v = 0;
	if (r->end - r->pos < 4) return 0;
	for (int i = 0; i < 4; i++) {
		unsigned c = *r->pos++, low = c | 32;
		if (c >= '0' && c <= '9') v = v * 16 + (c - '0');
		else if (low >= 'a' && low <= 'f') v = v * 16 + (low - 'a' + 10);
		else return 0;
	}
	*out = v;
	return 1;
}

static char *put(char *o, uint32_t c)
{
	if (!c || (c >= 0xd800 && c <= 0xdfff) || c > 0x10ffff) c = 0xfffd;
	if (c < 0x80) *o++ = (char)c;
	else if (c < 0x800) { *o++ = (char)(0xc0 | c >> 6); *o++ = (char)(0x80 | (c & 63)); }
	else if (c < 0x10000) { *o++ = (char)(0xe0 | c >> 12); *o++ = (char)(0x80 | (c >> 6 & 63)); *o++ = (char)(0x80 | (c & 63)); }
	else { *o++ = (char)(0xf0 | c >> 18); *o++ = (char)(0x80 | (c >> 12 & 63)); *o++ = (char)(0x80 | (c >> 6 & 63)); *o++ = (char)(0x80 | (c & 63)); }
	return o;
}

/* How many bytes the well-formed character at p has (RFC 3629), 0 if it is none. */
static int utf8(const unsigned char *p, const unsigned char *end)
{
	unsigned c = p[0], lo = 0x80, hi = 0xbf;
	int n = c < 0x80 ? 1 : c >= 0xc2 && c <= 0xdf ? 2 : (c & 0xf0) == 0xe0 ? 3 : c >= 0xf0 && c <= 0xf4 ? 4 : 0;
	if (!n || end - p < n) return 0;
	if (c == 0xe0) lo = 0xa0; else if (c == 0xed) hi = 0x9f; else if (c == 0xf0) lo = 0x90; else if (c == 0xf4) hi = 0x8f;
	for (int i = 1; i < n; i++, lo = 0x80, hi = 0xbf) if (p[i] < lo || p[i] > hi) return 0;
	return n;
}

/* RFC 8259 7: a text, with its escapes put back. */
static const char *text(struct reader *r)
{
	const unsigned char *e = ++r->pos;
	size_t bad = 0;
	while (e < r->end && *e != '"') { if (*e == '\\' && ++e == r->end) return NULL; bad += *e >= 0x80; e++; }
	if (e == r->end) return NULL;
	/* Every escape is at least as long as what it stands for; a stray byte becomes three. */
	char *s = take_mem(r, (size_t)(e - r->pos) + 2 * bad + 1 + 2, 1), *o = s;
	if (!s) return NULL;
	while (*r->pos != '"') {
		unsigned c = *r->pos;
		if (c < 0x20) return NULL;
		if (c == '\\') {
			uint32_t u, v;
			r->pos++;
			switch (*r->pos++) {
			case '"': *o++ = '"'; break;
			case '\\': *o++ = '\\'; break;
			case '/': *o++ = '/'; break;
			case 'b': *o++ = '\b'; break;
			case 'f': *o++ = '\f'; break;
			case 'n': *o++ = '\n'; break;
			case 'r': *o++ = '\r'; break;
			case 't': *o++ = '\t'; break;
			case 'u':
				if (!hex4(r, &u)) return NULL;
				if (u >= 0xd800 && u <= 0xdbff && r->end - r->pos >= 6 && r->pos[0] == '\\' && r->pos[1] == 'u') {
					const unsigned char *back = r->pos;
					r->pos += 2;
					if (!hex4(r, &v)) return NULL;
					if (v >= 0xdc00 && v <= 0xdfff) u = 0x10000 + ((u - 0xd800) << 10) + (v - 0xdc00);
					else r->pos = back;
				}
				o = put(o, u);
				break;
			default: return NULL;
			}
		} else if (c < 0x80) { *o++ = (char)c; r->pos++; }
		else {
			int n = utf8(r->pos, r->end);
			if (!n) { o = put(o, 0xfffd); r->pos++; }
			else { memcpy(o, r->pos, (size_t)n); o += n; r->pos += n; }
		}
	}
	r->pos++;
	*o = 0;
	return s;
}

static int digits(struct reader *r)
{
	const unsigned char *s = r->pos;
	while (r->pos < r->end && *r->pos >= '0' && *r->pos <= '9') r->pos++;
	return r->pos != s;
}

static struct wj *number(struct reader *r)
{
	const unsigned char *s = r->pos;
	take(r, '-');
	if (!take(r, '0') && !digits(r)) return NULL;
	if (take(r, '.') && !digits(r)) return NULL;
	if (take(r, 'e') || take(r, 'E')) { if (!take(r, '+')) take(r, '-'); if (!digits(r)) return NULL; }
	struct wj *j = node(r, WJ_NUMBER);
	size_t n = (size_t)(r->pos - s);
	char *t = j ? take_mem(r, n + 1, 1) : NULL;
	if (!t) return NULL;
	memcpy(t, s, n);
	t[n] = 0;
	j->str = t;
	return j;
}

static struct wj *word(struct reader *r, const char *w, int type)
{
	size_t n = strlen(w);
	if ((size_t)(r->end - r->pos) < n || memcmp(r->pos, w, n)) return NULL;
	r->pos += n;
	return node(r, type);
}

static struct wj *value(struct reader *r, int depth)
{
	space(r);
	if (r->pos == r->end) return NULL;
	unsigned c = *r->pos;
	if (c == '"') {
		struct wj *j = node(r, WJ_STRING);
		return j && (j->str = text(r)) ? j : NULL;
	}
	if (c == 't') return word(r, "true", WJ_TRUE);
	if (c == 'f') return word(r, "false", WJ_FALSE);
	if (c == 'n') return word(r, "null", WJ_NULL);
	if (c != '{' && c != '[') return number(r);
	if (depth >= DEPTH) return NULL;
	r->pos++;
	struct wj *j = node(r, c == '{' ? WJ_OBJECT : WJ_ARRAY), **last;
	unsigned char end = c == '{' ? '}' : ']';
	if (!j) return NULL;
	last = &j->child;
	space(r);
	if (take(r, end)) return j;
	for (;;) {
		const char *key = "";
		if (c == '{') {
			space(r);
			if (r->pos == r->end || *r->pos != '"' || !(key = text(r))) return NULL;
			space(r);
			if (!take(r, ':')) return NULL;
		}
		struct wj *v = value(r, depth + 1);
		if (!v) return NULL;
		v->key = key;
		*last = v;
		last = &v->next;
		space(r);
		if (take(r, end)) return j;
		if (!take(r, ',')) return NULL;
	}
}

static void free_mem(struct piece *p) { while (p) { struct piece *n = p->next; free(p); p = n; } }

struct wj *wj_parse(const char *t, size_t n)
{
	struct reader r = { (const unsigned char *)t, (const unsigned char *)t + n, NULL, NULL, n * 2 + 1024 };
	struct wj *j = value(&r, 0);
	if (j) { space(&r); if (r.pos != r.end) j = NULL; }
	if (!j) free_mem(r.first);
	return j;
}

void wj_free(struct wj *root) { if (root) free_mem((struct piece *)((char *)root - offsetof(struct piece, data))); }

const struct wj *wj_get(const struct wj *o, const char *key)
{
	if (!o || o->type != WJ_OBJECT) return NULL;
	for (const struct wj *c = o->child; c; c = c->next) if (!strcmp(c->key, key)) return c;
	return NULL;
}
const char *wj_str(const struct wj *o, const char *key) { const struct wj *m = wj_get(o, key); return m ? m->str : ""; }
double wj_num(const struct wj *o, const char *key, double other)
{
	const struct wj *m = wj_get(o, key);
	if (!m || (m->type != WJ_NUMBER && m->type != WJ_STRING)) return other;
	char *e;
	double v = strtod(m->str, &e);
	return e == m->str || v != v ? other : v;
}
int wj_is(const struct wj *o, const char *key, const char *str) { const struct wj *m = wj_get(o, key); return m && m->type == WJ_STRING && !strcmp(m->str, str); }
int wj_true(const struct wj *o, const char *key) { const struct wj *m = wj_get(o, key); return m && m->type == WJ_TRUE; }
int wj_count(const struct wj *a) { int n = 0; for (const struct wj *c = a ? a->child : NULL; c; c = c->next) n++; return n; }

/* ---- text that grows ---- */

void wb_add(struct wbuf *b, const char *s, size_t n)
{
	if (b->bad) return;
	if (b->n + n + 1 > b->cap) {
		size_t cap = b->cap ? b->cap : 64;
		while (cap < b->n + n + 1) cap *= 2;
		char *p = realloc(b->p, cap);
		if (!p) { b->bad = 1; return; }
		b->p = p;
		b->cap = cap;
	}
	memcpy(b->p + b->n, s, n);
	b->p[b->n += n] = 0;
}
void wb_free(struct wbuf *b) { free(b->p); *b = (struct wbuf){ 0 }; }
void wb_cut(struct wbuf *b, size_t n)
{
	if (n >= b->n) {
		if (b->cap > 1 << 16) wb_free(b);                        /* (one big message does not keep its room for ever) */
		else { b->n = 0; if (b->p) b->p[0] = 0; }
		return;
	}
	memmove(b->p, b->p + n, b->n - n + 1);
	b->n -= n;
}

static void quoted(struct wbuf *b, const char *s)
{
	wb_add(b, "\"", 1);
	for (const char *p = s; ; p++) {
		unsigned char c = (unsigned char)*p;
		if (c >= 0x20 && c != '"' && c != '\\') continue;
		wb_add(b, s, (size_t)(p - s));
		if (!c) break;
		char e[8];
		if (c == '"' || c == '\\') snprintf(e, sizeof e, "\\%c", c);
		else if (c == '\n') strcpy(e, "\\n");
		else snprintf(e, sizeof e, "\\u%04x", c);
		wb_add(b, e, strlen(e));
		s = p + 1;
	}
	wb_add(b, "\"", 1);
}

static void tree(struct wbuf *b, const struct wj *j)
{
	static const char *const plain[] = { "null", "true", "false" };
	if (!j || j->type <= WJ_FALSE) { wb_f(b, "%s", plain[j ? j->type : 0]); return; }
	if (j->type == WJ_NUMBER) { wb_f(b, "%s", j->str); return; }
	if (j->type == WJ_STRING) { quoted(b, j->str); return; }
	wb_add(b, j->type == WJ_OBJECT ? "{" : "[", 1);
	for (const struct wj *c = j->child; c; c = c->next) {
		if (j->type == WJ_OBJECT) { quoted(b, c->key); wb_add(b, ":", 1); }
		tree(b, c);
		if (c->next) wb_add(b, ",", 1);
	}
	wb_add(b, j->type == WJ_OBJECT ? "}" : "]", 1);
}

void wb_f(struct wbuf *b, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	for (const char *p = fmt; ; p++) {
		if (*p && *p != '%') continue;
		wb_add(b, fmt, (size_t)(p - fmt));
		if (!*p) break;
		char t[32];
		switch (*++p) {
		case 's': { const char *s = va_arg(ap, const char *); wb_add(b, s, strlen(s)); break; }
		case 'q': quoted(b, va_arg(ap, const char *)); break;
		case 'd': wb_add(b, t, (size_t)snprintf(t, sizeof t, "%d", va_arg(ap, int))); break;
		case 'l': wb_add(b, t, (size_t)snprintf(t, sizeof t, "%lld", va_arg(ap, long long))); break;
		case 'j': tree(b, va_arg(ap, const struct wj *)); break;
		default: wb_add(b, "%", 1);
		}
		fmt = p + 1;
	}
	va_end(ap);
}
