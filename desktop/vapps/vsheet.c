/* vsheet: see vsheet.h. */
#define _GNU_SOURCE
#include "vsheet.h"
#include "vsformula.h"
#include "vzip.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const uint32_t vs_palette[VS_NCOLOURS] = { 0x1b1d22, 0x6b7280, 0xc0392b, 0xd97706, 0x2e7d32, 0x1d4ed8, 0x7e22ce, 0xbe185d };
const uint32_t vs_fills[VS_NCOLOURS] = { 0xf3f4f6, 0xfde2e1, 0xfef3c7, 0xdcfce7, 0xdbeafe, 0xede9fe, 0xfce7f3, 0xe5e7eb };

/* ---- storage --------------------------------------------------------------------------------------------------------------- */

static unsigned hkey(int r, int c) { return (unsigned)r * 2654435761u ^ (unsigned)c * 40503u; }

static void index_cell(int *hash, int cap, const struct vs_cell *cl, int i)
{
	unsigned k = hkey(cl->r, cl->c) & (unsigned)(cap - 1);
	while (hash[k] >= 0) k = (k + 1) & (unsigned)(cap - 1);
	hash[k] = i;
}

static int rehash(struct vsheet *s, int total)
{
	int hc = 64;
	while (hc < total * 2 + 16) hc *= 2;
	int *h = malloc(sizeof *h * (size_t)hc);
	if (!h) return -1;
	for (int i = 0; i < hc; i++) h[i] = -1;
	for (int i = 0; i < s->n; i++) index_cell(h, hc, s->cells[i], i);
	free(s->hash);
	s->hash = h;
	s->hcap = hc;
	return 0;
}

struct vsheet *vs_new(void)
{
	struct vsheet *s = calloc(1, sizeof *s);
	if (!s) return NULL;
	for (int c = 0; c < VS_COLS; c++) s->colw[c] = VS_COLW;
	rehash(s, 0);
	if (!s->hash) { free(s); return NULL; }
	return s;
}

static void cell_free(struct vs_cell *cl) { if (cl) { free(cl->src); free(cl->str); free(cl); } }

void vs_clear(struct vsheet *s)
{
	for (int i = 0; i < s->n; i++) cell_free(s->cells[i]);
	s->n = 0;
	for (int c = 0; c < VS_COLS; c++) { s->colw[c] = VS_COLW; free(s->filter[c]); s->filter[c] = NULL; }
	s->nfilters = 0;
	s->ncharts = 0;
	if (s->hcap > 64 && !rehash(s, 0)) return;
	for (int i = 0; i < s->hcap; i++) s->hash[i] = -1;
}

void vs_free(struct vsheet *s)
{
	if (!s) return;
	vs_clear(s);
	free(s->cells);
	free(s->hash);
	free(s);
}

struct vs_cell *vs_get(const struct vsheet *s, int r, int c)
{
	if (!s->hash) return NULL;
	unsigned k = hkey(r, c) & (unsigned)(s->hcap - 1);
	while (s->hash[k] >= 0) {
		struct vs_cell *cl = s->cells[s->hash[k]];
		if (cl->r == r && cl->c == c) return cl;
		k = (k + 1) & (unsigned)(s->hcap - 1);
	}
	return NULL;
}

static int reserve_cells(struct vsheet *s, int total)
{
	if (total > s->cap) {
		int nc = s->cap ? s->cap * 2 : 256;
		if (nc < total) nc = total;
		struct vs_cell **nv = realloc(s->cells, sizeof *nv * (size_t)nc);
		if (!nv) return -1;
		s->cells = nv;
		s->cap = nc;
	}
	return total * 2 + 16 > s->hcap ? rehash(s, total) : 0;
}

static void insert_cell(struct vsheet *s, struct vs_cell *cl)
{
	index_cell(s->hash, s->hcap, cl, s->n);
	s->cells[s->n++] = cl;
}

struct vs_cell *vs_cell(struct vsheet *s, int r, int c)
{
	if (r < 0 || c < 0 || r >= VS_ROWS || c >= VS_COLS) return NULL;
	struct vs_cell *cl = vs_get(s, r, c);
	if (cl) return cl;
	if (reserve_cells(s, s->n + 1)) return NULL;
	cl = calloc(1, sizeof *cl);
	if (!cl) return NULL;
	cl->r = r;
	cl->c = c;
	insert_cell(s, cl);
	return cl;
}

void vs_used(const struct vsheet *s, int *rows, int *cols)
{
	int R = 0, C = 0;
	for (int i = 0; i < s->n; i++) {
		const struct vs_cell *cl = s->cells[i];
		if (!cl->src || !cl->src[0]) continue;
		if (cl->r + 1 > R) R = cl->r + 1;
		if (cl->c + 1 > C) C = cl->c + 1;
	}
	*rows = R;
	*cols = C;
}

/* ---- names of cells ---------------------------------------------------------------------------------------------------------- */

void vs_colname(int c, char *out)
{
	if (c < 26) { out[0] = (char)('A' + c); out[1] = 0; return; }
	out[0] = (char)('A' + c / 26 - 1);
	out[1] = (char)('A' + c % 26);
	out[2] = 0;
}

void vs_refname(int r, int c, char *out)
{
	vs_colname(c, out);
	sprintf(out + strlen(out), "%d", r + 1);
}

/* $?LETTERS$?DIGITS. Fills absolute flags when wanted. Returns the length, 0 if there is no reference here. */
static int parse_ref2(const char *p, int *r, int *c, int *ac, int *ar)
{
	const char *q = p;
	int absc = 0, absr = 0;
	if (*q == '$') { absc = 1; q++; }
	int nl = 0, col = 0;
	while (isalpha((unsigned char)q[nl]) && nl < 3) { col = col * 26 + (toupper((unsigned char)q[nl]) - 'A' + 1); nl++; }
	if (nl == 0 || nl > 2 || isalpha((unsigned char)q[nl])) return 0;
	q += nl;
	if (*q == '$') { absr = 1; q++; }
	if (!isdigit((unsigned char)*q)) return 0;
	long row = 0;
	int nd = 0;
	while (isdigit((unsigned char)q[nd]) && nd < 7) { row = row * 10 + (q[nd] - '0'); nd++; }
	if (isdigit((unsigned char)q[nd]) || isalpha((unsigned char)q[nd]) || q[nd] == '_' || q[nd] == '(') return 0;
	q += nd;
	*r = (int)row - 1;
	*c = col - 1;
	if (ac) *ac = absc;
	if (ar) *ar = absr;
	return (int)(q - p);
}

int vs_parse_range(const char *p, struct vs_range *range)
{
	int r, c, rr, cc, n;
	while (isspace((unsigned char)*p)) p++;
	if (!(n = parse_ref2(p, &r, &c, NULL, NULL))) return 0;
	p += n;
	while (isspace((unsigned char)*p)) p++;
	rr = r; cc = c;
	if (*p == ':') {
		p++;
		while (isspace((unsigned char)*p)) p++;
		if (!(n = parse_ref2(p, &rr, &cc, NULL, NULL))) return 0;
		p += n;
		while (isspace((unsigned char)*p)) p++;
	}
	if (*p || r < 0 || rr < 0 || r >= VS_ROWS || rr >= VS_ROWS || c < 0 || cc < 0 || c >= VS_COLS || cc >= VS_COLS)
		return 0;
	*range = (struct vs_range){ r < rr ? r : rr, c < cc ? c : cc, r > rr ? r : rr, c > cc ? c : cc };
	return 1;
}

static int number_at(const struct vsheet *s, int r, int c)
{
	const struct vs_cell *cl = vs_get(s, r, c);
	return cl && cl->kind == VC_NUM && !cl->isbool;
}

int vs_sum_range(const struct vsheet *s, int r, int c, struct vs_range *range)
{
	int top = r, left = c;
	while (top > 0 && number_at(s, top - 1, c)) top--;
	if (top < r) { *range = (struct vs_range){ top, c, r - 1, c }; return 1; }
	while (left > 0 && number_at(s, r, left - 1)) left--;
	if (left < c) { *range = (struct vs_range){ r, left, r, c - 1 }; return 1; }
	return 0;
}

/* ---- what was typed ------------------------------------------------------------------------------------------------------------ */

/* A number as people type it: "12", "-3.5", "1,234", "12%", "£4.20". *pct / *pounds say which (for the cell's format). */
static int parse_literal(const char *t, double *v, int *pct, int *pounds, int *dec)
{
	char b[128];
	int n = 0, neg = 0;
	*pct = *pounds = 0;
	*dec = -1;
	while (isspace((unsigned char)*t)) t++;
	if (*t == '-') { neg = 1; t++; }
	if ((unsigned char)t[0] == 0xc2 && (unsigned char)t[1] == 0xa3) { *pounds = 1; t += 2; }
	if (*t == '-' && !neg) { neg = 1; t++; }
	int digits = 0, seen_dot = 0;
	for (; *t && n < 100; t++) {
		if (isdigit((unsigned char)*t)) { b[n++] = *t; digits++; if (seen_dot) (*dec)++; }
		else if (*t == '.' && !seen_dot) { b[n++] = '.'; seen_dot = 1; *dec = 0; }
		else if (*t == ',' && digits && !seen_dot) continue;
		else break;
	}
	b[n] = 0;
	if (!digits) return 0;
	if (*t == '%') { *pct = 1; t++; }
	while (isspace((unsigned char)*t)) t++;
	if (*t) return 0;
	*v = strtod(b, NULL) * (neg ? -1 : 1) / (*pct ? 100.0 : 1.0);
	return 1;
}

int vs_set_src(struct vsheet *s, int r, int c, const char *src)
{
	struct vs_cell *cl = src && src[0] ? vs_cell(s, r, c) : vs_get(s, r, c);
	if (!cl) return src && src[0] ? -1 : 0;
	char *d = NULL;
	if (src && src[0]) {
		size_t l = strlen(src);
		if (l > VS_MAX_SRC) l = VS_MAX_SRC;
		d = malloc(l + 1);
		if (!d) return -1;
		memcpy(d, src, l);
		d[l] = 0;
		for (char *q = d; *q; q++) if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';
		double v;
		int pct, pounds, dec;
		if (d[0] != '=' && parse_literal(d, &v, &pct, &pounds, &dec) && cl->f.num == VN_GENERAL) {
			if (pct) { cl->f.num = VN_PERCENT; cl->f.dec = (uint8_t)(dec > 2 ? dec - 2 : 0); }
			else if (pounds) { cl->f.num = VN_POUNDS; cl->f.dec = 2; }
		}
	}
	free(cl->src);
	cl->src = d;
	vs_src_changed(cl);
	return 0;
}

/* ---- working formulas out ---------------------------------------------------------------------------------------------------------- */

void vs_val_error(struct val *v, const char *e) { v->t = VC_ERR; v->isbool = 0; snprintf(v->s, sizeof v->s, "%s", e); }
void vs_val_number(struct val *v, double n) { v->t = VC_NUM; v->isbool = 0; v->n = n; if (!isfinite(n)) vs_val_error(v, "#NUM!"); }

struct ev { struct vsheet *s; const char *p; const char *err; int row, col, nest; };

static void eval_cell(struct vsheet *s, struct vs_cell *cl);

static void cell_val(struct ev *e, int r, int c, struct val *v)
{
	v->t = VC_EMPTY; v->isbool = 0; v->n = 0; v->s[0] = 0;          /* (not the whole of its text: a sum reads thousands of these) */
	if (r < 0 || c < 0 || r >= VS_ROWS || c >= VS_COLS) { vs_val_error(v, "#REF!"); return; }
	struct vs_cell *cl = vs_get(e->s, r, c);
	if (!cl || !cl->src || !cl->src[0]) return;
	if (cl->busy) { vs_val_error(v, "#CYCLE!"); return; }
	eval_cell(e->s, cl);
	v->t = cl->kind;
	v->isbool = cl->isbool;
	v->n = cl->num;
	if (cl->str) {
		size_t l = strnlen(cl->str, sizeof v->s - 1);
		memcpy(v->s, cl->str, l);
		v->s[l] = 0;
	}
}

static void skip(struct ev *e) { while (*e->p == ' ') e->p++; }

/* A value as a number: empty 0, text that reads as a number, else #VALUE!. 0 or -1 (v is then the error). */
int vs_val_to_num(struct val *v, double *n)
{
	if (v->t == VC_ERR) return -1;
	if (v->t == VC_EMPTY) { *n = 0; return 0; }
	if (v->t == VC_NUM) { *n = v->n; return 0; }
	int a, b, d;
	if (parse_literal(v->s, n, &a, &b, &d)) return 0;
	vs_val_error(v, "#VALUE!");
	return -1;
}

void vs_val_to_text(const struct val *v, char *o, size_t n)
{
	if (v->t == VC_EMPTY) o[0] = 0;
	else if (v->t == VC_NUM) {
		if (v->isbool) snprintf(o, n, "%s", v->n != 0 ? "TRUE" : "FALSE");
		else snprintf(o, n, "%.15g", v->n);
	} else snprintf(o, n, "%s", v->s);
}

static void expr(struct ev *e, struct val *v);

static int is_ident(char ch) { return isalpha((unsigned char)ch) || ch == '_'; }

static const char *after_space(const char *p)
{
	while (*p == ' ') p++;
	return p;
}

static int ident_char(char c)
{
	return c == '.' || is_ident(c) || isdigit((unsigned char)c);
}

static int arg_reference(struct ev *e, struct vs_arg *arg)
{
	int r0, c0, r1, c1;
	int length = parse_ref2(e->p, &r0, &c0, NULL, NULL);
	if (!length) return 0;
	const char *end = after_space(e->p + length);
	int ref = VS_CELL_REF;
	r1 = r0; c1 = c0;
	if (*end == ':') {
		const char *next = after_space(end + 1);
		length = parse_ref2(next, &r1, &c1, NULL, NULL);
		if (!length) return 0;
		end = after_space(next + length);
		ref = VS_RANGE_REF;
	}
	if (*end != ',' && *end != ';' && *end != ')') return 0;
	e->p = end;
	arg->ref = ref;
	arg->range = (struct vs_range) {
		.r0 = r0 < r1 ? r0 : r1, .c0 = c0 < c1 ? c0 : c1,
		.r1 = r0 > r1 ? r0 : r1, .c1 = c0 > c1 ? c0 : c1,
	};
	return 1;
}

static void read_argument(void *context, int r, int c, struct val *out)
{
	cell_val(context, r, c, out);
}

static int arg_separator(char c) { return c == ',' || c == ';'; }

static void func(struct ev *e, const char *name, struct val *v)
{
	enum { MAX_ARGS = 255, INLINE_ARGS = 4 };
	struct vs_arg local[INLINE_ARGS], *args = local;
	int count = 0, capacity = INLINE_ARGS;
	skip(e);
	if (*e->p != ')') {
		for (;;) {
			if (count == MAX_ARGS) { e->err = "#VALUE!"; break; }
			if (count == capacity) {
				int next = capacity * 2 > MAX_ARGS ? MAX_ARGS : capacity * 2;
				struct vs_arg *p = malloc((size_t)next * sizeof *p);
				if (!p) { e->err = "#NUM!"; break; }
				memcpy(p, args, (size_t)count * sizeof *args);
				if (args != local) free(args);
				args = p;
				capacity = next;
			}
			struct vs_arg *arg = &args[count++];
			memset(arg, 0, sizeof *arg);
			if (*e->p != ')' && !arg_separator(*e->p) && !arg_reference(e, arg))
				expr(e, &arg->value);
			skip(e);
			if (e->err || *e->p == ')') break;
			if (!arg_separator(*e->p)) { e->err = "#ERROR!"; break; }
			e->p++;
			skip(e);
		}
	}
	if (!e->err) {
		e->p++;
		const struct vs_formula_env env = { e, read_argument, e->row, e->col };
		vs_function_eval(vs_function_find(name), &env, args, count, v);
	}
	if (args != local) free(args);
}

static void primary(struct ev *e, struct val *v)
{
	memset(v, 0, sizeof *v);
	skip(e);
	const char *p = e->p;
	if (*p == '(') {
		if (e->nest >= 64) { e->err = "#NUM!"; return; }
		e->nest++;
		e->p++;
		expr(e, v);
		e->nest--;
		skip(e);
		if (*e->p != ')') { e->err = "#ERROR!"; return; }
		e->p++;
		return;
	}
	if (*p == '"') {
		size_t n = 0;
		p++;
		while (*p && !(*p == '"' && p[1] != '"')) {
			if (*p == '"') p++;                          /* "" inside the text is one " */
			if (n < sizeof v->s - 1) v->s[n++] = *p;
			p++;
		}
		if (*p != '"') { e->err = "#ERROR!"; return; }
		v->s[n] = 0;
		v->t = VC_TEXT;
		e->p = p + 1;
		return;
	}
	if (isdigit((unsigned char)*p) || *p == '.') {
		char *end;
		double n = strtod(p, &end);
		if (end == p) { e->err = "#ERROR!"; return; }
		e->p = end;
		vs_val_number(v, n);
		return;
	}
	int r, c, l = parse_ref2(p, &r, &c, NULL, NULL);
	if (l && *after_space(p + l) != '(') {
		e->p += l;
		if (*e->p == ':') { e->err = NULL; vs_val_error(v, "#VALUE!"); int r2, c2, l2 = parse_ref2(e->p + 1, &r2, &c2, NULL, NULL); if (l2) e->p += 1 + l2; return; }
		cell_val(e, r, c, v);
		return;
	}
	if (*p == '#') {
		static const char *const errors[] = { "#REF!", "#N/A", "#VALUE!", "#NUM!", "#DIV/0!", "#NAME?", "#NULL!", "#CYCLE!" };
		for (size_t i = 0; i < sizeof errors / sizeof errors[0]; i++) {
			size_t length = strlen(errors[i]);
			if (!strncasecmp(p, errors[i], length)) {
				e->p += length;
				vs_val_error(v, errors[i]);
				return;
			}
		}
	}
	if (is_ident(*p)) {
		char name[32];
		int n = 0;
		while (n < 31 && ident_char(p[n])) { name[n] = p[n]; n++; }
		name[n] = 0;
		e->p = p + n;
		skip(e);
		if (*e->p == '(') {
			if (e->nest >= 64) { e->err = "#NUM!"; return; }
			e->nest++;
			e->p++;
			func(e, name, v);
			e->nest--;
			return;
		}
		if (!strcasecmp(name, "TRUE") || !strcasecmp(name, "FALSE")) { vs_val_number(v, !strcasecmp(name, "TRUE")); v->isbool = 1; return; }
		vs_val_error(v, "#NAME?");
		return;
	}
	e->err = "#ERROR!";
}

static void postfix(struct ev *e, struct val *v)
{
	primary(e, v);
	skip(e);
	while (!e->err && *e->p == '%') {
		e->p++;
		double n;
		if (v->t != VC_ERR && !vs_val_to_num(v, &n)) vs_val_number(v, n / 100);
		skip(e);
	}
}

static void unary(struct ev *e, struct val *v)
{
	skip(e);
	if (*e->p == '-' || *e->p == '+') {
		int neg = *e->p == '-';
		e->p++;
		unary(e, v);
		double n;
		if (!e->err && v->t != VC_ERR && !vs_val_to_num(v, &n)) vs_val_number(v, neg ? -n : n);
		return;
	}
	postfix(e, v);
}

static void binop(struct val *a, struct val *b, char op)
{
	if (a->t == VC_ERR) return;
	if (b->t == VC_ERR) { *a = *b; return; }
	double x, y;
	if (vs_val_to_num(a, &x)) return;
	if (vs_val_to_num(b, &y)) { *a = *b; return; }
	switch (op) {
	case '+': vs_val_number(a, x + y); break;
	case '-': vs_val_number(a, x - y); break;
	case '*': vs_val_number(a, x * y); break;
	case '/': if (y == 0) vs_val_error(a, "#DIV/0!"); else vs_val_number(a, x / y); break;
	case '^': if (x == 0 && y < 0) vs_val_error(a, "#DIV/0!"); else vs_val_number(a, pow(x, y)); break;
	}
}

static void power(struct ev *e, struct val *v)
{
	unary(e, v);
	for (;;) {
		skip(e);
		if (e->err || *e->p != '^') return;
		e->p++;
		struct val b;
		unary(e, &b);
		if (e->err) return;
		binop(v, &b, '^');
	}
}

static void mul(struct ev *e, struct val *v)
{
	power(e, v);
	for (;;) {
		skip(e);
		char op = *e->p;
		if (e->err || (op != '*' && op != '/')) return;
		e->p++;
		struct val b;
		power(e, &b);
		if (e->err) return;
		binop(v, &b, op);
	}
}

static void add(struct ev *e, struct val *v)
{
	mul(e, v);
	for (;;) {
		skip(e);
		char op = *e->p;
		if (e->err || (op != '+' && op != '-')) return;
		e->p++;
		struct val b;
		mul(e, &b);
		if (e->err) return;
		binop(v, &b, op);
	}
}

static void concat(struct ev *e, struct val *v)
{
	add(e, v);
	for (;;) {
		skip(e);
		if (e->err || *e->p != '&') return;
		e->p++;
		struct val b;
		add(e, &b);
		if (e->err) return;
		if (v->t == VC_ERR) continue;
		if (b.t == VC_ERR) { *v = b; continue; }
		char x[256], y[256];
		vs_val_to_text(v, x, sizeof x);
		vs_val_to_text(&b, y, sizeof y);
		v->t = VC_TEXT;
		v->isbool = 0;
		size_t used = strlen(x);
		if (used >= sizeof v->s) used = sizeof v->s - 1;
		memcpy(v->s, x, used);
		size_t extra = strnlen(y, sizeof v->s - used - 1);
		memcpy(v->s + used, y, extra);
		v->s[used + extra] = 0;
	}
}

static void expr(struct ev *e, struct val *v)
{
	concat(e, v);
	for (;;) {
		skip(e);
		const char *p = e->p;
		int op = 0, l = 1;
		if (p[0] == '<' && p[1] == '>') { op = 'n'; l = 2; }
		else if (p[0] == '<' && p[1] == '=') { op = 'l'; l = 2; }
		else if (p[0] == '>' && p[1] == '=') { op = 'g'; l = 2; }
		else if (p[0] == '<') op = '<';
		else if (p[0] == '>') op = '>';
		else if (p[0] == '=') op = '=';
		if (e->err || !op) return;
		e->p += l;
		struct val b;
		concat(e, &b);
		if (e->err) return;
		if (v->t == VC_ERR) continue;
		if (b.t == VC_ERR) { *v = b; continue; }
		int cmp;
		int an = v->t == VC_NUM || v->t == VC_EMPTY, bn = b.t == VC_NUM || b.t == VC_EMPTY;
		if (an && bn) { double x = v->t == VC_EMPTY ? 0 : v->n, y = b.t == VC_EMPTY ? 0 : b.n; cmp = x < y ? -1 : x > y; }
		else if (!an && !bn) cmp = strcasecmp(v->s, b.s);
		else cmp = an ? -1 : 1;                            /* numbers come before text */
		int r = op == '=' ? cmp == 0 : op == 'n' ? cmp != 0 : op == '<' ? cmp < 0 : op == '>' ? cmp > 0 : op == 'l' ? cmp <= 0 : cmp >= 0;
		vs_val_number(v, r);
		v->isbool = 1;
	}
}

static void set_result(struct vs_cell *cl, const struct val *v)
{
	free(cl->str);
	cl->str = NULL;
	cl->kind = v->t;
	cl->isbool = v->isbool;
	cl->num = v->n;
	if (v->t == VC_TEXT || v->t == VC_ERR) cl->str = strdup(v->s);
}

static void eval_cell(struct vsheet *s, struct vs_cell *cl)
{
	if (cl->gen == s->gen) return;
	if (cl->fixed) { cl->gen = s->gen; return; }
	cl->busy = 1;
	struct val v;
	memset(&v, 0, sizeof v);
	const char *src = cl->src ? cl->src : "";
	if (src[0] == '=') {
		struct ev e = { .s = s, .p = src + 1, .row = cl->r, .col = cl->c };
		expr(&e, &v);
		skip(&e);
		if (!e.err && *e.p) e.err = "#ERROR!";
		if (e.err) vs_val_error(&v, e.err);
		if (v.t == VC_EMPTY) vs_val_number(&v, 0);                    /* =A1 of an empty cell shows 0, as in Excel */
	} else if (src[0]) {
		double n;
		int a, b, d;
		if (parse_literal(src, &n, &a, &b, &d)) vs_val_number(&v, n);
		else if (!strcasecmp(src, "TRUE") || !strcasecmp(src, "FALSE")) { vs_val_number(&v, !strcasecmp(src, "TRUE")); v.isbool = 1; }
		else { v.t = VC_TEXT; snprintf(v.s, sizeof v.s, "%s", src); }
	}
	set_result(cl, &v);
	cl->fixed = src[0] != '=' && !(v.t == VC_TEXT && !cl->str);      /* (no memory for its text: tried again) */
	cl->busy = 0;
	cl->gen = s->gen;
}

void vs_recalc(struct vsheet *s)
{
	s->gen++;
	if (!s->gen) s->gen = 1;
	for (int i = 0; i < s->n; i++) eval_cell(s, s->cells[i]);
}

/* ---- showing values --------------------------------------------------------------------------------------------------------------- */

/* 1234567.5 -> "1,234,567.50" (dec 2) */
static void grouped(double v, int dec, char *out, size_t n)
{
	char t[64];
	snprintf(t, sizeof t, "%.*f", dec, fabs(v));
	char *dot = strchr(t, '.');
	int il = dot ? (int)(dot - t) : (int)strlen(t), o = 0;
	char b[96];
	for (int i = 0; i < il; i++) {
		if (i && (il - i) % 3 == 0) b[o++] = ',';
		b[o++] = t[i];
	}
	b[o] = 0;
	snprintf(out, n, "%s%s", b, dot ? dot : "");
}

void vs_display(const struct vs_cell *cl, char *out, size_t n)
{
	out[0] = 0;
	if (!cl || !cl->src || !cl->src[0]) return;
	if (cl->kind == VC_TEXT || cl->kind == VC_ERR) { snprintf(out, n, "%s", cl->str ? cl->str : ""); return; }
	if (cl->kind != VC_NUM) return;
	if (cl->isbool) { snprintf(out, n, "%s", cl->num != 0 ? "TRUE" : "FALSE"); return; }
	double v = cl->num;
	int dec = cl->f.dec > 8 ? 8 : cl->f.dec;
	char g[96];
	switch (cl->f.num) {
	case VN_NUMBER: grouped(v, dec, g, sizeof g); snprintf(out, n, "%s%s", v < 0 && strspn(g, "0.,") != strlen(g) ? "-" : "", g); return;
	case VN_PERCENT: snprintf(out, n, "%.*f%%", dec, v * 100); return;
	case VN_POUNDS: grouped(v, dec, g, sizeof g); snprintf(out, n, "%s\xc2\xa3%s", v < 0 && strspn(g, "0.,") != strlen(g) ? "-" : "", g); return;
	}
	if (v == floor(v) && fabs(v) < 1e15) snprintf(out, n, "%.0f", v);
	else {
		snprintf(out, n, "%.10g", v);
		if (strchr(out, '.') && !strchr(out, 'e')) {           /* no trailing zeros */
			size_t l = strlen(out);
			while (l > 1 && out[l - 1] == '0') out[--l] = 0;
			if (out[l - 1] == '.') out[l - 1] = 0;
		}
	}
	if (!strcmp(out, "-0")) snprintf(out, n, "0");
}

/* ---- moving formulas ---------------------------------------------------------------------------------------------------------------- */

char *vs_shift(const char *src, int dr, int dc)
{
	if (!src) return NULL;
	if (src[0] != '=' || (!dr && !dc)) return strdup(src);
	size_t cap = strlen(src) * 2 + 64, o = 0;
	char *out = malloc(cap);
	if (!out) return NULL;
	const char *p = src;
	int instr = 0;
	while (*p) {
		if (o + 32 >= cap) { char *n = realloc(out, cap *= 2); if (!n) { free(out); return NULL; } out = n; }
		if (*p == '"') { instr = !instr; out[o++] = *p++; continue; }
		int prev_ok = p == src || !(isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '$' || p[-1] == '.');
		int r, c, ac, ar, l = (!instr && prev_ok) ? parse_ref2(p, &r, &c, &ac, &ar) : 0;
		if (l) {
			if (!ar) r += dr;
			if (!ac) c += dc;
			if (r < 0 || c < 0 || r >= VS_ROWS || c >= VS_COLS) o += (size_t)sprintf(out + o, "#REF!");
			else {
				char cn[4];
				vs_colname(c, cn);
				o += (size_t)sprintf(out + o, "%s%s%s%d", ac ? "$" : "", cn, ar ? "$" : "", r + 1);
			}
			p += l;
			continue;
		}
		out[o++] = *p++;
	}
	out[o] = 0;
	return out;
}

struct fill_change { struct vs_cell *cell; char *src; struct vs_fmt fmt; int added; };

int vs_fill(struct vsheet *s, struct vs_range a, int right, const char *skip_rows)
{
	if (a.r0 < 0 || a.r1 >= VS_ROWS || a.r0 > a.r1 || a.c0 < 0 || a.c1 >= VS_COLS || a.c0 > a.c1) return -1;
	int r0 = a.r0 + !right, c0 = a.c0 + !!right;
	int total = (a.r1 - r0 + 1) * (a.c1 - c0 + 1), count = 0, additions = 0;
	if (!total || (!right && skip_rows && skip_rows[a.r0])) return 0;
	if (total > VS_MAX_FILL) return -1;
	struct fill_change *changes = calloc((size_t)total, sizeof *changes);
	if (!changes) return -1;
	const struct vs_fmt none = { 0 };
	for (int r = r0; r <= a.r1; r++) {
		if (skip_rows && skip_rows[r]) continue;
		for (int c = c0; c <= a.c1; c++) {
			int sr = right ? r : a.r0, sc = right ? a.c0 : c;
			const struct vs_cell *src = vs_get(s, sr, sc);
			struct vs_cell *dst = vs_get(s, r, c);
			struct vs_fmt fmt = src ? src->f : none;
			char *value = src && src->src && *src->src ? vs_shift(src->src, r - sr, c - sc) : NULL;
			if (src && src->src && *src->src && (!value || strlen(value) > VS_MAX_SRC)) { free(value); goto fail; }
			const struct vs_fmt *old_fmt = dst ? &dst->f : &none;
			const char *old_value = dst && dst->src ? dst->src : "";
			if (!memcmp(&fmt, old_fmt, sizeof fmt) && !strcmp(value ? value : "", old_value)) { free(value); continue; }
			int added = !dst;
			if (added) {
				dst = calloc(1, sizeof *dst);
				if (!dst) { free(value); goto fail; }
				dst->r = r; dst->c = c;
				additions++;
			}
			changes[count++] = (struct fill_change){ dst, value, fmt, added };
		}
	}
	if (reserve_cells(s, s->n + additions)) goto fail;
	for (int i = 0; i < count; i++) {
		struct fill_change *ch = &changes[i];
		free(ch->cell->src);
		ch->cell->src = ch->src;
		vs_src_changed(ch->cell);
		ch->cell->f = ch->fmt;
		if (ch->added) insert_cell(s, ch->cell);
	}
	free(changes);
	return count;
fail:
	for (int i = 0; i < count; i++) {
		free(changes[i].src);
		if (changes[i].added) free(changes[i].cell);
	}
	free(changes);
	return -1;
}

/* ---- sorting and filters ------------------------------------------------------------------------------------------------------------- */

static struct vsheet *sort_s;
static int sort_key, sort_down, *sort_rowkey;               /* row -> its key cell's index or -1 */
static int sort_cmp(const void *a, const void *b)
{
	int ra = *(const int *)a, rb = *(const int *)b;
	const struct vs_cell *x = sort_rowkey[ra] >= 0 ? sort_s->cells[sort_rowkey[ra]] : NULL;
	const struct vs_cell *y = sort_rowkey[rb] >= 0 ? sort_s->cells[sort_rowkey[rb]] : NULL;
	int kx = !x || !x->src || !x->src[0] ? 2 : x->kind == VC_NUM ? 0 : 1, ky = !y || !y->src || !y->src[0] ? 2 : y->kind == VC_NUM ? 0 : 1;
	int c;
	if (kx != ky) c = kx < ky ? -1 : 1;
	else if (kx == 2) c = 0;
	else if (kx == 0) c = x->num < y->num ? -1 : x->num > y->num;
	else c = strcasecmp(x->str ? x->str : "", y->str ? y->str : "");
	if (sort_down && kx != 2 && ky != 2) c = -c;           /* empty cells stay last either way */
	return c ? c : (ra < rb ? -1 : ra > rb);               /* stable */
}

void vs_sort(struct vsheet *s, int r0, int r1, int c0, int c1, int key, int down)
{
	if (r1 < r0 || r0 < 0 || r1 >= VS_ROWS || c1 < c0 || key < c0 || key > c1) return;
	vs_recalc(s);
	int nr = r1 - r0 + 1;
	int *rows = malloc(sizeof *rows * (size_t)nr), *rowkey = malloc(sizeof *rowkey * (size_t)nr), *dest = malloc(sizeof *dest * (size_t)nr);
	if (!rows || !rowkey || !dest) { free(rows); free(rowkey); free(dest); return; }
	for (int i = 0; i < nr; i++) { rows[i] = i; rowkey[i] = -1; }
	for (int i = 0; i < s->n; i++) {
		struct vs_cell *cl = s->cells[i];
		if (cl->c == key && cl->r >= r0 && cl->r <= r1) rowkey[cl->r - r0] = i;
	}
	sort_s = s; sort_key = key; sort_down = down; sort_rowkey = rowkey;
	qsort(rows, (size_t)nr, sizeof *rows, sort_cmp);
	for (int i = 0; i < nr; i++) dest[rows[i]] = i;          /* old row offset -> new row offset */
	for (int i = 0; i < s->n; i++) {
		struct vs_cell *cl = s->cells[i];
		if (cl->r < r0 || cl->r > r1 || cl->c < c0 || cl->c > c1) continue;
		int nrow = r0 + dest[cl->r - r0];
		if (nrow != cl->r && cl->src && cl->src[0] == '=') {
			char *m = vs_shift(cl->src, nrow - cl->r, 0);
			if (m) { free(cl->src); cl->src = m; vs_src_changed(cl); }
		}
		cl->r = nrow;
	}
	free(rows); free(rowkey); free(dest);
	for (int i = 0; i < s->hcap; i++) s->hash[i] = -1;
	for (int i = 0; i < s->n; i++) index_cell(s->hash, s->hcap, s->cells[i], i);
	vs_recalc(s);
}

void vs_set_filter(struct vsheet *s, int c, const char *text)
{
	if (c < 0 || c >= VS_COLS) return;
	s->nfilters -= s->filter[c] != NULL;
	free(s->filter[c]);
	s->filter[c] = text && text[0] ? strdup(text) : NULL;
	s->nfilters += s->filter[c] != NULL;
}

const struct vs_cell *vs_find(const struct vsheet *s, const char *text, int r, int c, int backward, const char *hidden)
{
	if (!*text) return NULL;
	/* Sparse cells are in insertion order. Rank by distance from the cursor
	   without allocating an index or scanning the empty grid. */
	const struct vs_cell *best = NULL;
	int distance = VS_ROWS * VS_COLS + 1;
	for (int i = 0; i < s->n; i++) {
		const struct vs_cell *cl = s->cells[i];
		if (!cl->src || !*cl->src || (hidden && hidden[cl->r])) continue;
		int step = (cl->r - r) * VS_COLS + cl->c - c;
		if (backward) step = -step;
		if (step <= 0) step += VS_ROWS * VS_COLS;
		if (step >= distance) continue;
		if (!strcasestr(cl->src, text)) {
			char shown[384];
			const char *value = cl->str;
			if (cl->kind == VC_NUM) { vs_display(cl, shown, sizeof shown); value = shown; }
			if (!value || !strcasestr(value, text)) continue;
		}
		best = cl;
		distance = step;
		if (step == 1) break;
	}
	return best;
}

int vs_row_hidden(const struct vsheet *s, int r)
{
	if (r == 0) return 0;                                 /* row 1: the headings */
	for (int c = 0, left = s->nfilters; left && c < VS_COLS; c++) {
		if (!s->filter[c]) continue;
		left--;
		char t[512];
		vs_display(vs_get(s, r, c), t, sizeof t);   /* (shown text, as the user sees it) */
		if (!strcasestr(t, s->filter[c])) return 1;
	}
	return 0;
}

/* ---- our own file ------------------------------------------------------------------------------------------------------------------- */
/* Text, one thing per line:
     VXS1
     width COL PX
     cell REF FLAGS ALIGN NUM DEC COLOUR FILL<TAB>WHAT WAS TYPED
     filter COL<TAB>TEXT
     chart KIND REF:REF X Y W H<TAB>TITLE
   with \\, \t and \n escaped in the texts. */

static void unesc(char *t)
{
	char *o = t;
	for (; *t; t++) {
		if (*t == '\\' && t[1]) { t++; *o++ = *t == 't' ? '\t' : *t == 'n' ? '\n' : *t; }
		else *o++ = *t;
	}
	*o = 0;
}

static int cell_order(const void *a, const void *b)
{
	const struct vs_cell *x = *(struct vs_cell *const *)a, *y = *(struct vs_cell *const *)b;
	return x->r != y->r ? (x->r < y->r ? -1 : 1) : (x->c < y->c ? -1 : x->c > y->c);
}

/* The cells from left to right, row after row (malloc'd). */
static struct vs_cell **in_order(const struct vsheet *s)
{
	struct vs_cell **v = malloc(sizeof *v * (size_t)(s->n ? s->n : 1));
	if (!v || !s->n) return v;
	memcpy(v, s->cells, sizeof *v * (size_t)s->n);
	for (int i = 1; i < s->n; i++) if (cell_order(&v[i - 1], &v[i]) > 0) { qsort(v, (size_t)s->n, sizeof *v, cell_order); break; }
	return v;
}

static int fmt_plain(const struct vs_fmt *f) { return !f->flags && !f->align && !f->num && !f->dec && !f->col && !f->fill; }

char *vs_save(const struct vsheet *s, size_t *n)
{
	struct vbuf b = { 0 };
	vbuf_puts(&b, "VXS1\n");
	char cn[4], ref[16], ref2[16];
	for (int c = 0; c < VS_COLS; c++) if (s->colw[c] != VS_COLW) { vs_colname(c, cn); vbuf_printf(&b, "width %s %d\n", cn, s->colw[c]); }
	struct vs_cell **v = in_order(s);
	if (!v) { free(b.p); return NULL; }
	for (int i = 0; i < s->n; i++) {
		const struct vs_cell *cl = v[i];
		if ((!cl->src || !cl->src[0]) && fmt_plain(&cl->f)) continue;
		char l[48] = "cell ", *o = l + 5;                    /* (by hand: this runs before every change) */
		vs_colname(cl->c, o);
		o += strlen(o);
		char digits[12];
		int nd = 0;
		for (int r = cl->r + 1; r; r /= 10) digits[nd++] = (char)('0' + r % 10);
		while (nd) *o++ = digits[--nd];
		const uint8_t f[6] = { cl->f.flags, cl->f.align, cl->f.num, cl->f.dec, cl->f.col, cl->f.fill };
		for (int k = 0; k < 6; k++) {
			*o++ = ' ';
			if (f[k] > 9) o += sprintf(o, "%d", f[k]); else *o++ = (char)('0' + f[k]);
		}
		*o++ = '\t';
		vbuf_put(&b, l, (size_t)(o - l));
		vbuf_esc(&b, cl->src);
		vbuf_puts(&b, "\n");
	}
	free(v);
	for (int c = 0; c < VS_COLS; c++) if (s->filter[c]) { vs_colname(c, cn); vbuf_printf(&b, "filter %s\t", cn); vbuf_esc(&b, s->filter[c]); vbuf_puts(&b, "\n"); }
	for (int i = 0; i < s->ncharts; i++) {
		const struct vs_chart *ch = &s->chart[i];
		vs_refname(ch->r0, ch->c0, ref);
		vs_refname(ch->r1, ch->c1, ref2);
		vbuf_printf(&b, "chart %s %s:%s %d %d %d %d\t", ch->kind == CH_BAR ? "bar" : ch->kind == CH_LINE ? "line" : "pie", ref, ref2, ch->x, ch->y, ch->w, ch->h);
		vbuf_esc(&b, ch->title);
		vbuf_puts(&b, "\n");
	}
	if (b.failed) { free(b.p); return NULL; }
	*n = b.len;
	return b.p;
}

static int col_of(const char *t, int *c)
{
	int r;
	char tmp[16];
	size_t length = strlen(t);
	if (length > sizeof tmp - 2) return 0;
	memcpy(tmp, t, length);
	memcpy(tmp + length, "1", 2);
	return parse_ref2(tmp, &r, c, NULL, NULL) && *c >= 0 && *c < VS_COLS;
}

int vs_load(struct vsheet *s, const char *data, size_t n, char *err, size_t el)
{
	if (n < 5 || memcmp(data, "VXS1\n", 5)) { snprintf(err, el, "This is not a Spreadsheet file (.vxs)."); return -1; }
	struct vsheet *t = vs_new();
	char *copy = malloc(n + 1);
	if (!t || !copy) { vs_free(t); free(copy); snprintf(err, el, "Out of memory."); return -1; }
	memcpy(copy, data, n);
	copy[n] = 0;
	int line = 1, bad = 0;
	char *save = NULL;
	for (char *l = strtok_r(copy + 5, "\n", &save); l && !bad; l = strtok_r(NULL, "\n", &save)) {
		line++;
		char *tab = strchr(l, '\t');
		if (tab) { *tab++ = 0; unesc(tab); }
		char a[32], b[32];
		int v[6], c;
		if (l[0] == 'w' && sscanf(l, "width %31s %d", a, &v[0]) == 2 && col_of(a, &c) && v[0] >= 20 && v[0] <= 2000) t->colw[c] = (uint16_t)v[0];
		else if (l[0] == 'c' && l[1] == 'e' && sscanf(l, "cell %31s %d %d %d %d %d %d", a, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) == 7 && tab) {
			int r;
			if (!parse_ref2(a, &r, &c, NULL, NULL) || r < 0 || c < 0 || r >= VS_ROWS || c >= VS_COLS) { bad = line; break; }
			struct vs_cell *cl = vs_cell(t, r, c);
			if (!cl) { bad = line; break; }
			cl->f = (struct vs_fmt){ (uint8_t)(v[0] & 3), (uint8_t)(v[1] & 3), (uint8_t)(v[2] & 3), (uint8_t)(v[3] > 8 ? 8 : v[3] < 0 ? 0 : v[3]),
			                         (uint8_t)(v[4] >= 0 && v[4] < VS_NCOLOURS ? v[4] : 0), (uint8_t)(v[5] >= 0 && v[5] <= VS_NCOLOURS ? v[5] : 0) };
			if (tab[0]) { cl->src = strndup(tab, VS_MAX_SRC); if (!cl->src) { bad = line; break; } }
		} else if (sscanf(l, "filter %31s", a) == 1 && col_of(a, &c) && tab) vs_set_filter(t, c, tab);
		else if (sscanf(l, "chart %31s %31s %d %d %d %d", a, b, &v[0], &v[1], &v[2], &v[3]) == 6 && t->ncharts < VS_MAX_CHARTS) {
			struct vs_chart *ch = &t->chart[t->ncharts];
			char *colon = strchr(b, ':');
			int kind = !strcmp(a, "bar") ? CH_BAR : !strcmp(a, "line") ? CH_LINE : !strcmp(a, "pie") ? CH_PIE : -1;
			if (kind < 0 || !colon) { bad = line; break; }
			*colon = 0;
			if (!parse_ref2(b, &ch->r0, &ch->c0, NULL, NULL) || !parse_ref2(colon + 1, &ch->r1, &ch->c1, NULL, NULL)) { bad = line; break; }
			ch->kind = kind;
			ch->x = v[0]; ch->y = v[1]; ch->w = v[2] < 120 ? 120 : v[2] > 4000 ? 4000 : v[2]; ch->h = v[3] < 90 ? 90 : v[3] > 4000 ? 4000 : v[3];
			snprintf(ch->title, sizeof ch->title, "%s", tab ? tab : "");
			t->ncharts++;
		} else if (l[0]) bad = line;
	}
	free(copy);
	if (bad) { vs_free(t); snprintf(err, el, "Line %d of the file could not be read.", bad); return -1; }
	/* take t's contents */
	vs_clear(s);
	free(s->cells); free(s->hash);
	struct vsheet keep = *t;
	free(t);
	*s = keep;
	vs_recalc(s);
	return 0;
}

/* ---- Excel (.xlsx, Office Open XML) ---------------------------------------------------------------------------------------------------- */

static const char x_types[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
	"<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
	"<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	"<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
	"<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
	"<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml\"/>"
	"</Types>";
static const char x_rels[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
	"<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
	"</Relationships>";
static const char x_wb[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
	"<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets><calcPr fullCalcOnLoad=\"1\"/></workbook>";
static const char x_wbrels[] =
	"<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
	"<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
	"<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
	"<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles\" Target=\"styles.xml\"/>"
	"</Relationships>";

#define MAX_XF 256

static void xlsx_formula(struct vbuf *out, const char *formula)
{
	const char *p = formula, *chunk = formula;
	int quoted = 0;
	for (; *p; p++) {
		if (*p == '"') { quoted = !quoted; continue; }
		if (!quoted && *p == ';') {
			vbuf_xml(out, chunk, (size_t)(p - chunk));
			vbuf_puts(out, ",");
			chunk = p + 1;
			continue;
		}
		if (quoted || !is_ident(*p) || (p != formula && ident_char(p[-1]))) continue;
		const char *start = p;
		while (ident_char(*p)) p++;
		size_t length = (size_t)(p - start);
		char name[32];
		if (length < sizeof name && *after_space(p) == '(' && strncasecmp(start, "_xlfn.", 6)) {
			memcpy(name, start, length);
			name[length] = 0;
			if (vs_function_xlfn(vs_function_find(name))) {
				vbuf_xml(out, chunk, (size_t)(start - chunk));
				vbuf_puts(out, "_xlfn.");
				chunk = start;
			}
		}
		p--;
	}
	vbuf_xml(out, chunk, (size_t)(p - chunk));
}

char *vs_xlsx(const struct vsheet *s, size_t *n)
{
	struct vs_cell **v = in_order(s);
	if (!v) return NULL;
	/* the styles in use: xf 0 is the plain one */
	struct vs_fmt xf[MAX_XF];
	int nxf = 1;
	memset(&xf[0], 0, sizeof xf[0]);
	int *xfi = calloc((size_t)(s->n ? s->n : 1), sizeof *xfi);
	if (!xfi) { free(v); return NULL; }
	for (int i = 0; i < s->n; i++) {
		int k = 0;
		for (; k < nxf; k++) if (!memcmp(&xf[k], &v[i]->f, sizeof xf[0])) break;
		if (k == nxf && nxf < MAX_XF) xf[nxf++] = v[i]->f;
		xfi[i] = k < nxf ? k : 0;
	}
	struct vbuf st = { 0 }, sh = { 0 };
	/* styles.xml: one font, fill and number format per xf (simple, and Excel merges nothing it does not need to) */
	vbuf_puts(&st, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
	vbuf_printf(&st, "<numFmts count=\"%d\">", nxf);
	for (int k = 0; k < nxf; k++) {
		char code[64], z[16] = "";
		int d = xf[k].dec > 8 ? 8 : xf[k].dec;
		if (d) { z[0] = '.'; memset(z + 1, '0', (size_t)d); z[d + 1] = 0; }
		if (xf[k].num == VN_NUMBER) snprintf(code, sizeof code, "#,##0%s", z);
		else if (xf[k].num == VN_PERCENT) snprintf(code, sizeof code, "0%s%%", z);
		else if (xf[k].num == VN_POUNDS) snprintf(code, sizeof code, "&quot;\xc2\xa3&quot;#,##0%s", z);
		else snprintf(code, sizeof code, "General");
		vbuf_printf(&st, "<numFmt numFmtId=\"%d\" formatCode=\"%s\"/>", 164 + k, code);
	}
	vbuf_printf(&st, "</numFmts><fonts count=\"%d\">", nxf);
	for (int k = 0; k < nxf; k++)
		vbuf_printf(&st, "<font>%s%s<sz val=\"11\"/><color rgb=\"FF%06X\"/><name val=\"Inter\"/></font>", xf[k].flags & VS_BOLD ? "<b/>" : "",
		            xf[k].flags & VS_ITALIC ? "<i/>" : "", (unsigned)vs_palette[xf[k].col < VS_NCOLOURS ? xf[k].col : 0]);
	vbuf_printf(&st, "</fonts><fills count=\"%d\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>", nxf + 2);
	for (int k = 0; k < nxf; k++) {
		if (xf[k].fill) vbuf_printf(&st, "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"FF%06X\"/><bgColor indexed=\"64\"/></patternFill></fill>", (unsigned)vs_fills[(xf[k].fill - 1) % VS_NCOLOURS]);
		else vbuf_puts(&st, "<fill><patternFill patternType=\"none\"/></fill>");
	}
	vbuf_puts(&st, "</fills><borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
	               "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>");
	vbuf_printf(&st, "<cellXfs count=\"%d\">", nxf);
	static const char *const al[4] = { NULL, "left", "center", "right" };
	for (int k = 0; k < nxf; k++) {
		vbuf_printf(&st, "<xf numFmtId=\"%d\" fontId=\"%d\" fillId=\"%d\" borderId=\"0\" xfId=\"0\" applyNumberFormat=\"1\" applyFont=\"1\" applyFill=\"1\"",
		            164 + k, k, 2 + k);
		if (xf[k].align) vbuf_printf(&st, " applyAlignment=\"1\"><alignment horizontal=\"%s\"/></xf>", al[xf[k].align & 3]);
		else vbuf_puts(&st, "/>");
	}
	vbuf_puts(&st, "</cellXfs><cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>");
	/* the sheet */
	vbuf_puts(&sh, "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">");
	int any_w = 0;
	for (int c = 0; c < VS_COLS; c++) if (s->colw[c] != VS_COLW) any_w = 1;
	if (any_w) {
		vbuf_puts(&sh, "<cols>");
		for (int c = 0; c < VS_COLS; c++)
			if (s->colw[c] != VS_COLW) vbuf_printf(&sh, "<col min=\"%d\" max=\"%d\" width=\"%.2f\" customWidth=\"1\"/>", c + 1, c + 1, s->colw[c] / 7.0);
		vbuf_puts(&sh, "</cols>");
	}
	vbuf_puts(&sh, "<sheetData>");
	int row = -1;
	char ref[16];
	for (int i = 0; i < s->n; i++) {
		const struct vs_cell *cl = v[i];
		int has = cl->src && cl->src[0];
		if (!has && !xfi[i]) continue;
		if (cl->r != row) {
			if (row >= 0) vbuf_puts(&sh, "</row>");
			row = cl->r;
			vbuf_printf(&sh, "<row r=\"%d\"%s>", row + 1, vs_row_hidden(s, row) ? " hidden=\"1\"" : "");
		}
		vs_refname(cl->r, cl->c, ref);
		const char *sattr = "";
		char sbuf[24];
		if (xfi[i]) { snprintf(sbuf, sizeof sbuf, " s=\"%d\"", xfi[i]); sattr = sbuf; }
		if (!has) { vbuf_printf(&sh, "<c r=\"%s\"%s/>", ref, sattr); continue; }
		if (cl->src[0] == '=') {
			const char *t = cl->kind == VC_TEXT ? " t=\"str\"" : cl->kind == VC_ERR ? " t=\"e\"" : cl->isbool ? " t=\"b\"" : "";
			vbuf_printf(&sh, "<c r=\"%s\"%s%s><f>", ref, sattr, t);
			xlsx_formula(&sh, cl->src + 1);
			vbuf_puts(&sh, "</f><v>");
			if (cl->kind == VC_NUM) vbuf_printf(&sh, "%.17g", cl->isbool ? (cl->num != 0) : cl->num);
			else if (cl->kind == VC_ERR) vbuf_puts(&sh, !strcmp(cl->str ? cl->str : "", "#CYCLE!") || !strcmp(cl->str ? cl->str : "", "#ERROR!") ? "#VALUE!" : cl->str);
			else if (cl->str) vbuf_xml(&sh, cl->str, strlen(cl->str));
			vbuf_puts(&sh, "</v></c>");
		} else if (cl->kind == VC_NUM) {
			if (cl->isbool) vbuf_printf(&sh, "<c r=\"%s\"%s t=\"b\"><v>%d</v></c>", ref, sattr, cl->num != 0);
			else vbuf_printf(&sh, "<c r=\"%s\"%s><v>%.17g</v></c>", ref, sattr, cl->num);
		} else {
			vbuf_printf(&sh, "<c r=\"%s\"%s t=\"inlineStr\"><is><t xml:space=\"preserve\">", ref, sattr);
			vbuf_xml(&sh, cl->src, strlen(cl->src));
			vbuf_puts(&sh, "</t></is></c>");
		}
	}
	if (row >= 0) vbuf_puts(&sh, "</row>");
	vbuf_puts(&sh, "</sheetData></worksheet>");
	free(v);
	free(xfi);
	char *out = NULL;
	if (!st.failed && !sh.failed) {
		struct vzip z;
		vzip_init(&z);
		vzip_add(&z, "[Content_Types].xml", x_types, sizeof x_types - 1);
		vzip_add(&z, "_rels/.rels", x_rels, sizeof x_rels - 1);
		vzip_add(&z, "xl/workbook.xml", x_wb, sizeof x_wb - 1);
		vzip_add(&z, "xl/_rels/workbook.xml.rels", x_wbrels, sizeof x_wbrels - 1);
		vzip_add(&z, "xl/worksheets/sheet1.xml", sh.p, sh.len);
		vzip_add(&z, "xl/styles.xml", st.p, st.len);
		out = (char *)vzip_finish(&z, n);
	}
	free(st.p);
	free(sh.p);
	return out;
}
