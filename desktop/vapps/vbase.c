/* vbase: see vbase.h. Every record has room for VB_MAX_FIELDS values, so adding a field never moves records. */
#define _GNU_SOURCE
#include "vbase.h"
#include "vzip.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *const vb_type_name[VT_COUNT] = { "Text", "Number", "Date", "Yes/No", "Choice" };
const char *const vb_op_name[VO_COUNT] = { "contains", "is", "more than", "less than" };

static void cp(char *d, size_t n, const char *s) { snprintf(d, n, "%s", s ? s : ""); }

static void table_clear(struct vb_table *t)
{
	for (int i = 0; i < t->nrec; i++) {
		for (int k = 0; k < VB_MAX_FIELDS; k++) free(t->rec[i][k]);
		free(t->rec[i]);
	}
	free(t->rec);
	memset(t, 0, sizeof *t);
}

void vb_free(struct vbase *b)
{
	if (!b) return;
	for (int i = 0; i < b->nt; i++) table_clear(&b->t[i]);
	free(b);
}

int vb_add_field(struct vb_table *t, const char *name, int type)
{
	if (t->nf >= VB_MAX_FIELDS) return -1;
	struct vb_field *f = &t->f[t->nf];
	memset(f, 0, sizeof *f);
	cp(f->name, sizeof f->name, name);
	f->type = type >= 0 && type < VT_COUNT ? type : VT_TEXT;
	for (int i = 0; i < t->nrec; i++) { free(t->rec[i][t->nf]); t->rec[i][t->nf] = strdup(""); }
	return t->nf++;
}

int vb_add_table(struct vbase *b, const char *name)
{
	if (b->nt >= VB_MAX_TABLES) return -1;
	struct vb_table *t = &b->t[b->nt];
	memset(t, 0, sizeof *t);
	cp(t->name, sizeof t->name, name);
	return b->nt++;
}

struct vbase *vb_new(void)
{
	struct vbase *b = calloc(1, sizeof *b);
	if (!b) return NULL;
	int t = vb_add_table(b, "Table 1");
	vb_add_field(&b->t[t], "Name", VT_TEXT);
	return b;
}

void vb_del_table(struct vbase *b, int t)
{
	if (t < 0 || t >= b->nt) return;
	table_clear(&b->t[t]);
	memmove(&b->t[t], &b->t[t + 1], sizeof b->t[0] * (size_t)(b->nt - t - 1));
	memset(&b->t[--b->nt], 0, sizeof b->t[0]);
	for (int i = 0; i < b->nv; ) {
		if (b->v[i].table == t) { memmove(&b->v[i], &b->v[i + 1], sizeof b->v[0] * (size_t)(b->nv - i - 1)); b->nv--; continue; }
		if (b->v[i].table > t) b->v[i].table--;
		i++;
	}
}

void vb_del_field(struct vb_table *t, int k)
{
	if (k < 0 || k >= t->nf) return;
	for (int i = 0; i < t->nrec; i++) {
		free(t->rec[i][k]);
		memmove(&t->rec[i][k], &t->rec[i][k + 1], sizeof t->rec[i][0] * (size_t)(VB_MAX_FIELDS - k - 1));
		t->rec[i][VB_MAX_FIELDS - 1] = NULL;
	}
	memmove(&t->f[k], &t->f[k + 1], sizeof t->f[0] * (size_t)(t->nf - k - 1));
	t->nf--;
}

int vb_add_record(struct vb_table *t)
{
	if (t->nrec >= VB_MAX_RECORDS) return -1;
	if (t->nrec == t->cap) {
		int nc = t->cap ? t->cap * 2 : 64;
		char ***n = realloc(t->rec, sizeof *n * (size_t)nc);
		if (!n) return -1;
		t->rec = n;
		t->cap = nc;
	}
	char **r = calloc(VB_MAX_FIELDS, sizeof *r);
	if (!r) return -1;
	for (int k = 0; k < t->nf; k++) if (!(r[k] = strdup(t->f[k].defval))) { for (int j = 0; j < k; j++) free(r[j]); free(r); return -1; }
	t->rec[t->nrec] = r;
	return t->nrec++;
}

void vb_del_record(struct vb_table *t, int i)
{
	if (i < 0 || i >= t->nrec) return;
	for (int k = 0; k < VB_MAX_FIELDS; k++) free(t->rec[i][k]);
	free(t->rec[i]);
	memmove(&t->rec[i], &t->rec[i + 1], sizeof t->rec[0] * (size_t)(t->nrec - i - 1));
	t->nrec--;
}

int vb_set(struct vb_table *t, int i, int k, const char *value)
{
	if (i < 0 || i >= t->nrec || k < 0 || k >= t->nf) return -1;
	char *d = strndup(value ? value : "", VB_VALUE - 1);
	if (!d) return -1;
	for (char *q = d; *q; q++) if ((unsigned char)*q < 32) *q = ' ';
	free(t->rec[i][k]);
	t->rec[i][k] = d;
	return 0;
}

/* ---- types ---------------------------------------------------------------------------------------------------------------- */

static int days_in(int y, int m)
{
	static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : d[m - 1];
}

int vb_check(const struct vb_field *f, const char *typed, char *out, size_t n, char *err, size_t el)
{
	while (isspace((unsigned char)*typed)) typed++;
	char t[VB_VALUE];
	cp(t, sizeof t, typed);
	size_t l = strlen(t);
	while (l && isspace((unsigned char)t[l - 1])) t[--l] = 0;
	if (!t[0]) {
		if (f->required) { snprintf(err, el, "%s is required: it cannot be empty.", f->name); return -1; }
		cp(out, n, "");
		return 0;
	}
	switch (f->type) {
	case VT_NUMBER: {
		char b[128];
		size_t o = 0;
		for (const char *p = t; *p && o < sizeof b - 1; p++) if (*p != ',' && !((unsigned char)p[0] == 0xc2 && (unsigned char)p[1] == 0xa3 && p++)) b[o++] = *p;
		b[o] = 0;
		char *end;
		double v = strtod(b, &end);
		if (end == b || *end || !isfinite(v)) { snprintf(err, el, "%s needs a number.", f->name); return -1; }
		snprintf(out, n, "%.15g", v);
		return 0;
	}
	case VT_DATE: {
		int d, m, y;
		char c1;
		if (sscanf(t, "%d-%d-%d%c", &y, &m, &d, &c1) == 3 && y > 999) { }
		else if (sscanf(t, "%d/%d/%d%c", &d, &m, &y, &c1) == 3 || sscanf(t, "%d.%d.%d%c", &d, &m, &y, &c1) == 3) { if (y < 100) y += 2000; }
		else { snprintf(err, el, "%s needs a date like 24/11/2026.", f->name); return -1; }
		if (y < 1 || y > 9999 || m < 1 || m > 12 || d < 1 || d > days_in(y, m)) { snprintf(err, el, "%s: there is no such day.", f->name); return -1; }
		snprintf(out, n, "%04d-%02d-%02d", y, m, d);
		return 0;
	}
	case VT_YESNO:
		if (!strcasecmp(t, "yes") || !strcasecmp(t, "y") || !strcmp(t, "1") || !strcasecmp(t, "true")) { cp(out, n, "1"); return 0; }
		if (!strcasecmp(t, "no") || !strcasecmp(t, "n") || !strcmp(t, "0") || !strcasecmp(t, "false")) { cp(out, n, "0"); return 0; }
		snprintf(err, el, "%s is Yes or No.", f->name);
		return -1;
	case VT_CHOICE: {
		char ch[512];
		cp(ch, sizeof ch, f->choices);
		char *sv = NULL;
		for (char *c = strtok_r(ch, ",", &sv); c; c = strtok_r(NULL, ",", &sv)) {
			while (isspace((unsigned char)*c)) c++;
			size_t cl = strlen(c);
			while (cl && isspace((unsigned char)c[cl - 1])) c[--cl] = 0;
			if (!strcasecmp(c, t)) { cp(out, n, c); return 0; }
		}
		snprintf(err, el, "%s is one of: %s.", f->name, f->choices[0] ? f->choices : "(no choices yet)");
		return -1;
	}
	}
	cp(out, n, t);
	return 0;
}

void vb_show(const struct vb_field *f, const char *v, char *out, size_t n)
{
	int y, m, d;
	if (!v || !v[0]) { cp(out, n, ""); return; }
	if (f->type == VT_DATE && sscanf(v, "%d-%d-%d", &y, &m, &d) == 3) snprintf(out, n, "%02d/%02d/%04d", d, m, y);
	else if (f->type == VT_YESNO) cp(out, n, v[0] == '1' ? "Yes" : "No");
	else cp(out, n, v);
}

int vb_set_type(struct vb_table *t, int k, int type)
{
	if (k < 0 || k >= t->nf || type < 0 || type >= VT_COUNT) return 0;
	struct vb_field nf = t->f[k];
	nf.type = type;
	int emptied = 0;
	for (int i = 0; i < t->nrec; i++) {
		char shown[VB_VALUE], val[VB_VALUE], err[200];
		vb_show(&t->f[k], t->rec[i][k], shown, sizeof shown);
		if (vb_check(&nf, shown, val, sizeof val, err, sizeof err)) { val[0] = 0; if (t->rec[i][k][0]) emptied++; }
		vb_set(t, i, k, val);
	}
	t->f[k].type = type;
	return emptied;
}

int vb_reshape(struct vb_table *t, const struct vb_field *nf, const int *orig, int n)
{
	if (n < 0 || n > VB_MAX_FIELDS) return -1;
	char ***nr = malloc(sizeof *nr * (size_t)(t->nrec ? t->nrec : 1));
	if (!nr) return -1;
	int emptied = 0, i;
	for (i = 0; i < t->nrec; i++) {
		nr[i] = calloc(VB_MAX_FIELDS, sizeof *nr[i]);
		if (!nr[i]) break;
		for (int k = 0; k < n; k++) {
			char val[VB_VALUE] = "";
			int o = orig[k];
			if (o >= 0 && o < t->nf && t->rec[i][o][0]) {
				char shown[VB_VALUE], err[200];
				if (nf[k].type == t->f[o].type && (nf[k].type != VT_CHOICE || !strcmp(nf[k].choices, t->f[o].choices))) cp(val, sizeof val, t->rec[i][o]);
				else {
					vb_show(&t->f[o], t->rec[i][o], shown, sizeof shown);
					if (vb_check(&nf[k], shown, val, sizeof val, err, sizeof err)) { val[0] = 0; emptied++; }
				}
			}
			if (!(nr[i][k] = strdup(val))) { for (int j = 0; j < k; j++) free(nr[i][j]); free(nr[i]); nr[i] = NULL; break; }
		}
		if (!nr[i]) break;
	}
	if (i < t->nrec) {                                    /* out of memory: undo */
		for (int j = 0; j < i; j++) { for (int k = 0; k < n; k++) free(nr[j][k]); free(nr[j]); }
		free(nr);
		return -1;
	}
	for (i = 0; i < t->nrec; i++) {
		for (int k = 0; k < VB_MAX_FIELDS; k++) free(t->rec[i][k]);
		free(t->rec[i]);
		t->rec[i] = nr[i];
	}
	free(nr);
	memcpy(t->f, nf, sizeof *nf * (size_t)n);
	t->nf = n;
	return emptied;
}

/* ---- views ---------------------------------------------------------------------------------------------------------------- */

static const struct vb_table *q_t;
static int q_field, q_desc;

/* Order of two values of one field: numbers by size, the rest as text (dates are YYYY-MM-DD); empty last. */
static int value_cmp(const struct vb_field *f, const char *a, const char *b)
{
	if (!a[0] || !b[0]) return !a[0] - !b[0];
	if (f->type == VT_NUMBER) { double x = atof(a), y = atof(b); return x < y ? -1 : x > y; }
	return strcasecmp(a, b);
}

static int q_cmp(const void *x, const void *y)
{
	int i = *(const int *)x, j = *(const int *)y;
	const char *a = q_t->rec[i][q_field], *b = q_t->rec[j][q_field];
	int c = value_cmp(&q_t->f[q_field], a, b);
	if (q_desc && a[0] && b[0]) c = -c;
	return c ? c : (i < j ? -1 : i > j);
}

int vb_query(const struct vbase *b, const struct vb_view *v, int **idx)
{
	*idx = NULL;
	if (v->table < 0 || v->table >= b->nt) return 0;
	const struct vb_table *t = &b->t[v->table];
	int *out = malloc(sizeof *out * (size_t)(t->nrec ? t->nrec : 1)), n = 0;
	if (!out) return -1;
	char fv[VB_VALUE] = "", err[200];
	int cond = v->ffield >= 0 && v->ffield < t->nf && v->fval[0];
	if (cond && v->fop != VO_CONTAINS && vb_check(&t->f[v->ffield], v->fval, fv, sizeof fv, err, sizeof err)) cp(fv, sizeof fv, v->fval);
	for (int i = 0; i < t->nrec; i++) {
		if (v->search[0]) {
			int hit = 0;
			for (int k = 0; k < t->nf && !hit; k++) {
				char s[VB_VALUE];
				vb_show(&t->f[k], t->rec[i][k], s, sizeof s);
				if (strcasestr(s, v->search)) hit = 1;
			}
			if (!hit) continue;
		}
		if (cond) {
			const char *val = t->rec[i][v->ffield];
			const struct vb_field *f = &t->f[v->ffield];
			char s[VB_VALUE];
			int ok;
			vb_show(f, val, s, sizeof s);
			if (v->fop == VO_CONTAINS) ok = strcasestr(s, v->fval) != NULL;
			else if (v->fop == VO_IS) ok = !strcasecmp(val, fv) || !strcasecmp(s, v->fval);
			else { int c = value_cmp(f, val, fv); ok = val[0] && (v->fop == VO_MORE ? c > 0 : c < 0); }
			if (!ok) continue;
		}
		out[n++] = i;
	}
	if (v->sfield >= 0 && v->sfield < t->nf) {
		q_t = t; q_field = v->sfield; q_desc = v->sdesc;
		qsort(out, (size_t)n, sizeof *out, q_cmp);
	}
	*idx = out;
	return n;
}

/* ---- files ---------------------------------------------------------------------------------------------------------------- */
/* Text, one thing per line, the texts with \\, \t and \n escaped:
     VXB1
     table NAME
     field TYPE NAME<TAB>CHOICES[<TAB>DESCRIPTION<TAB>REQUIRED<TAB>DEFAULT]   (TYPE: text, number, date, yesno, choice;
                                              the last three came later: older files have none, newer ones still open in older apps) 
     record<TAB>VALUE<TAB>VALUE...           (one value per field, in normal form)
     view TABLE FFIELD FOP SFIELD SDESC<TAB>NAME<TAB>SEARCH<TAB>FVALUE */

static const char *const type_key[VT_COUNT] = { "text", "number", "date", "yesno", "choice" };

static void put_esc(struct vbuf *b, const char *t)
{
	for (; t && *t; t++) {
		if (*t == '\\') vbuf_puts(b, "\\\\");
		else if (*t == '\t') vbuf_puts(b, "\\t");
		else if (*t == '\n') vbuf_puts(b, "\\n");
		else vbuf_put(b, t, 1);
	}
}

static void unesc(char *t)
{
	char *o = t;
	for (; *t; t++) {
		if (*t == '\\' && t[1]) { t++; *o++ = *t == 't' ? '\t' : *t == 'n' ? '\n' : *t; }
		else *o++ = *t;
	}
	*o = 0;
}

char *vb_save(const struct vbase *b, size_t *n)
{
	struct vbuf o = { 0 };
	vbuf_puts(&o, "VXB1\n");
	for (int ti = 0; ti < b->nt; ti++) {
		const struct vb_table *t = &b->t[ti];
		vbuf_puts(&o, "table ");
		put_esc(&o, t->name);
		vbuf_puts(&o, "\n");
		for (int k = 0; k < t->nf; k++) {
			vbuf_printf(&o, "field %s ", type_key[t->f[k].type]);
			put_esc(&o, t->f[k].name);
			vbuf_puts(&o, "\t");
			put_esc(&o, t->f[k].choices);
			vbuf_puts(&o, "\t");
			put_esc(&o, t->f[k].desc);
			vbuf_printf(&o, "\t%d\t", t->f[k].required ? 1 : 0);
			put_esc(&o, t->f[k].defval);
			vbuf_puts(&o, "\n");
		}
		for (int i = 0; i < t->nrec; i++) {
			vbuf_puts(&o, "record");
			for (int k = 0; k < t->nf; k++) { vbuf_puts(&o, "\t"); put_esc(&o, t->rec[i][k]); }
			vbuf_puts(&o, "\n");
		}
	}
	for (int i = 0; i < b->nv; i++) {
		const struct vb_view *v = &b->v[i];
		vbuf_printf(&o, "view %d %d %d %d %d\t", v->table, v->ffield, v->fop, v->sfield, v->sdesc);
		put_esc(&o, v->name); vbuf_puts(&o, "\t");
		put_esc(&o, v->search); vbuf_puts(&o, "\t");
		put_esc(&o, v->fval); vbuf_puts(&o, "\n");
	}
	if (o.failed) { free(o.p); return NULL; }
	*n = o.len;
	return o.p;
}

int vb_load(struct vbase *b, const char *data, size_t n, char *err, size_t el)
{
	if (n < 5 || memcmp(data, "VXB1\n", 5)) { snprintf(err, el, "This is not a Database file (.vxb)."); return -1; }
	struct vbase *nb = calloc(1, sizeof *nb);
	char *copy = malloc(n + 1);
	if (!nb || !copy) { free(nb); free(copy); snprintf(err, el, "Out of memory."); return -1; }
	memcpy(copy, data, n);
	copy[n] = 0;
	int line = 1, bad = 0;
	struct vb_table *t = NULL;
	for (char *l = copy + 5, *next; l && *l && !bad; l = next) {
		next = strchr(l, '\n');
		if (next) *next++ = 0;
		line++;
		if (!strncmp(l, "table ", 6)) {
			unesc(l + 6);
			int ti = vb_add_table(nb, l + 6);
			if (ti < 0) { bad = line; break; }
			t = &nb->t[ti];
		} else if (!strncmp(l, "field ", 6) && t) {
			char *sp = strchr(l + 6, ' '), *tab = sp ? strchr(sp + 1, '\t') : NULL;
			if (!sp || !tab) { bad = line; break; }
			*sp = 0; *tab = 0;
			int type = -1;
			for (int k = 0; k < VT_COUNT; k++) if (!strcmp(l + 6, type_key[k])) type = k;
			char *more[3] = { NULL, NULL, NULL }, *q = tab + 1;     /* description, required, default (newer files) */
			for (int m = 0; m < 3; m++) { q = strchr(q, '\t'); if (!q) break; *q++ = 0; more[m] = q; }
			unesc(sp + 1); unesc(tab + 1);
			int k = type < 0 ? -1 : vb_add_field(t, sp + 1, type);
			if (k < 0) { bad = line; break; }
			cp(t->f[k].choices, sizeof t->f[k].choices, tab + 1);
			if (more[0]) { unesc(more[0]); cp(t->f[k].desc, sizeof t->f[k].desc, more[0]); }
			if (more[1]) t->f[k].required = more[1][0] == '1';
			if (more[2]) { unesc(more[2]); cp(t->f[k].defval, sizeof t->f[k].defval, more[2]); }
		} else if (!strncmp(l, "record", 6) && t && (l[6] == '\t' || !l[6])) {
			int i = vb_add_record(t);
			if (i < 0) { bad = line; break; }
			char *p = l + 6;
			for (int k = 0; k < t->nf && p && *p == '\t'; k++) {
				char *e = strchr(p + 1, '\t');
				if (e) *e = 0;
				unesc(p + 1);
				vb_set(t, i, k, p + 1);
				if (e) *e = '\t';
				p = e;
			}
		} else if (!strncmp(l, "view ", 5) && nb->nv < VB_MAX_VIEWS) {
			struct vb_view *v = &nb->v[nb->nv];
			memset(v, 0, sizeof *v);
			char *f[4] = { NULL }, *p = l;
			for (int k = 0; k < 4; k++) { p = strchr(p, '\t'); if (!p) break; *p++ = 0; f[k] = p; }
			if (sscanf(l, "view %d %d %d %d %d", &v->table, &v->ffield, &v->fop, &v->sfield, &v->sdesc) != 5 || !f[0]) { bad = line; break; }
			char *s1 = f[0], *s2 = f[1], *s3 = f[2];
			/* the tabs were cut in place: f[1] and f[2] already end where the next begins */
			unesc(s1); cp(v->name, sizeof v->name, s1);
			if (s2) { unesc(s2); cp(v->search, sizeof v->search, s2); }
			if (s3) { unesc(s3); cp(v->fval, sizeof v->fval, s3); }
			if (v->fop < 0 || v->fop >= VO_COUNT) v->fop = 0;
			nb->nv++;
		} else if (l[0]) bad = line;
	}
	free(copy);
	for (int i = 0; i < nb->nv && !bad; i++) if (nb->v[i].table < 0 || nb->v[i].table >= nb->nt) bad = -1;
	if (bad || !nb->nt) {
		vb_free(nb);
		if (bad > 0) snprintf(err, el, "Line %d of the file could not be read.", bad);
		else snprintf(err, el, "The file has no tables or a view of a missing table.");
		return -1;
	}
	for (int i = 0; i < b->nt; i++) table_clear(&b->t[i]);
	*b = *nb;
	free(nb);
	return 0;
}

static void csv_field(struct vbuf *o, const char *s)
{
	if (!strpbrk(s, ",\"\r\n") && s[0] != ' ') { vbuf_puts(o, s); return; }
	vbuf_puts(o, "\"");
	for (; *s; s++) { if (*s == '"') vbuf_puts(o, "\"\""); else vbuf_put(o, s, 1); }
	vbuf_puts(o, "\"");
}

char *vb_csv(const struct vbase *b, int ti, size_t *n)
{
	if (ti < 0 || ti >= b->nt) return NULL;
	const struct vb_table *t = &b->t[ti];
	struct vbuf o = { 0 };
	vbuf_puts(&o, "\xef\xbb\xbf");                     /* so Excel reads it as UTF-8 (£, accents) */
	for (int k = 0; k < t->nf; k++) { if (k) vbuf_puts(&o, ","); csv_field(&o, t->f[k].name); }
	vbuf_puts(&o, "\r\n");
	for (int i = 0; i < t->nrec; i++) {
		for (int k = 0; k < t->nf; k++) {
			char s[VB_VALUE];
			vb_show(&t->f[k], t->rec[i][k], s, sizeof s);
			if (k) vbuf_puts(&o, ",");
			csv_field(&o, s);
		}
		vbuf_puts(&o, "\r\n");
	}
	if (o.failed) { free(o.p); return NULL; }
	*n = o.len;
	return o.p;
}
