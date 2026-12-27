#define _GNU_SOURCE
#include "vsformula.h"
#include <ctype.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

enum fn_id {
#define F(id, name, category, min, max, args, desc) FN_##id,
#include "vsformula.def"
#undef F
};

static const struct {
	struct vs_function info;                 /* (first: fn_id counts on it) */
	int min, max;
} functions[] = {
#define F(id, name, category, min, max, args, desc) [FN_##id] = { { name, args, desc, VS_##category }, min, max },
#include "vsformula.def"
#undef F
};

const struct vs_function *vs_function_at(size_t i)
{
	return i < sizeof functions / sizeof functions[0] ? &functions[i].info : NULL;
}

const struct vs_function *vs_function_find(const char *name)
{
	if (!strncasecmp(name, "_xlfn.", 6)) name += 6;
	for (size_t i = 0; i < sizeof functions / sizeof functions[0]; i++)
		if ((name[0] | 32) == (functions[i].info.name[0] | 32) && !strcasecmp(name, functions[i].info.name)) return &functions[i].info;
	return NULL;
}

const char *vs_category_name(enum vs_category c)
{
	static const char *const labels[] = { "Math", "Statistics", "Logical", "Text", "Lookup", "Date and time", "Information", "Finance" };
	return (unsigned)c < sizeof labels / sizeof labels[0] ? labels[c] : "";
}

static enum fn_id fn_id(const struct vs_function *fn)
{
	return fn ? (enum fn_id)(((const char *)fn - (const char *)functions) / (ptrdiff_t)sizeof functions[0]) : (enum fn_id)-1;
}

int vs_function_xlfn(const struct vs_function *fn)
{
	switch (fn_id(fn)) {
	case FN_DAYS: case FN_SWITCH: case FN_XMATCH: case FN_MAXIFS: case FN_MINIFS:
	case FN_PERCENTILE_INC: case FN_PERCENTILE_EXC: case FN_QUARTILE_INC: case FN_QUARTILE_EXC:
	case FN_CEILING_MATH: case FN_CEILING_PRECISE: case FN_FLOOR_MATH: case FN_FLOOR_PRECISE:
	case FN_RRI: case FN_PDURATION: case FN_ISOWEEKNUM:
	case FN_IFNA: case FN_IFS: case FN_XOR: case FN_CONCAT: case FN_TEXTJOIN: case FN_XLOOKUP:
	case FN_STDEV_P: case FN_STDEV_S: case FN_VAR_P: case FN_VAR_S: return 1;
	default: return 0;
	}
}

static int valid(struct vs_range r)
{
	return r.r0 >= 0 && r.c0 >= 0 && r.r1 >= r.r0 && r.c1 >= r.c0 && r.r1 < VS_ROWS && r.c1 < VS_COLS;
}

static int rows(struct vs_arg a) { return a.ref ? a.range.r1 - a.range.r0 + 1 : 1; }
static int cols(struct vs_arg a) { return a.ref ? a.range.c1 - a.range.c0 + 1 : 1; }

static struct val get(const struct vs_formula_env *e, const struct vs_arg *a, int row, int col)
{
	if (!a->ref) return a->value;
	struct val v;
	e->read(e->context, a->range.r0 + row, a->range.c0 + col, &v);
	return v;
}

static struct val scalar(const struct vs_formula_env *e, struct vs_arg a)
{
	struct val v = { 0 };
	if (a.ref && !valid(a.range)) vs_val_error(&v, "#REF!");
	else if (rows(a) != 1 || cols(a) != 1) vs_val_error(&v, "#VALUE!");
	else v = get(e, &a, 0, 0);
	return v;
}

static int numeric(const struct vs_formula_env *e, struct vs_arg a, struct val *out, double *number)
{
	*out = scalar(e, a);
	return !vs_val_to_num(out, number);
}

static int optional_number(const struct vs_formula_env *e, const struct vs_arg *a, int n, int i,
                           struct val *out, double *number)
{
	if (i >= n || (!a[i].ref && a[i].value.t == VC_EMPTY)) return 1;
	return numeric(e, a[i], out, number);
}

static int is_na(const struct val *v) { return v->t == VC_ERR && !strcmp(v->s, "#N/A"); }
static int is_cycle(const struct val *v) { return v->t == VC_ERR && !strcmp(v->s, "#CYCLE!"); }
static int blank(const struct val *v) { return v->t == VC_EMPTY || (v->t == VC_TEXT && !v->s[0]); }
static void boolean(struct val *out, int b) { vs_val_number(out, !!b); out->isbool = 1; }

static int get_text(const struct vs_formula_env *e, struct vs_arg a, struct val *out, char *text, size_t capacity)
{
	*out = scalar(e, a);
	if (out->t == VC_ERR) return 0;
	vs_val_to_text(out, text, capacity);
	return 1;
}

/* Range visitors keep arguments in row-major order for text joins and future cash flows. */
typedef int (*visit_fn)(struct val *, int, void *);        /* (the value is the visitor's to change) */
static int walk(const struct vs_formula_env *e, const struct vs_arg *a, int n, visit_fn visit, void *data)
{
	for (int i = 0; i < n; i++) {
		int nr = rows(a[i]), nc = cols(a[i]);
		if (nr * nc > 200000) return -1;
		for (int r = 0; r < nr; r++) {
			for (int c = 0; c < nc; c++) {
				struct val v;
				if (a[i].ref) e->read(e->context, a[i].range.r0 + r, a[i].range.c0 + c, &v);
				else v = a[i].value;
				if (!visit(&v, a[i].ref, data)) return 0;
			}
		}
	}
	return 1;
}

struct aggregate {
	enum fn_id id;
	size_t n, capacity;
	double sum, product, squares, mean, m2, min, max, *values;
	struct val error;
};

static int percentile(enum fn_id id)
{
	return id == FN_PERCENTILE || id == FN_PERCENTILE_INC || id == FN_PERCENTILE_EXC ||
	       id == FN_QUARTILE || id == FN_QUARTILE_INC || id == FN_QUARTILE_EXC;
}

static int aggregate_one(struct val *v, int ref, void *data)
{
	struct aggregate *s = data;
	if (s->id == FN_COUNTA || s->id == FN_COUNTBLANK) {
		if (is_cycle(v)) { s->error = *v; return 0; }
		if (s->id == FN_COUNTA ? v->t != VC_EMPTY : blank(v)) s->n++;
		return 1;
	}
	if (s->id == FN_COUNT) {
		if (v->t == VC_NUM && (!ref || !v->isbool)) s->n++;
		else if (!ref && v->t == VC_TEXT) { double ignored; if (!vs_val_to_num(v, &ignored)) s->n++; }
		return 1;
	}
	if (v->t == VC_ERR) { s->error = *v; return 0; }
	int use_all = s->id == FN_AVERAGEA || s->id == FN_MINA || s->id == FN_MAXA;
	if (v->t == VC_EMPTY || (!use_all && ref && (v->t != VC_NUM || v->isbool))) return 1;
	double x;
	if (use_all && ref && v->t == VC_TEXT) x = 0;
	else if (vs_val_to_num(v, &x)) { s->error = *v; return 0; }
	if (s->id == FN_MEDIAN || s->id == FN_LARGE || s->id == FN_SMALL || percentile(s->id)) {
		if (s->n == s->capacity) {
			size_t capacity = s->capacity ? s->capacity * 2 : 64;
			double *p = s->n < 1000000 ? realloc(s->values, capacity * sizeof *p) : NULL;
			if (!p) { vs_val_error(&s->error, "#NUM!"); return 0; }
			s->values = p;
			s->capacity = capacity;
		}
		s->values[s->n] = x;
	}
	if (!s->n || x < s->min) s->min = x;
	if (!s->n || x > s->max) s->max = x;
	s->n++;
	s->sum += x;
	s->product *= x;
	s->squares += x * x;
	double delta = x - s->mean;
	s->mean += delta / (double)s->n;
	s->m2 += delta * (x - s->mean);
	return 1;
}

static int cmp_number(const void *aa, const void *bb)
{
	double a = *(const double *)aa, b = *(const double *)bb;
	return a < b ? -1 : a > b;
}

static void aggregate(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	int rank_fn = id == FN_LARGE || id == FN_SMALL;
	int percent_fn = percentile(id);
	double k = 0;
	if ((rank_fn || percent_fn) && !numeric(e, a[1], out, &k)) return;
	struct aggregate s = { .id = id, .product = 1 };
	int rc = walk(e, a, rank_fn || percent_fn ? 1 : n, aggregate_one, &s);
	if (rc < 0) vs_val_error(out, "#REF!");
	else if (!rc) *out = s.error;
	else switch (id) {
	case FN_SUM: vs_val_number(out, s.sum); break;
	case FN_SUMSQ: vs_val_number(out, s.squares); break;
	case FN_PRODUCT: vs_val_number(out, s.n ? s.product : 0); break;
	case FN_COUNT: case FN_COUNTA: case FN_COUNTBLANK: vs_val_number(out, (double)s.n); break;
	case FN_MIN: case FN_MINA: vs_val_number(out, s.min); break;
	case FN_MAX: case FN_MAXA: vs_val_number(out, s.max); break;
	case FN_AVERAGE: case FN_AVERAGEA:
		if (!s.n) vs_val_error(out, "#DIV/0!"); else vs_val_number(out, s.mean);
		break;
	case FN_MEDIAN: case FN_LARGE: case FN_SMALL:
		if (!s.n || (rank_fn && (trunc(k) < 1 || trunc(k) > (double)s.n))) { vs_val_error(out, "#NUM!"); break; }
		qsort(s.values, s.n, sizeof *s.values, cmp_number);
		if (rank_fn) vs_val_number(out, s.values[id == FN_SMALL ? (size_t)k - 1 : s.n - (size_t)k]);
		else vs_val_number(out, s.values[(s.n - 1) / 2] / 2 + s.values[s.n / 2] / 2);
		break;
	case FN_PERCENTILE: case FN_PERCENTILE_INC: case FN_PERCENTILE_EXC:
	case FN_QUARTILE: case FN_QUARTILE_INC: case FN_QUARTILE_EXC: {
		int exclusive = id == FN_PERCENTILE_EXC || id == FN_QUARTILE_EXC;
		if (id == FN_QUARTILE || id == FN_QUARTILE_INC || id == FN_QUARTILE_EXC) k = trunc(k) / 4;
		double pos = exclusive ? k * (s.n + 1) - 1 : k * ((double)s.n - 1);
		if (!s.n || k < 0 || k > 1 || pos < 0 || pos > (double)(s.n - 1)) {
			vs_val_error(out, "#NUM!"); break;
		}
		qsort(s.values, s.n, sizeof *s.values, cmp_number);
		size_t lo = (size_t)pos, hi = (size_t)ceil(pos);
		double fraction = pos - (double)lo;
		vs_val_number(out, (1 - fraction) * s.values[lo] + fraction * s.values[hi]);
		break; }
	default: {
		int sample = id == FN_STDEV_S || id == FN_VAR_S || id == FN_STDEV || id == FN_VAR;
		int stdev = id == FN_STDEV_P || id == FN_STDEV_S || id == FN_STDEV || id == FN_STDEVP;
		if (s.n <= (size_t)sample) vs_val_error(out, "#DIV/0!");
		else {
			double variance = fmax(0, s.m2 / (double)(s.n - (size_t)sample));
			vs_val_number(out, stdev ? sqrt(variance) : variance);
		}
		break; }
	}
	free(s.values);
}

static void math_scalar(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	const double pi = 3.14159265358979323846;
	int modern_ceiling = id == FN_CEILING_MATH || id == FN_CEILING_PRECISE;
	int modern_floor = id == FN_FLOOR_MATH || id == FN_FLOOR_PRECISE;
	double x = 0, y = id == FN_LOG ? 10 : modern_ceiling || modern_floor ? 1 : 0, z;
	if (n && !numeric(e, a[0], out, &x)) return;
	if (!optional_number(e, a, n, 1, out, &y)) return;
	switch (id) {
	case FN_ABS: z = fabs(x); break;
	case FN_ACOS: z = acos(x); break;
	case FN_ACOSH: z = acosh(x); break;
	case FN_ASIN: z = asin(x); break;
	case FN_ASINH: z = asinh(x); break;
	case FN_ATAN: z = atan(x); break;
	case FN_ATANH: z = atanh(x); break;
	case FN_ATAN2:
		if (x == 0 && y == 0) { vs_val_error(out, "#DIV/0!"); return; }
		z = atan2(y, x); break;
	case FN_COS: z = cos(x); break;
	case FN_COSH: z = cosh(x); break;
	case FN_DEGREES: z = x * (180 / pi); break;
	case FN_EVEN: z = copysign(ceil(fabs(x) / 2) * 2, x); break;
	case FN_ODD: z = copysign(ceil((fabs(x) - 1) / 2) * 2 + 1, x); break;
	case FN_EXP: z = exp(x); break;
	case FN_FACT: z = x >= 0 && x < 171 ? tgamma(trunc(x) + 1) : NAN; break;
	case FN_FACTDOUBLE:
		z = x < 0 || x > 302 ? NAN : 1;
		if (isfinite(z)) for (int i = (int)x; i > 1; i -= 2) z *= i;
		break;
	case FN_INT: z = floor(x); break;
	case FN_LN: z = log(x); break;
	case FN_LOG: z = y == 1 ? NAN : log(x) / log(y); break;
	case FN_LOG10: z = log10(x); break;
	case FN_PI: z = pi; break;
	case FN_POWER: z = pow(x, y); break;
	case FN_RADIANS: z = x * (pi / 180); break;
	case FN_SIGN: z = (x > 0) - (x < 0); break;
	case FN_SIN: z = sin(x); break;
	case FN_SINH: z = sinh(x); break;
	case FN_SQRT: z = sqrt(x); break;
	case FN_SQRTPI: z = sqrt(x * pi); break;
	case FN_TAN: z = tan(x); break;
	case FN_TANH: z = tanh(x); break;
	case FN_MOD: case FN_QUOTIENT:
		if (!y) { vs_val_error(out, "#DIV/0!"); return; }
		z = id == FN_MOD ? fmod(x, y) : trunc(x / y);
		if (id == FN_MOD && z && ((z < 0) != (y < 0))) z += y;
		break;
	case FN_MROUND:
		if (x && y && signbit(x) != signbit(y)) { vs_val_error(out, "#NUM!"); return; }
		z = y ? round(nextafter(x / y, INFINITY)) * y : 0;
		break;
	case FN_FLOOR: case FN_CEILING:
		if (!y) { vs_val_number(out, 0); return; }
		if (x > 0 && y < 0) { vs_val_error(out, "#NUM!"); return; }
		z = id == FN_FLOOR ? floor(x / y) * y : ceil(x / y) * y;
		break;
	case FN_FLOOR_MATH: case FN_FLOOR_PRECISE: case FN_CEILING_MATH: case FN_CEILING_PRECISE: {
		double mode = 0;
		if (!optional_number(e, a, n, 2, out, &mode)) return;
		double multiple = fabs(y);
		int up = modern_ceiling != (x < 0 && mode != 0);
		z = !multiple ? 0 : (up ? ceil(x / multiple) : floor(x / multiple)) * multiple;
		break; }
	case FN_ROUND: case FN_ROUNDUP: case FN_ROUNDDOWN: case FN_TRUNC: {
		double factor = pow(10, trunc(y));
		if (!isfinite(factor) || !isfinite(x * factor)) z = x;
		else if (!factor) z = x && id == FN_ROUNDUP ? NAN : 0;
		else {
			double magnitude = fabs(x * factor);
			/* A decimal half may be one representable float below its mathematical value. */
			double rounded = id == FN_ROUND ? round(nextafter(magnitude, INFINITY)) :
			                 id == FN_ROUNDUP ? ceil(magnitude) : floor(magnitude);
			z = copysign(rounded / factor, x);
		}
		break; }
	default: vs_val_error(out, "#NAME?"); return;
	}
	vs_val_number(out, z);
}

struct logical { int n, yes; struct val error; };

static int compare(const struct val *a, const struct val *b, int *order);

static int truth_one(struct val *v, int ref, void *data)
{
	struct logical *b = data;
	if (ref && (v->t == VC_EMPTY || v->t == VC_TEXT)) return 1;
	double x;
	if (vs_val_to_num(v, &x)) { b->error = *v; return 0; }
	b->n++;
	b->yes += x != 0;
	return 1;
}

static void logic(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	if (id == FN_FALSE || id == FN_TRUE) { boolean(out, id == FN_TRUE); return; }
	if (id == FN_IFERROR || id == FN_IFNA) {
		struct val v = scalar(e, a[0]);
		*out = v.t == VC_ERR && !is_cycle(&v) && (id == FN_IFERROR || is_na(&v)) ? scalar(e, a[1]) : v;
		return;
	}
	if (id == FN_IF || id == FN_NOT) {
		double condition;
		if (!numeric(e, a[0], out, &condition)) return;
		if (id == FN_NOT) boolean(out, condition == 0);
		else if (condition) *out = scalar(e, a[1]);
		else if (n == 3) *out = scalar(e, a[2]);
		else boolean(out, 0);
		return;
	}
	if (id == FN_IFS) {
		if (n % 2) { vs_val_error(out, "#VALUE!"); return; }
		for (int i = 0; i < n; i += 2) {
			double condition;
			if (!numeric(e, a[i], out, &condition)) return;
			if (condition) { *out = scalar(e, a[i + 1]); return; }
		}
		vs_val_error(out, "#N/A");
		return;
	}
	if (id == FN_SWITCH) {
		struct val key = scalar(e, a[0]);
		if (key.t == VC_ERR) { *out = key; return; }
		for (int i = 1; i + 1 < n; i += 2) {
			struct val test = scalar(e, a[i]);
			if (test.t == VC_ERR) { *out = test; return; }
			int order;
			if (compare(&key, &test, &order) && !order) { *out = scalar(e, a[i + 1]); return; }
		}
		if (n % 2 == 0) *out = scalar(e, a[n - 1]);
		else vs_val_error(out, "#N/A");
		return;
	}
	struct logical b = { 0 };
	int rc = walk(e, a, n, truth_one, &b);
	if (rc < 0) vs_val_error(out, "#REF!");
	else if (!rc) *out = b.error;
	else if (!b.n) vs_val_error(out, "#VALUE!");
	else boolean(out, id == FN_AND ? b.yes == b.n : id == FN_OR ? b.yes != 0 : b.yes % 2);
}

static void info(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, struct val *out)
{
	if (id == FN_NA) { vs_val_error(out, "#N/A"); return; }
	if (id == FN_ISREF) { boolean(out, a[0].ref && valid(a[0].range)); return; }
	struct val v = scalar(e, a[0]);
	if (is_cycle(&v)) { *out = v; return; }
	switch (id) {
	case FN_ISBLANK: boolean(out, v.t == VC_EMPTY); break;
	case FN_ISNUMBER: boolean(out, v.t == VC_NUM && !v.isbool); break;
	case FN_ISTEXT: boolean(out, v.t == VC_TEXT); break;
	case FN_ISNONTEXT: boolean(out, v.t != VC_TEXT); break;
	case FN_ISLOGICAL: boolean(out, v.t == VC_NUM && v.isbool); break;
	case FN_ISERROR: boolean(out, v.t == VC_ERR); break;
	case FN_ISERR: boolean(out, v.t == VC_ERR && !is_na(&v)); break;
	case FN_ISNA: boolean(out, is_na(&v)); break;
	case FN_ISEVEN: case FN_ISODD: {
		double x;
		if (vs_val_to_num(&v, &x)) *out = v;
		else boolean(out, (fmod(trunc(x), 2) != 0) == (id == FN_ISODD));
		break; }
	case FN_TYPE:
		vs_val_number(out, a[0].ref && (rows(a[0]) > 1 || cols(a[0]) > 1) ? 64 :
		                   v.t == VC_ERR ? 16 : v.t == VC_TEXT ? 2 : v.isbool ? 4 : 1);
		break;
	case FN_ERROR_TYPE: {
		static const char *const errors[] = { "#NULL!", "#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A" };
		if (v.t == VC_ERR) for (size_t i = 0; i < sizeof errors / sizeof errors[0]; i++) {
			if (!strcmp(v.s, errors[i])) { vs_val_number(out, (double)i + 1); return; }
		}
		vs_val_error(out, "#N/A");
		break; }
	case FN_N: if (v.t == VC_ERR) *out = v; else vs_val_number(out, v.t == VC_NUM ? v.n : 0); break;
	default:
		if (v.t == VC_TEXT || v.t == VC_ERR) *out = v;
		else *out = (struct val){ .t = VC_TEXT };
		break;
	}
}

static int lower(unsigned char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

static const char *next_char(const char *s)
{
	if (*s) do { s++; } while (((unsigned char)*s & 0xc0) == 0x80);
	return s;
}

static size_t characters(const char *s)
{
	size_t n = 0;
	for (; *s; s = next_char(s)) n++;
	return n;
}

/* Excel uses ~ to quote a wildcard. Retry a star one character further at a time. */
static int wildcard(const char *p, const char *s, int prefix)
{
	const char *star = NULL, *try = NULL;
	for (;;) {
		if (!*p && (!*s || prefix)) return 1;
		if (*p == '*') { star = ++p; try = s; continue; }
		if (*s && *p == '?') { p++; s = next_char(s); continue; }
		const char *literal = p;
		if (*p == '~' && p[1] && strchr("*?~", p[1])) literal++;
		if (*s && *literal && lower(*s) == lower(*literal)) { p = literal + 1; s++; continue; }
		if (!star || !*try) return 0;
		try = next_char(try);
		p = star; s = try;
	}
}

struct joined { struct val output; char delim[256]; size_t size; int count, skip_empty, allow_range; };

static int append(struct val *v, size_t *used, const char *text, size_t n)
{
	if (n >= sizeof v->s - *used) return 0;
	memcpy(v->s + *used, text, n);
	*used += n;
	v->s[*used] = 0;
	return 1;
}

static int join_one(struct val *v, int ref, void *data)
{
	struct joined *j = data;
	if (v->t == VC_ERR) { j->output = *v; return 0; }
	if (ref == VS_RANGE_REF && !j->allow_range) { vs_val_error(&j->output, "#VALUE!"); return 0; }
	if (j->skip_empty && blank(v)) return 1;
	char b[256];
	vs_val_to_text(v, b, sizeof b);
	if ((j->count && !append(&j->output, &j->size, j->delim, strlen(j->delim))) ||
	    !append(&j->output, &j->size, b, strlen(b))) {
		vs_val_error(&j->output, "#VALUE!");
		return 0;
	}
	j->count++;
	return 1;
}

static void text_join(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	struct joined j = { .output = { .t = VC_TEXT }, .allow_range = id != FN_CONCATENATE };
	if (id == FN_TEXTJOIN) {
		double ignore;
		if (!get_text(e, a[0], out, j.delim, sizeof j.delim) || !numeric(e, a[1], out, &ignore)) return;
		j.skip_empty = ignore != 0;
		a += 2; n -= 2;
	}
	if (walk(e, a, n, join_one, &j) < 0) vs_val_error(out, "#REF!");
	else *out = j.output;
}

static void text_scalar(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	char x[256], y[256], z[256];
	if (!get_text(e, a[0], out, x, sizeof x)) return;
	if (id == FN_LEN) { vs_val_number(out, (double)characters(x)); return; }
	if (id == FN_VALUE) {
		double number;
		if (out->t == VC_TEXT && !out->s[0]) { vs_val_error(out, "#VALUE!"); return; }
		if (!vs_val_to_num(out, &number)) vs_val_number(out, number);
		return;
	}
	if (id == FN_EXACT || id == FN_FIND || id == FN_SEARCH || id == FN_SUBSTITUTE) {
		if (!get_text(e, a[1], out, y, sizeof y)) return;
		if (id == FN_EXACT) { boolean(out, !strcmp(x, y)); return; }
	}
	if (id == FN_FIND || id == FN_SEARCH) {
		double start = 1;
		if (!optional_number(e, a, n, 2, out, &start)) return;
		if (start < 1 || start >= 257) { vs_val_error(out, "#VALUE!"); return; }
		int pos = 1;
		for (const char *p = y;; p = next_char(p), pos++) {
			if (pos >= (int)start && (id == FN_FIND ? !strncmp(p, x, strlen(x)) : wildcard(x, p, 1))) {
				vs_val_number(out, pos);
				return;
			}
			if (!*p) break;
		}
		vs_val_error(out, "#VALUE!");
		return;
	}
	double num = 1, length = 0;
	if (id == FN_LEFT || id == FN_RIGHT || id == FN_MID || id == FN_REPT)
		if (!optional_number(e, a, n, 1, out, &num)) return;
	if (id == FN_MID && !numeric(e, a[2], out, &length)) return;
	if (id == FN_SUBSTITUTE) {
		if (!get_text(e, a[2], out, z, sizeof z) || !optional_number(e, a, n, 3, out, &num)) return;
		if (num < 1) { vs_val_error(out, "#VALUE!"); return; }
	}
	if (num < 0 || length < 0 || (id == FN_MID && num < 1)) { vs_val_error(out, "#VALUE!"); return; }
	*out = (struct val){ .t = VC_TEXT };
	size_t used = 0;
	switch (id) {
	case FN_LEFT: case FN_RIGHT: case FN_MID: {
		size_t total = characters(x), count = num >= 256 ? 256 : (size_t)num, from = 0;
		if (id == FN_MID) { from = count - 1; count = length >= 256 ? 256 : (size_t)length; }
		if (id == FN_RIGHT) from = total > count ? total - count : 0;
		const char *p = x;
		for (size_t i = 0; i < from && *p; i++) p = next_char(p);
		const char *end = p;
		for (size_t i = 0; i < count && *end; i++) end = next_char(end);
		append(out, &used, p, (size_t)(end - p));
		break; }
	case FN_REPT:
		if (!*x) break;
		if (trunc(num) > (double)((sizeof out->s - 1) / strlen(x))) { vs_val_error(out, "#VALUE!"); break; }
		for (int i = 0; i < (int)num; i++) append(out, &used, x, strlen(x));
		break;
	case FN_SUBSTITUTE: {
		size_t q = strlen(y), replacement = strlen(z);
		int hit = 0;
		const char *p = x, *at;
		while (q && (at = strstr(p, y))) {
			hit++;
			int use = n == 3 || (!a[3].ref && a[3].value.t == VC_EMPTY) || hit == trunc(num);
			if (!append(out, &used, p, (size_t)(at - p)) ||
			    !append(out, &used, use ? z : at, use ? replacement : q)) {
				vs_val_error(out, "#VALUE!"); return;
			}
			p = at + q;
		}
		if (!append(out, &used, p, strlen(p))) vs_val_error(out, "#VALUE!");
		break; }
	case FN_TRIM: {
		int space = 0;
		for (const char *p = x; *p; p++) {
			if (*p == ' ') { space = used != 0; continue; }
			if (space) out->s[used++] = ' ';
			space = 0;
			out->s[used++] = *p;
		}
		break; }
	case FN_CLEAN: case FN_LOWER: case FN_UPPER:
		for (const unsigned char *p = (const unsigned char *)x; *p; p++) {
			if (id == FN_CLEAN && *p < 32) continue;
			out->s[used++] = (char)(id == FN_LOWER ? lower(*p) :
			                        id == FN_UPPER && *p >= 'a' && *p <= 'z' ? *p - ('a' - 'A') : *p);
		}
		break;
	default: vs_val_error(out, "#NAME?"); break;
	}
}

enum criterion_op { EQ, NE, LT, LE, GT, GE };
struct criterion { struct val key; enum criterion_op op; int wild; };

static struct criterion criterion_of(struct val v)
{
	struct criterion c = { .key = v, .op = EQ };
	if (v.t == VC_EMPTY) vs_val_number(&c.key, 0);
	if (v.t != VC_TEXT) return c;
	const char *p = v.s;
	if (*p == '<') {
		p++;
		if (*p == '=') { c.op = LE; p++; } else if (*p == '>') { c.op = NE; p++; }
		else c.op = LT;
	} else if (*p == '>') {
		p++;
		if (*p == '=') { c.op = GE; p++; } else c.op = GT;
	} else if (*p == '=') p++;
	if (*p && !strpbrk(p, "*?~")) {
		struct val number = { .t = VC_TEXT };
		snprintf(number.s, sizeof number.s, "%s", p);
		double x;
		if (!vs_val_to_num(&number, &x)) { vs_val_number(&c.key, x); return c; }
		if (!strcasecmp(p, "TRUE") || !strcasecmp(p, "FALSE")) {
			boolean(&c.key, !strcasecmp(p, "TRUE"));
			return c;
		}
	}
	c.wild = strpbrk(p, "*?~") != NULL;
	snprintf(c.key.s, sizeof c.key.s, "%s", p);
	return c;
}

static int compare_number(double a, double b) { return a < b ? -1 : a > b; }

static int criterion_matches(const struct criterion *c, const struct val *v)
{
	int order;
	if (c->key.t == VC_NUM) {
		if (v->t != VC_NUM || v->isbool != c->key.isbool) return c->op == NE && v->t != VC_ERR;
		order = compare_number(v->n, c->key.n);
	} else {
		if (v->t != VC_TEXT && v->t != VC_EMPTY) return c->op == NE && v->t != VC_ERR;
		const char *s = v->t == VC_EMPTY ? "" : v->s;
		if ((c->op == EQ || c->op == NE) && c->wild) {
			int match = v->t == VC_TEXT && wildcard(c->key.s, s, 0);
			return c->op == EQ ? match : !match;
		}
		order = strcasecmp(s, c->key.s);
	}
	switch (c->op) {
	case EQ: return order == 0; case NE: return order != 0;
	case LT: return order < 0; case LE: return order <= 0;
	case GT: return order > 0; case GE: return order >= 0;
	}
	return 0;
}

static void conditional(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	int count = id == FN_COUNTIF || id == FN_COUNTIFS;
	int avg = id == FN_AVERAGEIF || id == FN_AVERAGEIFS;
	int min = id == FN_MINIFS, max = id == FN_MAXIFS;
	int multi = id == FN_COUNTIFS || id == FN_SUMIFS || id == FN_AVERAGEIFS || min || max;
	int from = multi && !count;
	int pairs = multi ? (n - from) / 2 : 1;
	if (multi && (n - from) % 2) { vs_val_error(out, "#VALUE!"); return; }
	struct vs_arg amount = from ? a[0] : !multi && n == 3 ? a[2] : a[from];
	int nr = rows(a[from]), nc = cols(a[from]);
	if (!amount.ref || nr * nc > 200000) { vs_val_error(out, "#VALUE!"); return; }
	if (multi && (rows(amount) != nr || cols(amount) != nc)) { vs_val_error(out, "#VALUE!"); return; }
	if (amount.range.r0 + nr > VS_ROWS || amount.range.c0 + nc > VS_COLS) { vs_val_error(out, "#REF!"); return; }
	struct criterion criteria[pairs];
	for (int i = 0; i < pairs; i++) {
		struct vs_arg test = a[from + i * 2];
		if (!test.ref || rows(test) != nr || cols(test) != nc) { vs_val_error(out, "#VALUE!"); return; }
		struct val key = scalar(e, a[from + i * 2 + 1]);
		if (key.t == VC_ERR) { *out = key; return; }
		criteria[i] = criterion_of(key);
	}
	double sum = 0, least = 0, most = 0;
	int matches = 0;
	for (int r = 0; r < nr; r++) {
		for (int c = 0; c < nc; c++) {
			int ok = 1;
			for (int i = 0; i < pairs; i++) {
				struct val x = get(e, &a[from + i * 2], r, c);
				if (is_cycle(&x)) { *out = x; return; }
				if (!criterion_matches(&criteria[i], &x)) { ok = 0; break; }
			}
			if (!ok) continue;
			if (count) { matches++; continue; }
			struct val x = get(e, &amount, r, c);
			if (x.t == VC_ERR) { *out = x; return; }
			if (x.t == VC_NUM && !x.isbool) {
				if (!matches || x.n < least) least = x.n;
				if (!matches || x.n > most) most = x.n;
				sum += x.n;
				matches++;
			}
		}
	}
	if (avg && !matches) vs_val_error(out, "#DIV/0!");
	else vs_val_number(out, count ? matches : avg ? sum / matches : min ? least : max ? most : sum);
}

static void sumproduct(const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	int nr = rows(a[0]), nc = cols(a[0]);
	if (nr * nc > 200000) { vs_val_error(out, "#REF!"); return; }
	for (int i = 1; i < n; i++) if (rows(a[i]) != nr || cols(a[i]) != nc) { vs_val_error(out, "#VALUE!"); return; }
	double sum = 0;
	for (int r = 0; r < nr; r++) for (int c = 0; c < nc; c++) {
		double product = 1;
		for (int i = 0; i < n; i++) {
			struct val x = get(e, &a[i], r, c);
			if (x.t == VC_ERR) { *out = x; return; }
			product *= x.t == VC_NUM && !x.isbool ? x.n : 0;
		}
		sum += product;
	}
	vs_val_number(out, sum);
}

/* Return only compatible comparisons, keeping numeric and text keys separate. */
static int compare(const struct val *a, const struct val *b, int *order)
{
	if (a->t != b->t) return 0;
	if (a->t == VC_TEXT) *order = strcasecmp(a->s, b->s);
	else if (a->t == VC_NUM && a->isbool == b->isbool) *order = compare_number(a->n, b->n);
	else if (a->t == VC_EMPTY) *order = 0;
	else return 0;
	return 1;
}

static int match_index(const struct vs_formula_env *e, struct val key, struct vs_arg data,
                       int vertical, int mode, int direction, int wild, int modern, struct val *error)
{
	int size = vertical ? rows(data) : cols(data), chosen = -1;
	if (!wild && (direction == 2 || direction == -2)) {
		int left = 0, right = size - 1, comparable = 1;
		while (left <= right) {
			int i = left + (right - left) / 2, cmp;
			struct val x = get(e, &data, vertical ? i : 0, vertical ? 0 : i);
			if (is_cycle(&x)) { *error = x; return -1; }
			if (!compare(&x, &key, &cmp)) { comparable = 0; break; }
			if (!cmp) return i;
			if ((cmp < 0 && mode < 0) || (cmp > 0 && mode > 0)) chosen = i;
			if ((cmp < 0) == (direction > 0)) left = i + 1;
			else right = i - 1;
		}
		if (comparable) return chosen;
		chosen = -1;
	}
	struct val best = { 0 };
	for (int j = 0; j < size; j++) {
		int i = direction < 0 ? size - j - 1 : j;
		struct val x = get(e, &data, vertical ? i : 0, vertical ? 0 : i);
		if (is_cycle(&x)) { *error = x; return -1; }
		int cmp;
		if (!compare(&x, &key, &cmp)) continue;
		if (wild && key.t == VC_TEXT) {
			if (wildcard(key.s, x.s, 0)) return i;
			continue;
		}
		if (!cmp && (!mode || modern)) return i;
		if ((mode < 0 && cmp <= 0) || (mode > 0 && cmp >= 0)) {
			int better = 0;
			if (chosen < 0 || (compare(&x, &best, &better) && (better == 0 ? !modern : (better < 0) != (mode < 0)))) {
				chosen = i; best = x;
			}
		}
	}
	return chosen;
}

static void lookup(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	if (id == FN_CHOOSE) {
		double index;
		if (!numeric(e, a[0], out, &index)) return;
		if (index < 1 || index >= n) vs_val_error(out, "#VALUE!");
		else *out = scalar(e, a[(int)index]);
		return;
	}
	if (id == FN_ROW || id == FN_COLUMN) {
		if (n && !a[0].ref) { vs_val_error(out, "#VALUE!"); return; }
		int i = id == FN_ROW ? (n ? a[0].range.r0 : e->row) : (n ? a[0].range.c0 : e->col);
		vs_val_number(out, i + 1);
		return;
	}
	if (id == FN_ROWS || id == FN_COLUMNS) { vs_val_number(out, id == FN_ROWS ? rows(a[0]) : cols(a[0])); return; }
	if (id == FN_INDEX) {
		double r, c = 1;
		if (!numeric(e, a[1], out, &r) || !optional_number(e, a, n, 2, out, &c)) return;
		if (!a[0].ref) { vs_val_error(out, "#VALUE!"); return; }
		if (n == 2 && rows(a[0]) == 1) { c = r; r = 1; }
		if (r < 1 || c < 1 || r >= (double)rows(a[0]) + 1 || c >= (double)cols(a[0]) + 1)
			vs_val_error(out, "#REF!");
		else *out = get(e, &a[0], (int)r - 1, (int)c - 1);
		return;
	}
	struct val key = scalar(e, a[0]);
	if (key.t == VC_ERR) { *out = key; return; }
	if (!a[1].ref) { vs_val_error(out, "#VALUE!"); return; }
	int vertical = id == FN_VLOOKUP || (id != FN_HLOOKUP && cols(a[1]) == 1);
	int modern = id == FN_XLOOKUP || id == FN_XMATCH;
	int vector = id == FN_MATCH || id == FN_LOOKUP || modern;
	int bad_vector = vector && rows(a[1]) > 1 && cols(a[1]) > 1;
	if (bad_vector) { vs_val_error(out, "#N/A"); return; }
	int mode, direction = 1, wild = 0, cross = 0;
	if (id == FN_MATCH) {
		double m = 1;
		if (!optional_number(e, a, n, 2, out, &m)) return;
		if (m < -1 || m > 1) { vs_val_error(out, "#VALUE!"); return; }
		mode = -(int)m; wild = mode == 0;
	} else if (id == FN_LOOKUP) {
		mode = -1;
		if (n == 3 && (!a[2].ref || rows(a[2]) * cols(a[2]) != rows(a[1]) * cols(a[1]) ||
		               (rows(a[2]) > 1 && cols(a[2]) > 1))) {
			vs_val_error(out, "#N/A"); return;
		}
	} else if (modern) {
		double m = 0, dir = 1;
		int match_arg = id == FN_XLOOKUP ? 4 : 2;
		if (!optional_number(e, a, n, match_arg, out, &m) || !optional_number(e, a, n, match_arg + 1, out, &dir)) return;
		if ((m != -1 && m != 0 && m != 1 && m != 2) || (fabs(dir) != 1 && fabs(dir) != 2)) {
			vs_val_error(out, "#VALUE!"); return;
		}
		mode = m == 2 ? 0 : (int)m;
		wild = m == 2;
		direction = (int)dir;
		if (id == FN_XLOOKUP && (!a[2].ref || rows(a[2]) != rows(a[1]) || cols(a[2]) != cols(a[1]))) {
			vs_val_error(out, "#VALUE!"); return;
		}
	} else {
		double i, approx = 1;
		if (!numeric(e, a[2], out, &i) || !optional_number(e, a, n, 3, out, &approx)) return;
		if (i < 1) { vs_val_error(out, "#VALUE!"); return; }
		if (i >= (double)(vertical ? cols(a[1]) : rows(a[1])) + 1) { vs_val_error(out, "#REF!"); return; }
		cross = (int)i - 1;
		mode = approx ? -1 : 0;
		wild = !approx;
	}
	struct val error = { 0 };
	int index = match_index(e, key, a[1], vertical, mode, direction, wild, modern, &error);
	if (index < 0) {
		if (error.t == VC_ERR) *out = error;
		else if (id == FN_XLOOKUP && n >= 4 && (a[3].ref || a[3].value.t != VC_EMPTY)) *out = scalar(e, a[3]);
		else vs_val_error(out, "#N/A");
	} else if (id == FN_MATCH || id == FN_XMATCH) vs_val_number(out, index + 1);
	else {
		int result = id == FN_XLOOKUP || (id == FN_LOOKUP && n == 3) ? 2 : 1;
		if (id == FN_LOOKUP) vertical = cols(a[result]) == 1;
		*out = get(e, &a[result], vertical ? index : cross, vertical ? cross : index);
		if (out->t == VC_EMPTY) vs_val_number(out, 0);
	}
}

/* The serial calendar includes Excel's fictitious 1900-02-29. */
static double real_to_serial(time_t seconds)
{
	double days = (double)seconds / 86400 + 25569;
	return days < 61 ? days - 1 : days;
}

static int serial_date(int serial, struct tm *out)
{
	if (serial == 60) {
		*out = (struct tm){ .tm_mday = 29, .tm_mon = 1 };
		return 1;
	}
	time_t seconds = (time_t)(serial - (serial < 60 ? 25568 : 25569)) * 86400;
	return gmtime_r(&seconds, out) != NULL;
}

static int weekday(int serial) { return (serial + 6) % 7; }

static void week_value(enum fn_id id, int serial, double type, struct val *out)
{
	if (!type) { vs_val_error(out, "#NUM!"); return; }
	int day = weekday(serial);
	if (id == FN_WEEKDAY && type == 3) { vs_val_number(out, (day + 6) % 7); return; }
	int iso = id != FN_WEEKDAY && type == 21;
	if (type != 1 && type != 2 && (type < 11 || type > 17 || type != trunc(type)) && !iso) {
		vs_val_error(out, "#NUM!"); return;
	}
	int start = type == 1 ? 0 : type == 2 || iso ? 1 : ((int)type - 10) % 7;
	if (id == FN_WEEKDAY) { vs_val_number(out, (day + 7 - start) % 7 + 1); return; }
	/* The Thursday determines the ISO week-year. */
	if (iso) serial += 3 - (day + 6) % 7;
	struct tm tm;
	if (!serial_date(serial, &tm)) { vs_val_error(out, "#NUM!"); return; }
	tm.tm_mon = 0; tm.tm_mday = 1;
	int jan1 = (int)real_to_serial(timegm(&tm));
	int offset = iso ? 0 : (weekday(jan1) + 7 - start) % 7;
	vs_val_number(out, (serial - jan1 + offset) / 7 + 1);
}

static void date_value(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	double x = 0, y = 0, z = 0;
	if (n && !numeric(e, a[0], out, &x)) return;
	if (id == FN_WEEKDAY || id == FN_WEEKNUM || id == FN_ISOWEEKNUM) {
		if (x < 1 || x >= 2958466) { vs_val_error(out, "#NUM!"); return; }
		double type = id == FN_ISOWEEKNUM ? 21 : 1;
		if (!optional_number(e, a, n, 1, out, &type)) return;
		week_value(id, (int)x, type, out);
		return;
	}
	if (n > 1 && !numeric(e, a[1], out, &y)) return;
	if (n > 2 && !numeric(e, a[2], out, &z)) return;
	if (id == FN_DATE) {
		if (x < 0 || x >= 10000 || fabs(y) > 120000 || fabs(z) > 3660000) { vs_val_error(out, "#NUM!"); return; }
		int year = (int)x;
		struct tm tm = { .tm_year = year >= 1900 ? year - 1900 : year, .tm_mon = (int)y - 1, .tm_mday = 1 };
		double d = real_to_serial(timegm(&tm)) + trunc(z) - 1;
		if (d < 0 || d > 2958465) vs_val_error(out, "#NUM!"); else vs_val_number(out, d);
		return;
	}
	if (id == FN_TIME) {
		double t = trunc(x) * 3600 + trunc(y) * 60 + trunc(z);
		if (t < 0 || x > 32767 || y > 32767 || z > 32767 || x < -32768 || y < -32768 || z < -32768)
			vs_val_error(out, "#NUM!");
		else vs_val_number(out, fmod(t, 86400) / 86400);
		return;
	}
	if (id == FN_TODAY || id == FN_NOW) {
		time_t now = time(NULL);
		struct tm tm;
		if (!localtime_r(&now, &tm)) { vs_val_error(out, "#NUM!"); return; }
		if (id == FN_TODAY) tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
		vs_val_number(out, real_to_serial(timegm(&tm)));
		return;
	}
	if (id == FN_EDATE || id == FN_EOMONTH) {
		struct tm tm;
		if (x < 1 || x >= 2958466 || fabs(y) > 120000 || !serial_date((int)x, &tm)) {
			vs_val_error(out, "#NUM!"); return;
		}
		int day = tm.tm_mday;
		tm.tm_mon += (int)y;
		tm.tm_mday = 1;
		double first = real_to_serial(timegm(&tm));
		tm.tm_mon++;
		double last = real_to_serial(timegm(&tm)) - 1;
		double result = id == FN_EOMONTH ? last : fmin(first + day - 1, last);
		if (result < 1 || result > 2958465) vs_val_error(out, "#NUM!");
		else vs_val_number(out, result);
		return;
	}
	if (x < 0 || x > 2958465.999999 || y < 0 || y > 2958465.999999) { vs_val_error(out, "#NUM!"); return; }
	if (id == FN_DAYS) { vs_val_number(out, trunc(x) - trunc(y)); return; }
	if (id == FN_HOUR || id == FN_MINUTE || id == FN_SECOND) {
		int seconds = (int)lround((x - floor(x)) * 86400) % 86400;
		vs_val_number(out, id == FN_HOUR ? seconds / 3600 : id == FN_MINUTE ? seconds / 60 % 60 : seconds % 60);
		return;
	}
	if (floor(x) == 0 || floor(x) == 60) {
		vs_val_number(out, id == FN_YEAR ? 1900 : id == FN_MONTH ? (x >= 60 ? 2 : 1) : (x >= 60 ? 29 : 0));
		return;
	}
	struct tm tm;
	if (!serial_date((int)x, &tm)) { vs_val_error(out, "#NUM!"); return; }
	vs_val_number(out, id == FN_YEAR ? tm.tm_year + 1900 : id == FN_MONTH ? tm.tm_mon + 1 : tm.tm_mday);
}

struct cashflow { double factor, discount, total; struct val error; };

static int cash_one(struct val *v, int ref, void *data)
{
	struct cashflow *flow = data;
	if (v->t == VC_ERR) { flow->error = *v; return 0; }
	if (v->t == VC_EMPTY || (ref && (v->t != VC_NUM || v->isbool))) return 1;
	double x;
	if (vs_val_to_num(v, &x)) { flow->error = *v; return 0; }
	flow->discount *= flow->factor;
	flow->total += x * flow->discount;
	return 1;
}

static void finance(enum fn_id id, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	double rate;
	if (!numeric(e, a[0], out, &rate)) return;
	if (id == FN_SLN || id == FN_RRI || id == FN_PDURATION) {
		double y, z;
		if (!numeric(e, a[1], out, &y) || !numeric(e, a[2], out, &z)) return;
		if (id == FN_SLN) {
			if (!z) vs_val_error(out, "#DIV/0!");
			else vs_val_number(out, (rate - y) / z);
		} else if (rate <= 0 || y <= 0 || z <= 0) vs_val_error(out, "#NUM!");
		else {
			double ratio = log(z) - log(y);
			vs_val_number(out, id == FN_RRI ? expm1(ratio / rate) : ratio / log1p(rate));
		}
		return;
	}
	if (id == FN_NPV) {
		if (rate == -1) { vs_val_error(out, "#DIV/0!"); return; }
		struct cashflow f = { .factor = 1 / (1 + rate), .discount = 1 };
		int rc = walk(e, a + 1, n - 1, cash_one, &f);
		if (rc < 0) vs_val_error(out, "#REF!");
		else if (!rc) *out = f.error;
		else vs_val_number(out, f.total);
		return;
	}
	double periods, amount, other = 0, type = 0;
	if (!numeric(e, a[1], out, &periods) || !numeric(e, a[2], out, &amount) ||
	    !optional_number(e, a, n, 3, out, &other) || !optional_number(e, a, n, 4, out, &type)) return;
	if (rate <= -1 || (type != 0 && type != 1)) { vs_val_error(out, "#NUM!"); return; }
	double power = exp(periods * log1p(rate));
	double annuity = rate ? expm1(periods * log1p(rate)) / rate * (1 + rate * type) : periods;
	if ((id == FN_PMT && annuity == 0) || (id == FN_PV && power == 0)) { vs_val_error(out, "#DIV/0!"); return; }
	vs_val_number(out, id == FN_FV ? -(other * power + amount * annuity) :
	                   id == FN_PV ? -(other + amount * annuity) / power : -(other + amount * power) / annuity);
}

void vs_function_eval(const struct vs_function *fn, const struct vs_formula_env *e, const struct vs_arg *a, int n, struct val *out)
{
	enum fn_id id = fn_id(fn);
	if ((int)id < 0) { vs_val_error(out, "#NAME?"); return; }
	if (n < functions[id].min || n > functions[id].max) { vs_val_error(out, "#VALUE!"); return; }
	int lazy = id == FN_IF || id == FN_IFERROR || id == FN_IFNA || id == FN_IFS || id == FN_SWITCH || id == FN_CHOOSE;
	if (!lazy && id != FN_ISREF)
		for (int i = 0; i < n; i++) if (a[i].ref && !valid(a[i].range)) { vs_val_error(out, "#REF!"); return; }
	switch (id) {
	case FN_SUMIF: case FN_SUMIFS: case FN_COUNTIF: case FN_COUNTIFS: case FN_AVERAGEIF: case FN_AVERAGEIFS:
	case FN_MINIFS: case FN_MAXIFS:
		conditional(id, e, a, n, out);
		return;
	case FN_SUMPRODUCT: sumproduct(e, a, n, out); return;
	case FN_SUM: case FN_SUMSQ: case FN_PRODUCT:
		aggregate(id, e, a, n, out);
		return;
	default: break;
	}
	switch (fn->category) {
	case VS_MATH: math_scalar(id, e, a, n, out); break;
	case VS_STATS:
		if (id == FN_COUNTBLANK && !a[0].ref) { vs_val_error(out, "#VALUE!"); break; }
		aggregate(id, e, a, n, out); break;
	case VS_LOGIC: logic(id, e, a, n, out); break;
	case VS_TEXT:
		if (id == FN_CONCAT || id == FN_CONCATENATE || id == FN_TEXTJOIN) text_join(id, e, a, n, out);
		else text_scalar(id, e, a, n, out);
		break;
	case VS_LOOKUP: lookup(id, e, a, n, out); break;
	case VS_DATE: date_value(id, e, a, n, out); break;
	case VS_INFO: info(id, e, a, out); break;
	case VS_FINANCE: finance(id, e, a, n, out); break;
	}
}
