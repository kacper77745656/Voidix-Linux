/* Workshop's text: see workshop_text.h. */
#include "workshop_text.h"
#include "vwin.h"
#include "look.h"
#include "font.h"
#include <linux/input-event-codes.h>
#include <stdlib.h>
#include <string.h>

enum { T_BOLD = 1, T_ITALIC = 2, T_CODE = 4, T_LINK = 8, T_MUTED = 16 };
enum { L_CODE = 1, L_FIRST = 2, L_LAST = 4, L_QUOTE = 8, L_RULE = 16, L_BULLET = 32, L_ROW = 64 };

struct span { int off, len, style; };
struct lay {
	struct wtext *t;
	struct vk_font *f;
	struct span *span;
	int nspan, span_cap;
	int y, s, w;
};

static int glyph_w(int s) { return 8 * s; }
static int glyph_h(int s) { return 16 * s; }
static int chars(const char *p, int n) { int k = 0; for (int i = 0; i < n; i++) k += ((unsigned char)p[i] & 0xc0) != 0x80; return k; }
static int next_char(const char *p, int n, int i) { for (i++; i < n && ((unsigned char)p[i] & 0xc0) == 0x80; i++); return i; }
static int prev_char(const char *p, int i) { for (i--; i > 0 && ((unsigned char)p[i] & 0xc0) == 0x80; i--); return i; }

static int width_of(struct vk_font *f, const char *p, int n, int px, int style, int s)
{
	char b[512], *t = b;
	if (n <= 0) return 0;
	if (style & T_CODE) return chars(p, n) * glyph_w(s);
	if (n >= (int)sizeof b && !(t = malloc((size_t)n + 1))) return 0;
	memcpy(t, p, (size_t)n);
	t[n] = 0;
	int w = vk_text_width(f, (style & T_BOLD ? VK_SEMIBOLD : VK_REGULAR) | (style & T_ITALIC ? VK_ITALIC : 0), px, t);
	if (t != b) free(t);
	return w;
}

/* ---- laying out ---- */

static int put(struct wtext *t, const char *p, int n)          /* where it is in s */
{
	char *s = vk_grow(t->s, &t->cap, t->n + n + 1, 1);
	if (!s) return t->n;
	t->s = s;
	memcpy(s + t->n, p, (size_t)n);
	t->n += n;
	s[t->n] = 0;
	return t->n - n;
}
static void span(struct lay *l, const char *p, int n, int style)
{
	if (n <= 0) return;
	int off = put(l->t, p, n);
	if (l->nspan && l->span[l->nspan - 1].style == style && l->span[l->nspan - 1].off + l->span[l->nspan - 1].len == off) { l->span[l->nspan - 1].len += n; return; }
	struct span *v = vk_grow(l->span, &l->span_cap, l->nspan + 1, sizeof *v);
	if (!v) return;
	l->span = v;
	v[l->nspan++] = (struct span){ off, n, style };
}
static struct wt_line *new_line(struct lay *l, int px, int h, int x0, int x1, int look, int off)
{
	struct wtext *t = l->t;
	struct wt_line *v = vk_grow(t->line, &t->line_cap, t->nline + 1, sizeof *v);
	if (!v) return NULL;
	t->line = v;
	v[t->nline] = (struct wt_line){ .y = l->y, .h = h, .px = px, .off = off, .end = off, .run = t->nrun, .x0 = x0, .x1 = x1, .look = look };
	return &v[t->nline++];
}
static void add_run(struct lay *l, int off, int n, int style)
{
	struct wtext *t = l->t;
	struct wt_line *k = &t->line[t->nline - 1];
	struct wt_run *r = k->nruns ? &t->run[t->nrun - 1] : NULL;
	k->end = off + n;
	if (r && r->style == style && r->off + r->len == off) { r->len += n; return; }
	struct wt_run *v = vk_grow(t->run, &t->run_cap, t->nrun + 1, sizeof *v);
	if (!v) return;
	t->run = v;
	v[t->nrun++] = (struct wt_run){ .off = off, .len = n, .style = style };
	k->nruns++;
}
static void end_line(struct lay *l)                             /* its runs get their places */
{
	struct wtext *t = l->t;
	if (!t->nline) return;
	struct wt_line *k = &t->line[t->nline - 1];
	int x = k->x0, up, down;
	vk_text_metrics(l->f, VK_REGULAR, k->px, &up, &down);
	k->base = (k->h - up - down) / 2 + up;
	for (int i = k->run; i < k->run + k->nruns; i++) {
		struct wt_run *r = &t->run[i];
		int pad = r->style & T_CODE && !(k->look & L_CODE) ? 3 * l->s : 0;
		r->x = x + pad;
		r->w = width_of(l->f, t->s + r->off, r->len, k->px, r->style, l->s);
		x = r->x + r->w + pad;
	}
	if (x > t->used) t->used = x;
	l->y += k->h;
}

/* The spans since `first` become lines between x0 and x1, broken at spaces; a word that is wider is broken anywhere. */
static void flow(struct lay *l, int first, int px, int h, int x0, int x1, int look, int keep)
{
	struct wtext *t = l->t;
	int off = first < l->nspan ? l->span[first].off : t->n;
	if (!new_line(l, px, h, x0, x1, look, off)) return;
	int x = x0, empty = 1;
	for (int i = first, at = 0; i < l->nspan; ) {
		struct span *v = &l->span[i];
		if (at >= v->len) { i++; at = 0; continue; }
		const char *p = t->s + v->off;
		if (p[at] == '\n') {
			int o = v->off + at++;
			t->line[t->nline - 1].end = o;
			end_line(l);
			if (!new_line(l, px, h, x0, x1, look, o + 1)) return;
			x = x0; empty = 1;
			continue;
		}
		if (p[at] == ' ') {
			int e = at;
			while (e < v->len && p[e] == ' ') e++;
			int w = width_of(l->f, p + at, e - at, px, v->style, l->s);
			if (!empty || keep) { add_run(l, v->off + at, e - at, v->style); x += w; }
			at = e;
			continue;
		}
		/* a word: up to a space, over several spans perhaps */
		int w = 0, j = i, ja = at;
		while (j < l->nspan) {
			const char *q = t->s + l->span[j].off;
			int e = ja;
			while (e < l->span[j].len && q[e] != ' ' && q[e] != '\n') e++;
			w += width_of(l->f, q + ja, e - ja, px, l->span[j].style, l->s);
			if (e < l->span[j].len) { ja = e; break; }
			j++; ja = 0;
		}
		if (!empty && x + w > x1) {
			end_line(l);
			if (!new_line(l, px, h, x0, x1, look, v->off + at)) return;
			x = x0; empty = 1;
			v = &l->span[i];
		}
		while (i < j || (i == j && at < ja)) {
			v = &l->span[i];
			p = t->s + v->off;
			int e = i < j ? v->len : ja, pw = width_of(l->f, p + at, e - at, px, v->style, l->s);
			if (x + pw > x1 && x1 - x0 > 4 * px) {          /* as much of it as there is room for */
				int k = at, kw = 0;
				while (k < e) {
					int nx = next_char(p, v->len, k), cw = width_of(l->f, p + k, nx - k, px, v->style, l->s);
					if (x + kw + cw > x1 && (k > at || !empty)) break;
					kw += cw; k = nx;
				}
				if (k > at) { add_run(l, v->off + at, k - at, v->style); at = k; }
				if (at < e) {
					end_line(l);
					if (!new_line(l, px, h, x0, x1, look, v->off + at)) return;
					x = x0; empty = 1;
					continue;
				}
				x += kw;
			} else { add_run(l, v->off + at, e - at, v->style); x += pw; at = e; }
			empty = 0;
			if (i < j) { i++; at = 0; }
		}
	}
	end_line(l);
}

static int word_char(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80; }
static int find_in(const char *p, int n, int from, const char *what)
{
	int k = (int)strlen(what);
	for (int i = from; i + k <= n; i++) if (!memcmp(p + i, what, (size_t)k)) return i;
	return -1;
}

/* The marks inside a line: bold, italic, code, links. */
static void inline_marks(struct lay *l, const char *p, int n, int style)
{
	int from = 0, i = 0;
	#define FLUSH(to) do { span(l, p + from, (to) - from, style); } while (0)
	while (i < n) {
		char c = p[i];
		if (c == '\\' && i + 1 < n && strchr("\\`*_[]()#-+.!<>|{}~", p[i + 1])) { FLUSH(i); from = i + 1; i += 2; continue; }
		if (c == '`') {
			int k = 1;
			while (i + k < n && p[i + k] == '`') k++;
			char fence[8] = "```````";
			if (k < 8) {
				fence[k] = 0;
				int e = find_in(p, n, i + k, fence);
				if (e > 0) {
					FLUSH(i);
					int a = i + k, b = e;
					if (b - a > 2 && p[a] == ' ' && p[b - 1] == ' ') { a++; b--; }
					span(l, p + a, b - a, (style & ~(T_BOLD | T_ITALIC)) | T_CODE);
					from = i = e + k;
					continue;
				}
			}
			i += k;
			continue;
		}
		if ((c == '*' || c == '_') && i + 1 < n && p[i + 1] == c) {
			const char two[3] = { c, c, 0 };
			int on = style & T_BOLD;
			if (on || (i + 2 < n && p[i + 2] != ' ' && find_in(p, n, i + 3, two) > 0)) { FLUSH(i); style ^= T_BOLD; from = i = i + 2; continue; }
			i += 2;
			continue;
		}
		if (c == '*' || c == '_') {
			int on = style & T_ITALIC, before = i > 0 && word_char((unsigned char)p[i - 1]), after = i + 1 < n && word_char((unsigned char)p[i + 1]);
			const char one[2] = { c, 0 };
			if (on ? !(c == '_' && after) && i > 0 && p[i - 1] != ' ' : !before && i + 1 < n && p[i + 1] != ' ' && find_in(p, n, i + 2, one) > 0) { FLUSH(i); style ^= T_ITALIC; from = i = i + 1; continue; }
			i++;
			continue;
		}
		if (c == '[') {
			int e = find_in(p, n, i + 1, "]("), z = e > 0 ? find_in(p, n, e + 2, ")") : -1;
			if (z > 0) {
				FLUSH(i);
				int same = z - e - 2 == e - i - 1 && !memcmp(p + i + 1, p + e + 2, (size_t)(z - e - 2));
				span(l, p + i + 1, e - i - 1, style | T_LINK);
				if (!same && (!strncmp(p + e + 2, "http", 4))) { span(l, " (", 2, style); span(l, p + e + 2, z - e - 2, style | T_LINK); span(l, ")", 1, style); }
				from = i = z + 1;
				continue;
			}
		}
		i++;
	}
	FLUSH(n);
	#undef FLUSH
}

static int starts(const char *p, int n, const char *s) { int k = (int)strlen(s); return n >= k && !memcmp(p, s, (size_t)k); }
static int is_rule(const char *p, int n)
{
	int k = 0;
	for (int i = 0; i < n; i++) { if (p[i] == ' ') continue; if (p[i] != p[0] || !strchr("-*_", p[i])) return 0; k++; }
	return k >= 3;
}
static int table_cells(const char *p, int n, int *at, int *len, int max)       /* the cells of a row "| a | b |" */
{
	int k = 0, i = 0;
	while (n && (p[n - 1] == ' ' || p[n - 1] == '\r')) n--;
	if (i < n && p[i] == '|') i++;
	if (n > i && p[n - 1] == '|' && (n < 2 || p[n - 2] != '\\')) n--;
	while (i <= n && k < max) {
		int e = i, code = 0;
		while (e < n && (p[e] != '|' || code || (e > i && p[e - 1] == '\\'))) { if (p[e] == '`') code = !code && find_in(p, n, e + 1, "`") > 0; e++; }
		int a = i, b = e;
		while (a < b && p[a] == ' ') a++;
		while (b > a && p[b - 1] == ' ') b--;
		at[k] = a; len[k++] = b - a;
		i = e + 1;
	}
	return k;
}
static int is_table_rule(const char *p, int n)
{
	int dash = 0, bar = 0;
	for (int i = 0; i < n; i++) { if (p[i] == '-') dash = 1; else if (p[i] == '|') bar = 1; else if (!strchr(" :\r", p[i])) return 0; }
	return dash && bar;
}

#define COLS 12
/* A table from p on: how many bytes of it there are. Columns get the room they need; if that is too much, the widest get less. */
static int table(struct lay *l, const char *p, int n, int px, int h, int x0, int x1)
{
	int at[COLS], len[COLS], want[COLS] = { 0 }, cols = 0, gap = 18 * l->s, end = 0, rows = 0;
	struct wtext *t = l->t;
	for (int i = 0; i < n; ) {                                       /* how wide each column wants to be */
		const char *q = memchr(p + i, '\n', (size_t)(n - i));
		int e = q ? (int)(q - p) : n;
		if (!memchr(p + i, '|', (size_t)(e - i))) break;
		if (!is_table_rule(p + i, e - i)) {
			int k = table_cells(p + i, e - i, at, len, COLS);
			if (k > cols) cols = k;
			for (int c = 0; c < k; c++) {
				int keep_n = t->n, first = l->nspan, w = 0;
				inline_marks(l, p + i + at[c], len[c], rows ? 0 : T_BOLD);
				for (int v = first; v < l->nspan; v++) w += width_of(l->f, t->s + l->span[v].off, l->span[v].len, px, l->span[v].style, l->s) + (l->span[v].style & T_CODE ? 6 * l->s : 0);
				l->nspan = first; t->n = keep_n;
				if (w + 2 * l->s > want[c]) want[c] = w + 2 * l->s;
			}
			rows++;
		}
		end = i = e < n ? e + 1 : n;
	}
	int room = x1 - x0 - gap * (cols - 1), sum = 0;
	for (int c = 0; c < cols; c++) sum += want[c];
	for (int least = 48 * l->s; sum > room && sum > least * cols; ) {
		int w = 0, next = 0;
		for (int c = 0; c < cols; c++) if (want[c] > want[w]) w = c;
		for (int c = 0; c < cols; c++) if (want[c] < want[w] && want[c] > next) next = want[c];
		int cut = want[w] - (next > least ? next : least);
		if (cut < l->s) cut = l->s;
		if (cut > sum - room) cut = sum - room;
		want[w] -= cut; sum -= cut;
	}
	for (int i = 0, row = 0; i < end; ) {
		const char *q = memchr(p + i, '\n', (size_t)(n - i));
		int e = q ? (int)(q - p) : n;
		if (!is_table_rule(p + i, e - i)) {
			int k = table_cells(p + i, e - i, at, len, COLS), y = l->y + 5 * l->s, low = y, x = x0;
			for (int c = 0; c < k; c++) {
				int first = l->nspan;
				if (c) put(t, "\t", 1);
				inline_marks(l, p + i + at[c], len[c], row ? 0 : T_BOLD);
				l->y = y;
				flow(l, first, px, h, x, x + want[c], 0, 0);
				if (l->y > low) low = l->y;
				x += want[c] + gap;
			}
			put(t, "\n", 1);
			l->y = low + 5 * l->s;
			if (new_line(l, px, 1, x0, x - gap > x0 ? x - gap : x1, L_RULE, t->n)) end_line(l);
			row++;
		}
		i = e < n ? e + 1 : n;
	}
	return end;
}

static void code_line(struct lay *l, const char *p, int n, int look, int x0, int x1)
{
	int cols = (x1 - x0) / glyph_w(l->s), first = 1;
	if (cols < 8) cols = 8;
	int off = l->t->n;
	for (int i = 0, k = 0; i < n; i = next_char(p, n, i)) {
		if (p[i] == '\t') { int to = 4 - k % 4; put(l->t, "    ", to); k += to; }
		else if ((unsigned char)p[i] >= ' ') { put(l->t, p + i, next_char(p, n, i) - i); k++; }
	}
	int end = l->t->n;
	do {
		int e = off;
		for (int k = 0; k < cols && e < end; k++) e = next_char(l->t->s, end, e);
		if (!new_line(l, 15 * l->s, glyph_h(l->s) + 3 * l->s, x0, x1, L_CODE | (first ? look & L_FIRST : 0) | (e >= end ? look & L_LAST : 0), off)) return;
		if (e > off) add_run(l, off, e - off, T_CODE);
		end_line(l);
		off = e;
		first = 0;
	} while (off < end);
	put(l->t, "\n", 1);
}

static void marks_text(struct lay *l, const char *p, int n, int px)
{
	int h = px * 155 / 100, s = l->s, gap = 9 * s;                   /* between paragraphs */
	int blank = 0, some = 0;
	for (int i = 0; i < n; ) {
		const char *q = memchr(p + i, '\n', (size_t)(n - i));
		int e = q ? (int)(q - p) : n, a = i, in = 0;
		i = e < n ? e + 1 : n;
		while (e > a && (p[e - 1] == ' ' || p[e - 1] == '\r')) e--;
		while (a < e && (p[a] == ' ' || p[a] == '\t')) in += p[a++] == '\t' ? 4 : 1;
		if (a == e) { blank = some; continue; }
		const char *b = p + a;
		int k = e - a, first = l->nspan;
		if (starts(b, k, "```") || starts(b, k, "~~~")) {
			char fence[4] = { b[0], b[0], b[0], 0 };
			if (some) l->y += gap;
			l->y += 8 * s;
			int began = 0;
			while (i < n) {
				q = memchr(p + i, '\n', (size_t)(n - i));
				int le = q ? (int)(q - p) : n, li = i;
				i = le < n ? le + 1 : n;
				int f = li;
				while (f < le && p[f] == ' ') f++;
				if (starts(p + f, le - f, fence)) break;
				for (int c = 0; c < in && li < le && p[li] == ' '; c++) li++;
				const char *nx = i < n ? p + i : NULL;
				while (nx && nx < p + n && *nx == ' ') nx++;
				int last = !nx || nx >= p + n || starts(nx, (int)(p + n - nx), fence);
				code_line(l, p + li, le - li, (began ? 0 : L_FIRST) | (last ? L_LAST : 0), 12 * s, l->w - 12 * s);
				began = 1;
			}
			l->y += 8 * s;
			some = 1; blank = 1;
			continue;
		}
		if (memchr(b, '|', (size_t)k) && i < n) {
			q = memchr(p + i, '\n', (size_t)(n - i));
			if (is_table_rule(p + i, (q ? (int)(q - p) : n) - i)) {
				if (some) l->y += gap / 2;
				i = a + table(l, b, n - a, px, h, 0, l->w);
				some = 1; blank = 1;
				continue;
			}
		}
		if (is_rule(b, k)) {
			l->y += gap;
			if (new_line(l, px, 1, 0, l->w, L_RULE, l->t->n)) end_line(l);
			some = 1; blank = 1;
			continue;
		}
		int level = 0;
		while (level < k && b[level] == '#') level++;
		if (level && level < 7 && level < k && b[level] == ' ') {
			int hp = level == 1 ? px * 130 / 100 : level == 2 ? px * 115 / 100 : px;
			if (some) l->y += gap + 5 * s;
			inline_marks(l, b + level + 1, k - level - 1, T_BOLD);
			flow(l, first, hp, hp * 145 / 100, 0, l->w, 0, 0);
			put(l->t, "\n", 1);
			l->y += 2 * s;
			some = 1; blank = 0;
			continue;
		}
		if (b[0] == '>') {
			int c = 1;
			while (c < k && b[c] == ' ') c++;
			if (some && blank) l->y += gap;
			inline_marks(l, b + c, k - c, T_MUTED);
			flow(l, first, px, h, 14 * s, l->w, L_QUOTE, 0);
			put(l->t, "\n", 1);
			some = 1; blank = 0;
			continue;
		}
		int mark = 0, digits = 0;
		while (digits < k && digits < 4 && b[digits] >= '0' && b[digits] <= '9') digits++;
		if (k > 1 && strchr("-*+", b[0]) && b[1] == ' ') mark = 2;
		else if (digits && digits + 1 < k && (b[digits] == '.' || b[digits] == ')') && b[digits + 1] == ' ') mark = digits + 2;
		int deep = in / 2 > 6 ? 6 : in / 2;
		if (mark) {
			int x = deep * 20 * s, wide = digits ? width_of(l->f, b, digits + 1, px, 0, s) + 8 * s : 18 * s;
			if (some) l->y += blank ? gap : 3 * s;
			while (mark < k && b[mark] == ' ') mark++;
			int y = l->y, off = l->t->n;
			if (digits) {
				span(l, b, digits + 1, T_MUTED);
				flow(l, first, px, h, x, x + wide, 0, 0);
				put(l->t, " ", 1);
			} else {
				put(l->t, "- ", 2);
				struct wt_line *z = new_line(l, px, h, x, x + wide, L_BULLET, off);
				if (z) { z->end = off + 2; z->depth = deep; end_line(l); }
			}
			l->y = y;
			first = l->nspan;
			inline_marks(l, b + mark, k - mark, 0);
			flow(l, first, px, h, x + wide, l->w, 0, 0);
			put(l->t, "\n", 1);
			some = 1; blank = 0;
			continue;
		}
		if (some && blank) l->y += gap;
		inline_marks(l, b, k, 0);
		flow(l, first, px, h, in >= 2 && some && !blank ? (deep * 20 > 18 ? deep * 20 : 18) * s : 0, l->w, 0, 0);
		put(l->t, "\n", 1);
		some = 1; blank = 0;
	}
	if (l->t->n && l->t->s[l->t->n - 1] == '\n') l->t->s[--l->t->n] = 0;
}

void wt_lay(struct wtext *t, struct vk_font *f, const char *text, int marks, int px, int w, int scale)
{
	struct lay l = { .t = t, .f = f, .s = scale, .w = w };
	t->n = t->nrun = t->nline = t->used = 0;
	t->w = w; t->scale = scale;
	put(t, "", 0);
	if (marks == 2) {
		l.y = 8 * scale;
		for (const char *p = text, *e; p; p = e ? e + 1 : NULL) {
			e = strchr(p, '\n');
			code_line(&l, p, e ? (int)(e - p) : (int)strlen(p), (p == text ? L_FIRST : 0) | (e ? 0 : L_LAST), 12 * scale, w - 12 * scale);
		}
		l.y += 8 * scale;
	} else if (marks > 0) marks_text(&l, text, (int)strlen(text), px);
	else {
		span(&l, text, -marks, T_LINK);
		span(&l, text - marks, (int)strlen(text) + marks, 0);
		flow(&l, 0, px, px * 150 / 100, 0, w, 0, 1);
	}
	t->h = l.y;
	free(l.span);
}
void wt_free(struct wtext *t)
{
	free(t->s); free(t->run); free(t->line);
	*t = (struct wtext){ 0 };
}

/* ---- drawing ---- */

int wt_mono(struct vk_canvas *c, int x, int y, const char *s, int n, int scale, uint32_t col, int maxw)
{
	int gw = glyph_w(scale), gh = glyph_h(scale), k = chars(s, n);
	if (maxw > 0 && k > maxw / gw) k = maxw / gw;
	if (k <= 0) return 0;
	if (y >= c->h || y + gh <= 0) return k * gw;
	uint8_t *m = calloc((size_t)(k * gw), (size_t)gh);
	if (!m) return 0;
	for (int i = 0, at = 0; i < k; i++) {
		int e = next_char(s, n, at);
		unsigned char b = (unsigned char)s[at];
		uint32_t cp = b < 0x80 ? b : b >= 0xf0 ? b & 7u : b >= 0xe0 ? b & 15u : b & 31u;
		for (int j = at + 1; j < e; j++) cp = cp << 6 | ((unsigned char)s[j] & 63u);
		at = e;
		if (cp == ' ') continue;
		const uint16_t *g = font_glyph(cp);
		for (int yy = 0; yy < gh; yy++) for (int xx = 0; xx < gw; xx++) {
			uint8_t *o = &m[(size_t)yy * (size_t)(k * gw) + (size_t)(i * gw + xx)];
			if (scale == 1) {                                /* the drawing is for 2: here four of its points are one */
				int on = 0;
				for (int d = 0; d < 4; d++) on += g[yy * 2 + d / 2] >> (15 - xx * 2 - d % 2) & 1;
				*o = (uint8_t)(on * 63);
			} else *o = g[yy * 2 / scale] >> (15 - xx * 2 / scale) & 1 ? 255 : 0;
		}
	}
	vk_mask(c, m, k * gw, gh, x, y, col);
	free(m);
	return k * gw;
}

static int x_in_run(const struct wtext *t, struct vk_font *f, const struct wt_line *k, const struct wt_run *r, int at)
{
	return at <= r->off ? r->x : at >= r->off + r->len ? r->x + r->w : r->x + width_of(f, t->s + r->off, at - r->off, k->px, r->style, t->scale);
}

void wt_draw(const struct wtext *t, struct vk_canvas *c, struct vk_font *f, int x, int y, uint32_t col, int a, int b)
{
	int s = t->scale;
	for (int i = 0; i < t->nline; i++) {
		const struct wt_line *k = &t->line[i];
		int ly = y + k->y;
		if (ly - 12 * s >= c->h || ly + k->h + 12 * s <= 0) continue;
		if (k->look & L_CODE) {                                   /* the block: once, at its first line that is seen */
			if (!(k->look & L_FIRST) && i && t->line[i - 1].look & L_CODE && !(t->line[i - 1].look & L_LAST) && ly - k->h - 12 * s < c->h && ly + 12 * s > 0) goto drawn;
			int first = i, last = i;
			while (first > 0 && !(t->line[first].look & L_FIRST) && t->line[first - 1].look & L_CODE) first--;
			while (last + 1 < t->nline && !(t->line[last].look & L_LAST) && t->line[last + 1].look & L_CODE) last++;
			int y0 = y + t->line[first].y - 8 * s, y1 = y + t->line[last].y + t->line[last].h + 8 * s;
			vk_rrect_border(c, (float)x, (float)y0, (float)t->w, (float)(y1 - y0), (float)(9 * s), 1, VK_RGB(LOOK_FIELD), VK_RGB(LOOK_LINE));
		}
drawn:
		if (k->look & L_RULE) { vk_rrect(c, (float)(x + k->x0), (float)ly, (float)(k->x1 - k->x0), 1, 0, VK_RGB(LOOK_LINE)); continue; }
		if (k->look & L_QUOTE) vk_rrect(c, (float)x, (float)ly, (float)(3 * s), (float)k->h, 0, VK_RGB(LOOK_BORDER));
		if (k->look & L_BULLET) {
			float r = 2.4f * (float)s, cx = (float)(x + k->x0 + 6 * s), cy = (float)ly + (float)k->h / 2;
			if (k->depth % 2) vk_rrect(c, cx - r, cy - r / 3, 2 * r, r * 2 / 3, 0, VK_RGB(LOOK_MUTED));
			else vk_circle(c, cx, cy, r, VK_RGB(LOOK_MUTED));
			continue;
		}
		for (int j = k->run; j < k->run + k->nruns; j++) {
			const struct wt_run *r = &t->run[j];
			uint32_t rc = r->style & T_LINK ? VK_RGB(LOOK_LIGHT) : r->style & T_MUTED ? VK_RGB(LOOK_MUTED) : col;
			int mono_y = ly + (k->h - glyph_h(s)) / 2;
			if (r->style & T_CODE && !(k->look & L_CODE))
				vk_rrect(c, (float)(x + r->x - 3 * s), (float)(mono_y - s), (float)(r->w + 6 * s), (float)(glyph_h(s) + 2 * s), (float)(4 * s), VK_RGB(LOOK_TILE));
			if (a < b && a < r->off + r->len && b > r->off) {
				int x0 = x_in_run(t, f, k, r, a), x1 = x_in_run(t, f, k, r, b);
				vk_rrect(c, (float)(x + x0), (float)ly, (float)(x1 - x0), (float)k->h, 0, VK_RGBA(0x5b82b0, 130));
			}
			if (r->style & T_CODE) { wt_mono(c, x + r->x, mono_y, t->s + r->off, r->len, s, rc, 0); continue; }
			char buf[512], *z = buf;
			if (r->len >= (int)sizeof buf && !(z = malloc((size_t)r->len + 1))) continue;
			memcpy(z, t->s + r->off, (size_t)r->len);
			z[r->len] = 0;
			vk_text_at(c, f, (r->style & T_BOLD ? VK_SEMIBOLD : VK_REGULAR) | (r->style & T_ITALIC ? VK_ITALIC : 0), k->px, x + r->x, ly + k->base, z, rc, 0, 0, c->w, c->h);
			if (z != buf) free(z);
		}
	}
}

int wt_at(const struct wtext *t, struct vk_font *f, int x, int y)
{
	const struct wt_line *best = NULL;
	int far = 0;
	for (int i = 0; i < t->nline; i++) {
		const struct wt_line *k = &t->line[i];
		if (k->look & L_RULE) continue;
		int dy = y < k->y ? k->y - y : y >= k->y + k->h ? y - k->y - k->h + 1 : 0, dx = x < k->x0 ? k->x0 - x : x >= k->x1 ? x - k->x1 + 1 : 0;
		int d = dy * 4096 + dx;
		if (!best || d < far) { best = k; far = d; }
	}
	if (!best) return 0;
	for (int j = best->run; j < best->run + best->nruns; j++) {
		const struct wt_run *r = &t->run[j];
		if (x >= r->x + r->w && j + 1 < best->run + best->nruns) continue;
		int at = 0, was = r->x;
		while (at < r->len) {
			int nx = next_char(t->s + r->off, r->len, at), rx = x_in_run(t, f, best, r, r->off + nx);
			if (x < (was + rx) / 2) break;
			at = nx; was = rx;
		}
		/* (behind the last letter of a line that goes on is the next line's first place: stay before it) */
		if (at == r->len && j + 1 == best->run + best->nruns && best < t->line + t->nline - 1 && best[1].off == r->off + at && at) at = prev_char(t->s + r->off, at);
		return r->off + at;
	}
	return best->off;
}

void wt_where(const struct wtext *t, struct vk_font *f, int at, int *x, int *y, int *h)
{
	const struct wt_line *k = NULL;
	for (int i = 0; i < t->nline && (!k || t->line[i].off <= at); i++) k = &t->line[i];
	*x = *y = *h = 0;
	if (!k) return;
	*x = k->x0; *y = k->y; *h = k->h;
	for (int j = k->run; j < k->run + k->nruns; j++) if (at >= t->run[j].off) *x = x_in_run(t, f, k, &t->run[j], at);
}

void wt_word(const struct wtext *t, int at, int *a, int *b)
{
	int i = at, j = at;
	if (at >= t->n || !word_char((unsigned char)t->s[at])) { *a = at; *b = at < t->n ? next_char(t->s, t->n, at) : at; return; }
	while (i > 0 && (word_char((unsigned char)t->s[i - 1]) || t->s[i - 1] == '_')) i--;
	while (j < t->n && (word_char((unsigned char)t->s[j]) || t->s[j] == '_')) j++;
	*a = i; *b = j;
}

/* ---- the box to write in ---- */

void we_lay(struct wedit *e, struct vk_font *f, int marks, int px, int w, int scale)
{
	if (e->t.nline && e->laid == e->changed && e->marks == marks && e->px == px && e->t.w == w && e->t.scale == scale) return;
	wt_lay(&e->t, f, e->s ? e->s : "", marks, px, w, scale);
	e->laid = e->changed; e->marks = marks; e->px = px;
}
/* Several keys may come before the next picture: what they ask about is the text as it is now, not the one that was drawn. */
static void fresh(struct wedit *e, struct vk_font *f) { if (e->px) we_lay(e, f, -e->marks > e->n ? 0 : e->marks, e->px, e->t.w, e->t.scale); }

static void step(struct wedit *e)                               /* what is there now can be brought back */
{
	for (int i = e->undo_at; i < e->nundo; i++) free(e->undo[i].s);
	e->nundo = e->undo_at;
	if (e->nundo == 200) { free(e->undo[0].s); memmove(e->undo, e->undo + 1, 199 * sizeof *e->undo); e->nundo = e->undo_at = 199; }
	struct wundo *v = vk_grow(e->undo, &e->undo_cap, e->nundo + 1, sizeof *v);
	if (!v) return;
	e->undo = v;
	v[e->nundo].s = strdup(e->s ? e->s : "");
	v[e->nundo].at = e->at;
	if (v[e->nundo].s) e->undo_at = ++e->nundo;
}
static void go_to(struct wedit *e, int at, int mark) { e->at = at; if (!mark) e->from = at; e->want_x = -1; e->typing = 0; }
static void cut_out(struct wedit *e, int a, int b)
{
	if (a >= b) return;
	memmove(e->s + a, e->s + b, (size_t)(e->n - b + 1));
	e->n -= b - a;
	e->at = e->from = a;
	e->changed++;
}
static void write_at(struct wedit *e, const char *s, int n)
{
	int a = e->at < e->from ? e->at : e->from, b = e->at < e->from ? e->from : e->at;
	cut_out(e, a, b);
	char *v = vk_grow(e->s, &e->cap, e->n + n + 1, 1);
	if (!v) return;
	if (!e->s) v[0] = 0;
	e->s = v;
	memmove(v + a + n, v + a, (size_t)(e->n - a + 1));
	memcpy(v + a, s, (size_t)n);
	e->n += n;
	e->at = e->from = a + n;
	e->want_x = -1;
	e->changed++;
}
void we_put(struct wedit *e, const char *s)
{
	char *t = malloc(strlen(s) * 4 + 1);
	int n = 0;
	if (!t) return;
	for (; *s; s++) {
		if (*s == '\t') { memcpy(t + n, "    ", 4); n += 4; }
		else if (*s == '\n' || ((unsigned char)*s >= ' ' && *s != 127)) t[n++] = *s;
	}
	step(e);
	write_at(e, t, n);
	e->typing = 0;
	free(t);
}
void we_set(struct wedit *e, const char *s)
{
	step(e);
	e->from = 0; e->at = e->n;
	write_at(e, s, (int)strlen(s));
	e->typing = 0;
}
void we_free(struct wedit *e)
{
	for (int i = 0; i < e->nundo; i++) free(e->undo[i].s);
	free(e->undo); free(e->s);
	wt_free(&e->t);
	*e = (struct wedit){ 0 };
}
static void bring_back(struct wedit *e, int i)
{
	free(e->s);
	e->s = strdup(e->undo[i].s);
	e->n = e->s ? (int)strlen(e->s) : 0;
	e->cap = e->s ? e->n + 1 : 0;
	e->at = e->from = e->undo[i].at > e->n ? e->n : e->undo[i].at;
	e->changed++;
	e->typing = 0; e->want_x = -1;
}
static int word_left(const struct wedit *e, int i)
{
	while (i > 0 && !word_char((unsigned char)e->s[i - 1])) i--;
	while (i > 0 && word_char((unsigned char)e->s[i - 1])) i--;
	return i;
}
static int word_right(const struct wedit *e, int i)
{
	while (i < e->n && word_char((unsigned char)e->s[i])) i++;
	while (i < e->n && !word_char((unsigned char)e->s[i])) i++;
	return i;
}

int we_key(struct wedit *e, struct vk_font *f, unsigned code, uint32_t ch, int mods, char **copied)
{
	int shift = mods & VW_SHIFT, ctrl = mods & VW_CTRL, a = e->at < e->from ? e->at : e->from, b = e->at < e->from ? e->from : e->at;
	int x, y, h;
	*copied = NULL;
	e->touched = vwin_now_ms();
	switch (code) {
	case KEY_LEFT:
		go_to(e, !shift && a < b ? a : ctrl ? word_left(e, e->at) : e->at ? prev_char(e->s, e->at) : 0, shift);
		return 1;
	case KEY_RIGHT:
		go_to(e, !shift && a < b ? b : ctrl ? word_right(e, e->at) : e->at < e->n ? next_char(e->s, e->n, e->at) : e->n, shift);
		return 1;
	case KEY_UP: case KEY_DOWN:
		fresh(e, f);
		wt_where(&e->t, f, e->at, &x, &y, &h);
		if (e->want_x < 0) e->want_x = x;
		x = e->want_x;
		if (code == KEY_UP) go_to(e, y > 0 ? wt_at(&e->t, f, x, y - 1) : 0, shift);
		else go_to(e, y + h < e->t.h ? wt_at(&e->t, f, x, y + h) : e->n, shift);
		e->want_x = x;
		return 1;
	case KEY_HOME: case KEY_END: {
		const struct wt_line *k = NULL;
		if (ctrl) { go_to(e, code == KEY_HOME ? 0 : e->n, shift); return 1; }
		fresh(e, f);
		for (int i = 0; i < e->t.nline && (!k || e->t.line[i].off <= e->at); i++) k = &e->t.line[i];
		if (!k) return 1;
		int end = k->end > e->n ? e->n : k->end;
		if (k < e->t.line + e->t.nline - 1 && k[1].off == end && end > k->off) end = prev_char(e->s, end);
		go_to(e, code == KEY_HOME ? k->off : end, shift);
		return 1;
	}
	case KEY_BACKSPACE: case KEY_DELETE:
		if (a == b) {
			if (code == KEY_BACKSPACE) a = ctrl ? word_left(e, a) : a ? prev_char(e->s, a) : 0;
			else b = ctrl ? word_right(e, b) : b < e->n ? next_char(e->s, e->n, b) : b;
		}
		if (a < b) { if (e->typing != 2) step(e); cut_out(e, a, b); e->typing = 2; e->want_x = -1; }
		return 1;
	}
	if (ctrl && !(mods & VW_ALT)) switch (code) {
	case KEY_A: e->from = 0; e->at = e->n; return 1;
	case KEY_C: case KEY_X:
		if (a == b) return 0;
		if ((*copied = malloc((size_t)(b - a) + 1))) { memcpy(*copied, e->s + a, (size_t)(b - a)); (*copied)[b - a] = 0; }
		if (code == KEY_X) { step(e); cut_out(e, a, b); e->typing = 0; }
		return 1;
	case KEY_Z:
		if (!shift) {
			if (!e->undo_at) return 1;
			if (e->undo_at == e->nundo) { step(e); e->undo_at--; }
			bring_back(e, --e->undo_at);
			return 1;
		}
		/* fall through */
	case KEY_Y:
		if (e->undo_at + 1 < e->nundo) bring_back(e, ++e->undo_at);
		return 1;
	default: return 0;
	}
	if (code == KEY_ENTER || code == KEY_KPENTER) ch = '\n';
	if (ch != '\n' && (ch < ' ' || ch == 127)) return 0;
	char t[8];
	int n = vk_utf8(ch, t, sizeof t);
	if (e->typing != 1 || a < b || ch == ' ' || ch == '\n') step(e);
	write_at(e, t, n);
	e->typing = 1;
	return 1;
}
