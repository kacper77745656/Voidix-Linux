/* Database (2026-11-24, maintainer: "making lightweight versions of microsofts spreadsheets/databases"; his choices: tables with
 * typed columns, forms, search / filter / sort with saved views; saved as .vxb, a table exported as .csv). One of Voidix's own
 * apps: trusted, runs as root like Writer. The data is vbase.c; the file dialogs and Open are vdocapp.c.
 *
 * Revised 2026-11-24 (maintainer: "the Database is nothing like Microsoft Access, I'd like it revised"; his choices: a close copy
 * of Access's look and layout, and a Design view for tables; no queries, relations, forms or reports designer yet; the field
 * properties "whatever": Description, Required, Default value).
 *
 * Slimmed 2026-11-24 (maintainer feedback: cluttered, inconsistent, white table; his choices: dark table like the rest, slim ribbon,
 * menu row and toolbar in one, narrower Navigation Pane): every colour is now a theme colour (C_*), no fixed light ones.
 *
 * The window, from the top: one toolbar row (File, Save / Undo / Redo | Datasheet, Form, Design | New, Delete | Filter, Sort,
 * Save view | New table); on the left the Navigation Pane
 * (the tables, and under them the saved views of the shown table); to its right a tab for each open table; the table itself;
 * under it the record navigator (|< < 2 of 10 > >| >*, Search); the status bar (the view's name, the file, the view buttons).
 *
 *   Datasheet: cells are edited in place (click a cell, then type, or double click, Enter, F2); the last row, marked *, is the
 *     new record; click a heading to sort by it; "Click to Add" adds a field in Design view; arrows and Tab move.
 *   Form: one record at a time, every change kept at once when it fits the field's type.
 *   Design: the table's name and its fields (name, type, description) and, for the selected field, Required, Default value and
 *     the choices; nothing changes in the table until it is saved (Save, or Save in the question when leaving the view).
 * Ctrl+Z / Y undo and redo, Ctrl+S / O / N save, open and new, Ctrl+F the search box.
 *
 *   vdatabase [--secs N] [FILE]       (for tests: VBASE_ROOT, VBASE_HOME, VBASE_DEBUG)
 */
#define _GNU_SOURCE
#include "vdocapp.h"
#include "vbase.h"
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static struct vwin *win;
static struct vui ui;
static struct vbase *db;
static long long quit_at;

#define NAV_W 208
#define TOOL_H LOOK_TOP                           /* the one toolbar row */
#define TAB_H 32
#define NAVBAR_H 34
#define ST_H 28
#define ROW_H 28
#define COL_W 170
#define RSW 28                              /* the record selector column of the datasheet */
#define DROW_H 30                           /* a row of Design view's field grid */
#define PROPS_H 214                         /* Design view's Field Properties */

static int s_(int n) { return n * win->scale; }
static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* where the table's own area is (physical px) */
static int doc_x(void) { return s_(NAV_W) + win->scale; }
static int doc_y(void) { return s_(TOOL_H + TAB_H); }
static int doc_w(void) { return win->w - doc_x(); }
static int doc_h(void) { return win->h - doc_y() - s_(ST_H); }

/* ---- state ------------------------------------------------------------------------------------------------------------- */

enum { M_DATA, M_FORM, M_DESIGN };

static struct vb_view cur;                  /* what is shown: the table and its search, condition and order */
static int cur_saved = -1;                  /* the saved view it came from, -1 "All records" */
static int *idx, nidx = -1;                 /* the records shown (indexes into the table), -1: to be worked out */
static int sel = -1;                        /* the selected record (index into the table) */
static int selc;                            /* the selected field of the datasheet */
static int mode;                            /* M_DATA, M_FORM, M_DESIGN */
static int scroll_px, hscroll_px;           /* datasheet scroll (physical px) */
static char search_buf[128];
static int search_fid = -1;                 /* the search box's widget number (for Ctrl+F) */
static long long last_click;
static int last_click_rec = -1, last_click_col = -1;

/* each open table is a tab; the working variables above belong to the shown one and are put back into it when leaving it */
struct tab { int table, mode, saved, sel, selc, scroll, hscroll; struct vb_view v; };
static struct tab *tabs;                    /* (grows as tabs open, 2026-12-06: was VB_MAX_TABLES of them always) */
static int ntabs, tabs_cap, atab = -1;

static int tabs_room(int n)
{
	struct tab *g = vk_grow(tabs, &tabs_cap, n, sizeof *tabs);
	if (!g) return 0;
	tabs = g;
	return 1;
}

/* the datasheet's cell being typed in */
static int editing, edit_rec, edit_col, edit_grace;
static char *edit_buf = vk_nothing;         /* (of the size it needs, up to VB_VALUE; given back when the typing ends) */
static size_t edit_cap;
static struct vui_rect edit_rect;

/* the form: what is typed, per field, for record form_loaded of table form_tab */
struct ffield { char *val; size_t cap; char err[160]; };   /* val: of the size it needs (vui_field_grow), up to VB_VALUE */
static struct ffield *ff;                   /* one for each field of the table (2026-12-06: was 32 x 1 KB always) */
static int ff_cap;
static int form_loaded = -1, form_tab = -1, form_cp = -1;
static unsigned version, form_version;      /* version goes up with every change of the data */

enum { P_NONE, P_MENU, P_FILTER, P_SORT, P_SAVEVIEW, P_DELREC, P_DELTAB, P_DROP, P_DSAVE };
static int popup;
static struct vui_rect pop_anchor;
static char fval_buf[128], view_name[VB_NAME];
static int pf_field, pf_op;

/* a list to pick from (the data type of a field, the choice of a cell) */
enum { DD_TYPE, DD_CHOICE, DD_COLTYPE };       /* DD_COLTYPE: a column's type, chosen from its heading in the datasheet */
static const char *dd_item[24];             /* the type names, or parts of dd_text (a copy of the field's choices) */
static char *dd_text;
static int dd_n, dd_cur, dd_kind, dd_a, dd_b;

/* Design view: a copy of the table's fields being changed */
static struct vb_field *ed_f;               /* (as many as the table has, 2026-12-06: was VB_MAX_FIELDS of them always) */
static int *ed_orig, ed_n, ed_cap, ed_sel, ed_top;

static int ed_room(int n)
{
	if (n <= ed_cap) return 1;
	int c1 = ed_cap, c2 = ed_cap;
	struct vb_field *f = vk_grow(ed_f, &c1, n, sizeof *ed_f);
	if (!f) return 0;
	ed_f = f;
	int *o = vk_grow(ed_orig, &c2, n, sizeof *ed_orig);
	if (!o) return 0;
	ed_orig = o;
	ed_cap = c1 < c2 ? c1 : c2;
	return 1;
}
static char tname_buf[VB_NAME];

/* what was asked while Design view had changes not saved: done after the answer */
enum { PA_MODE, PA_OPEN, PA_TAB, PA_CLOSE, PA_NEWTABLE };
static int pend_kind, pend_arg;

static struct vb_table *T(void) { return &db->t[cur.table]; }

static void requery(void) { nidx = -1; }

static void query(void)
{
	if (nidx >= 0) return;
	free(idx);
	idx = NULL;
	nidx = vb_query(db, &cur, &idx);
	if (nidx < 0) nidx = 0;
}

static int pos_of(int rec)                  /* where a record is in the shown list, -1 if not there */
{
	query();
	for (int i = 0; i < nidx; i++) if (idx[i] == rec) return i;
	return -1;
}

static void view_all(int table)
{
	memset(&cur, 0, sizeof cur);
	cur.table = table;
	cur.ffield = cur.sfield = -1;
	cur_saved = -1;
	search_buf[0] = 0;
	sel = -1;
	selc = 0;
	scroll_px = hscroll_px = 0;
	form_loaded = -1;
	editing = 0;
	requery();
}

/* ---- undo (the whole database in its file form before each change) ------------------------------------------------------ */

#define UNDO_MAX 60
static char *undo_s[UNDO_MAX], *redo_s[UNDO_MAX];
static size_t undo_n[UNDO_MAX], redo_n[UNDO_MAX];
static int nundo, nredo;

static void push(char **st, size_t *sn, int *n, char *d, size_t len)
{
	/* Keep the newest snapshot even if it alone exceeds the history budget. */
	size_t total = 0;
	for (int i = 0; i < *n; i++) total += sn[i];
	while (*n && (*n == UNDO_MAX || total + len > 32u * 1024 * 1024)) {
		total -= sn[0];
		free(st[0]);
		(*n)--;
		memmove(st, st + 1, sizeof *st * (size_t)*n);
		memmove(sn, sn + 1, sizeof *sn * (size_t)*n);
	}
	st[*n] = d; sn[*n] = len; (*n)++;
}

static void checkpoint(void)
{
	size_t n;
	char *d = vb_save(db, &n);
	if (!d) return;
	push(undo_s, undo_n, &nundo, d, n);
	for (int i = 0; i < nredo; i++) free(redo_s[i]);
	nredo = 0;
}

static void changed(void)
{
	version++;
	da.modified = 1;
	requery();
	da_update_title();
	vwin_redraw(win);
}

/* ---- tabs ---------------------------------------------------------------------------------------------------------------- */

static void open_design(void);

static void tab_store(void)
{
	if (atab < 0 || atab >= ntabs || atab >= tabs_cap) return;
	struct tab *t = &tabs[atab];
	t->table = cur.table; t->mode = mode; t->saved = cur_saved; t->sel = sel; t->selc = selc;
	t->scroll = scroll_px; t->hscroll = hscroll_px; t->v = cur;
}

static void tab_load(int i)
{
	atab = i;
	struct tab *t = &tabs[i];
	cur = t->v;
	cur.table = t->table;
	mode = t->mode;
	cur_saved = t->saved;
	sel = t->sel; selc = t->selc;
	scroll_px = t->scroll; hscroll_px = t->hscroll;
	snprintf(search_buf, sizeof search_buf, "%s", cur.search);
	editing = 0;
	vui_buf_free(&edit_buf, &edit_cap);
	form_loaded = -1;
	requery();
	if (mode == M_DESIGN) open_design();
}

static void do_open_table(int t)            /* its tab comes to the front (made if there is none) */
{
	tab_store();
	for (int i = 0; i < ntabs; i++) if (tabs[i].table == t) { tab_load(i); return; }
	if (ntabs >= VB_MAX_TABLES || !tabs_room(ntabs + 1)) return;
	view_all(t);
	mode = M_DATA;
	atab = ntabs++;
	tab_store();
}

static void do_switch_tab(int i) { if (i == atab || i < 0 || i >= ntabs) return; tab_store(); tab_load(i); }

static void do_close_tab(int i)
{
	if (ntabs <= 1 || i < 0 || i >= ntabs) return;
	tab_store();
	int keep = atab == i ? (i > 0 ? i - 1 : 0) : (atab > i ? atab - 1 : atab);
	memmove(&tabs[i], &tabs[i + 1], sizeof tabs[0] * (size_t)(ntabs - i - 1));
	ntabs--;
	atab = -1;
	tab_load(keep);
}

static void sanitize_view(struct vb_view *v)
{
	if (v->table < 0 || v->table >= db->nt) return;
	if (v->ffield >= db->t[v->table].nf) v->ffield = -1;
	if (v->sfield >= db->t[v->table].nf) v->sfield = -1;
}

/* the tables or the saved views changed in a way that moves their numbers (a table deleted, an undo, a file opened) */
static void tabs_settle(void)
{
	tab_store();
	int n = 0;
	for (int i = 0; i < ntabs; i++) {
		if (tabs[i].table < 0 || tabs[i].table >= db->nt) continue;
		if (i == atab) atab = n;
		tabs[n] = tabs[i];
		tabs[n].saved = -1;
		tabs[n].v.table = tabs[n].table;
		sanitize_view(&tabs[n].v);
		n++;
	}
	if (atab >= n || (n && atab < 0)) atab = n ? 0 : -1;
	ntabs = n;
	if (!ntabs) { view_all(0); mode = M_DATA; atab = 0; ntabs = 1; tab_store(); }
	tab_load(atab);
}

static void tab_table_deleted(int t)        /* after vb_del_table: the numbers above t came down */
{
	tab_store();
	for (int i = 0; i < ntabs; i++) {
		if (tabs[i].table > t) tabs[i].table--;
		else if (tabs[i].table == t) tabs[i].table = -1;
	}
	tabs_settle();
}

static void undo_redo(int redo)
{
	char **from = redo ? redo_s : undo_s, **to = redo ? undo_s : redo_s;
	size_t *fn = redo ? redo_n : undo_n, *tn = redo ? undo_n : redo_n;
	int *nf = redo ? &nredo : &nundo, *nt = redo ? &nundo : &nredo;
	if (!*nf) return;
	size_t n;
	char *now = vb_save(db, &n), err[100];
	if (!now) return;
	(*nf)--;
	if (vb_load(db, from[*nf], fn[*nf], err, sizeof err)) { free(now); (*nf)++; return; }
	free(from[*nf]);
	push(to, tn, nt, now, n);
	editing = 0;
	form_loaded = -1;
	form_cp = -1;
	tabs_settle();
	if (sel >= T()->nrec) sel = -1;
	if (selc >= T()->nf) selc = 0;
	changed();
}

/* ---- the form's typing ------------------------------------------------------------------------------------------------- */

static void form_load(int rec)
{
	struct vb_table *t = T();
	int had = ff_cap;
	struct ffield *g = vk_grow(ff, &ff_cap, t->nf, sizeof *ff);
	if (!g) { da_say("Out of memory."); return; }
	ff = g;
	for (int k = had; k < ff_cap; k++) ff[k] = (struct ffield){ .val = vk_nothing };
	for (int k = 0; k < t->nf; k++) {
		char v[VB_VALUE] = "";
		if (rec >= 0 && rec < t->nrec) vb_show(&t->f[k], t->rec[rec][k], v, sizeof v);
		vui_buf_set(&ff[k].val, &ff[k].cap, VB_VALUE, v);
		ff[k].err[0] = 0;
	}
	form_loaded = rec;
	form_tab = cur.table;
	form_version = version;
	form_cp = -1;
}

/* What was typed in field k: kept at once when it fits. */
static void form_apply(int k)
{
	struct vb_table *t = T();
	int rec = form_loaded;                                   /* the record the typing belongs to, never another one */
	if (rec < 0 || rec >= t->nrec || form_tab != cur.table || k >= t->nf || k >= ff_cap) return;
	char val[VB_VALUE];
	if (vb_check(&t->f[k], ff[k].val, val, sizeof val, ff[k].err, sizeof ff[k].err)) return;
	ff[k].err[0] = 0;
	if (!strcmp(val, t->rec[rec][k])) return;
	if (form_cp != rec) { checkpoint(); form_cp = rec; }     /* one undo step for a record's changes */
	vb_set(t, rec, k, val);
	changed();
	form_version = version;                                  /* (our own change: the buffers are right) */
}

/* ---- the datasheet's cell editing -------------------------------------------------------------------------------------- */

static void cancel_edit(void) { if (editing) { editing = 0; vui_buf_free(&edit_buf, &edit_cap); vui_focus(&ui, -1); vwin_redraw(win); } }

/* Keep what was typed in the cell. 1 = done (or nothing to do); 0 = it does not fit the field's type (the status line says so). */
static int commit_edit(void)
{
	if (!editing) return 1;
	struct vb_table *t = T();
	if (edit_rec == -1 && edit_col >= 0 && edit_col < t->nf) {       /* a column heading being renamed */
		editing = 0;
		vui_focus(&ui, -1);
		if (edit_buf[0] && strcmp(edit_buf, t->f[edit_col].name)) {
			checkpoint();
			snprintf(t->f[edit_col].name, sizeof t->f[edit_col].name, "%.*s", (int)sizeof t->f[edit_col].name - 1, edit_buf);
			changed();
		}
		vui_buf_free(&edit_buf, &edit_cap);
		vwin_redraw(win);
		return 1;
	}
	if (edit_rec < 0 || edit_rec >= t->nrec || edit_col < 0 || edit_col >= t->nf) { editing = 0; vui_buf_free(&edit_buf, &edit_cap); return 1; }
	char val[VB_VALUE], err[160];
	if (vb_check(&t->f[edit_col], edit_buf, val, sizeof val, err, sizeof err)) { da_say("%s", err); return 0; }
	editing = 0;
	vui_buf_free(&edit_buf, &edit_cap);
	vui_focus(&ui, -1);
	if (strcmp(val, t->rec[edit_rec][edit_col])) { checkpoint(); vb_set(t, edit_rec, edit_col, val); changed(); }
	vwin_redraw(win);
	return 1;
}

static int data_h(void) { return doc_h() - s_(NAVBAR_H); }

static struct vui_rect cell_rect(int pos, int col)       /* where a cell of the shown datasheet is */
{
	int hh = s_(ROW_H + 2);
	return R(doc_x() + s_(RSW) - hscroll_px + col * s_(COL_W), doc_y() + hh + pos * s_(ROW_H) - scroll_px, s_(COL_W), s_(ROW_H));
}

static void show_cell(void)                 /* scroll so that the selected cell is on the screen */
{
	int p = pos_of(sel);
	int hh = s_(ROW_H + 2), rh = s_(ROW_H), area = data_h() - hh;
	if (p >= 0) {
		int top = p * rh;
		if (top < scroll_px) scroll_px = top;
		if (top + rh > scroll_px + area) scroll_px = top + rh - area;
	}
	int cw = s_(COL_W), vis = doc_w() - s_(RSW), l = selc * cw;
	if (l < hscroll_px) hscroll_px = l;
	if (l + cw > hscroll_px + vis) hscroll_px = l + cw - vis;
	if (hscroll_px < 0) hscroll_px = 0;
	if (scroll_px < 0) scroll_px = 0;
}

static void open_dropdown(int kind, int a, int b, struct vui_rect anchor);

static void start_edit(const char *init)
{
	struct vb_table *t = T();
	if (sel < 0 || sel >= t->nrec || selc < 0 || selc >= t->nf) return;
	const struct vb_field *f = &t->f[selc];
	if (f->type == VT_YESNO) {                               /* no typing: it turns over */
		if (init && strcmp(init, " ")) return;
		checkpoint();
		vb_set(t, sel, selc, t->rec[sel][selc][0] == '1' ? "0" : "1");
		changed();
		return;
	}
	if (f->type == VT_CHOICE && f->choices[0]) {             /* a list */
		int p = pos_of(sel);
		if (p >= 0) open_dropdown(DD_CHOICE, sel, selc, cell_rect(p, selc));
		return;
	}
	show_cell();
	editing = 1;
	edit_rec = sel;
	edit_col = selc;
	edit_grace = 1;
	if (init) vui_buf_set(&edit_buf, &edit_cap, VB_VALUE, init);
	else {
		char v[VB_VALUE];
		vb_show(f, t->rec[sel][selc], v, sizeof v);
		vui_buf_set(&edit_buf, &edit_cap, VB_VALUE, v);
	}
	vui_focus_next(&ui);
	vwin_redraw(win);
}

static int rename_fresh;                    /* a column just added: the heading starts empty, its name shown as a hint */

static void start_rename(int k, int fresh)             /* the column heading is typed in, in place (Access: no Design view needed) */
{
	struct vb_table *t = T();
	if (k < 0 || k >= t->nf) return;
	selc = k;
	show_cell();
	editing = 1;
	edit_rec = -1;
	edit_col = k;
	edit_grace = 1;
	rename_fresh = fresh;
	vui_buf_set(&edit_buf, &edit_cap, VB_VALUE, fresh ? "" : t->f[k].name);
	vwin_redraw(win);                       /* (the heading takes the focus when it is drawn: see datasheet()) */
}

/* ---- commands ----------------------------------------------------------------------------------------------------------- */

static void show_pos(int p)                 /* select the record at place p of the shown list */
{
	query();
	if (!nidx) return;
	if (p < 0) p = 0;
	if (p >= nidx) p = nidx - 1;
	sel = idx[p];
	form_loaded = -1;
	show_cell();
}

static void cmd_new_record(void)
{
	if (!commit_edit()) return;
	if (cur.search[0] || (cur.ffield >= 0 && cur.fval[0])) {  /* an empty record would not match: show them all */
		cur.search[0] = 0; search_buf[0] = 0; cur.ffield = -1; cur.fval[0] = 0;
		da_say("The search and filter were cleared to show the new record.");
	}
	checkpoint();
	int r = vb_add_record(T());
	if (r < 0) { da_message("Cannot add a record", "The table is full or memory ran out."); return; }
	sel = r;
	changed();
	query();
	show_cell();
	form_load(sel);
	form_cp = sel;
	if (mode == M_FORM) vui_focus_next(&ui);
}

static void cmd_del_record(void)
{
	if (sel < 0 || sel >= T()->nrec) return;
	cancel_edit();
	checkpoint();
	int p = pos_of(sel);
	vb_del_record(T(), sel);
	changed();
	query();
	sel = nidx ? idx[p >= nidx ? nidx - 1 : p < 0 ? 0 : p] : -1;
	form_loaded = -1;
	da_say("Record deleted (Ctrl+Z brings it back).");
}

static void cmd_new_table(void)
{
	char name[VB_NAME];
	for (int n = db->nt + 1; ; n++) {
		snprintf(name, sizeof name, "Table %d", n);
		int dup = 0;
		for (int i = 0; i < db->nt; i++) if (!strcasecmp(db->t[i].name, name)) dup = 1;
		if (!dup) break;
	}
	checkpoint();
	int t = vb_add_table(db, name);
	if (t < 0) { da_message("Cannot add a table", "A database can have %d tables at most.", VB_MAX_TABLES); return; }
	vb_add_field(&db->t[t], "Name", VT_TEXT);
	changed();
	do_open_table(t);
}

static void do_mode(int m)
{
	commit_edit();
	cancel_edit();
	mode = m;
	form_loaded = -1;
	if (m == M_DESIGN) open_design();
	else if (m == M_FORM && sel < 0) { query(); if (nidx) sel = idx[0]; }
	vwin_redraw(win);
}

/* ---- Design view -------------------------------------------------------------------------------------------------------- */

static void show_def(const struct vb_field *f, char *out, size_t n)      /* the default value as it is typed */
{
	vb_show(f, f->defval, out, n);
}

static void open_design(void)
{
	struct vb_table *t = T();
	if (!ed_room(t->nf)) { ed_n = 0; da_say("Out of memory."); return; }
	ed_n = t->nf;
	for (int k = 0; k < t->nf; k++) {
		ed_f[k] = t->f[k];
		show_def(&t->f[k], ed_f[k].defval, sizeof ed_f[k].defval);
		ed_orig[k] = k;
	}
	snprintf(tname_buf, sizeof tname_buf, "%s", t->name);
	if (ed_sel >= ed_n) ed_sel = ed_n - 1;
	if (ed_sel < 0) ed_sel = 0;
	ed_top = 0;
}

static int design_dirty(void)
{
	if (mode != M_DESIGN) return 0;
	struct vb_table *t = T();
	if (strcmp(tname_buf, t->name) || ed_n != t->nf) return 1;
	for (int k = 0; k < ed_n; k++) {
		const struct vb_field *a = &ed_f[k], *b = &t->f[k];
		char d[VB_NAME * 2];
		show_def(b, d, sizeof d);
		if (ed_orig[k] != k || a->type != b->type || a->required != b->required || strcmp(a->name, b->name) ||
		    strcmp(a->choices, b->choices) || strcmp(a->desc, b->desc) || strcmp(a->defval, d)) return 1;
	}
	return 0;
}

/* Put the changes into the table. 1 = done; 0 = a default value does not fit its field (a message says which). */
static int apply_design(void)
{
	struct vb_table *t = T();
	struct vb_field *nf = malloc((size_t)(ed_n ? ed_n : 1) * sizeof *nf);   /* (on the heap: 27 KB of stack before) */
	if (!nf) { da_message("Cannot change the fields", "Out of memory."); return 0; }
	for (int k = 0; k < ed_n; k++) {
		nf[k] = ed_f[k];
		if (!nf[k].name[0]) snprintf(nf[k].name, sizeof nf[k].name, "Field");
		if (nf[k].type != VT_CHOICE) nf[k].choices[0] = 0;
		if (nf[k].defval[0]) {
			struct vb_field probe = nf[k];
			char out[VB_VALUE], err[160];
			probe.required = 0;
			if (vb_check(&probe, nf[k].defval, out, sizeof out, err, sizeof err)) {
				ed_sel = k;
				da_message("The default value does not fit", "%s", err);
				free(nf);
				return 0;
			}
			snprintf(nf[k].defval, sizeof nf[k].defval, "%.127s", out);
		}
	}
	checkpoint();
	int em = vb_reshape(t, nf, ed_orig, ed_n);
	free(nf);
	if (em < 0) { da_message("Cannot change the fields", "Out of memory."); return 0; }
	snprintf(t->name, sizeof t->name, "%s", tname_buf[0] ? tname_buf : "Table");
	/* the views of this table follow their fields */
	for (int i = -1; i < db->nv; i++) {
		struct vb_view *v = i < 0 ? &cur : &db->v[i];
		if (v->table != cur.table) continue;
		int ff = -1, sf = -1;
		for (int k = 0; k < ed_n; k++) { if (ed_orig[k] == v->ffield && v->ffield >= 0) ff = k; if (ed_orig[k] == v->sfield && v->sfield >= 0) sf = k; }
		v->ffield = ff;
		v->sfield = sf;
	}
	if (selc >= t->nf) selc = 0;
	form_loaded = -1;
	open_design();
	changed();
	if (em) da_say("Table saved. %d value%s did not fit the new type and became empty (Ctrl+Z undoes it).", em, em == 1 ? "" : "s");
	else da_say("Table design saved.");
	return 1;
}

static void design_insert(int at)           /* a new field before row `at` (at == ed_n: at the end) */
{
	if (ed_n >= VB_MAX_FIELDS) { da_say("A table can have %d fields at most.", VB_MAX_FIELDS); return; }
	if (!ed_room(ed_n + 1)) { da_say("Out of memory."); return; }
	if (at < 0 || at > ed_n) at = ed_n;
	memmove(&ed_f[at + 1], &ed_f[at], sizeof ed_f[0] * (size_t)(ed_n - at));
	memmove(&ed_orig[at + 1], &ed_orig[at], sizeof ed_orig[0] * (size_t)(ed_n - at));
	memset(&ed_f[at], 0, sizeof ed_f[0]);
	snprintf(ed_f[at].name, sizeof ed_f[at].name, "Field %d", ed_n + 1);
	ed_orig[at] = -1;
	ed_n++;
	ed_sel = at;
	vui_focus(&ui, -1);
}

static void design_delete(int at)
{
	if (ed_n <= 1) { da_say("A table needs at least one field."); return; }
	if (at < 0 || at >= ed_n) return;
	memmove(&ed_f[at], &ed_f[at + 1], sizeof ed_f[0] * (size_t)(ed_n - at - 1));
	memmove(&ed_orig[at], &ed_orig[at + 1], sizeof ed_orig[0] * (size_t)(ed_n - at - 1));
	ed_n--;
	if (ed_sel >= ed_n) ed_sel = ed_n - 1;
	vui_focus(&ui, -1);
}

/* ---- asking before Design view's changes are lost ---------------------------------------------------------------------- */

static void run_pending(void)
{
	switch (pend_kind) {
	case PA_MODE: do_mode(pend_arg); break;
	case PA_OPEN: do_open_table(pend_arg); break;
	case PA_TAB: do_switch_tab(pend_arg); break;
	case PA_CLOSE: do_close_tab(pend_arg); break;
	case PA_NEWTABLE: cmd_new_table(); break;
	}
}

static void ask_design(int kind, int arg)
{
	pend_kind = kind;
	pend_arg = arg;
	popup = P_DSAVE;
	pop_anchor = R(win->w / 2 - s_(170), win->h / 3, s_(340), 0);
}

#define GUARD(kind, arg) do { if (design_dirty()) { ask_design(kind, arg); return; } } while (0)
static void go_mode(int m) { if (m == mode) return; if (mode == M_DESIGN) GUARD(PA_MODE, m); do_mode(m); }
static void go_open(int t) { if (mode == M_DESIGN && t != cur.table) GUARD(PA_OPEN, t); do_open_table(t); }
static void go_tab(int i) { if (i == atab) return; if (mode == M_DESIGN) GUARD(PA_TAB, i); do_switch_tab(i); }
static void go_close(int i) { if (i == atab && mode == M_DESIGN) GUARD(PA_CLOSE, i); do_close_tab(i); }
static void go_new_table(void) { if (mode == M_DESIGN) GUARD(PA_NEWTABLE, 0); cmd_new_table(); }

/* Save: in Design view with changes it saves the table's design (as Access does); otherwise the file. */
static void do_save(int as)
{
	commit_edit();
	if (mode == M_DESIGN && design_dirty()) { apply_design(); if (!as) return; }
	da_cmd_save(as);
}

/* ---- drawing ------------------------------------------------------------------------------------------------------------ */

static void label(struct vk_canvas *c, struct vui_rect r, const char *t, uint32_t col)
{
	int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), t);
	vk_text(c, ui.font, VK_REGULAR, s_(13), r.x + (r.w - tw) / 2, r.y, r.h, t, col, r.w);
}

static void open_popup(int p, struct vui_rect r) { popup = popup == p ? P_NONE : p; pop_anchor = r; }

static void frame(struct vk_canvas *c, int x, int y, int w, int h, int t, uint32_t col)
{
	vk_rrect(c, (float)x, (float)y, (float)w, (float)t, 0, col);
	vk_rrect(c, (float)x, (float)(y + h - t), (float)w, (float)t, 0, col);
	vk_rrect(c, (float)x, (float)y, (float)t, (float)h, 0, col);
	vk_rrect(c, (float)(x + w - t), (float)y, (float)t, (float)h, 0, col);
}

/* a thin divider between the toolbar's groups */
static int tsep(struct vk_canvas *c, int x)
{
	vk_rrect(c, (float)(x + s_(4)), (float)s_(10), (float)win->scale, (float)s_(TOOL_H - 20), 0, C_LINE);
	return x + s_(12);
}

/* a name cut to fit `maxw` px with an ellipsis, so a long table name never ends in the middle of a letter */
static const char *fit(const char *t, int weight, int px, int maxw, char *out, size_t n)
{
	if (vk_text_width(ui.font, weight, px, t) <= maxw) return t;
	size_t len = strlen(t);
	while (len > 1) {
		len--;
		while (len > 0 && ((unsigned char)t[len] & 0xC0) == 0x80) len--;
		snprintf(out, n, "%.*s\xe2\x80\xa6", (int)len, t);
		if (vk_text_width(ui.font, weight, px, out) <= maxw) return out;
	}
	return t;
}

/* a toolbar button: icon + name; moves x on; 1 when clicked. icon -1: a drawn right arrow (Redo) */
static int tbtn_i(struct vk_canvas *c, int *x, const char *lab, int icon, int kind, int enabled)
{
	int isz = s_(16), w = vk_text_width(ui.font, VK_REGULAR, s_(13), lab) + s_(34) + isz;
	struct vui_rect r = R(*x, s_(7), w, s_(TOOL_H - 14));
	int hit = vui_button(&ui, r, "", kind, enabled);
	uint32_t col = !enabled ? C_OFF : kind ? C_LIGHT : C_TEXT;
	int ix = r.x + s_(10), iy = r.y + (r.h - isz) / 2;
	if (icon >= 0) vk_icon(c, icon, ix, iy, isz, col);
	else {
		float cy = (float)(iy + isz / 2), t = (float)win->scale * 1.5f;
		vk_line(c, (float)ix + s_(2), cy, (float)(ix + isz - s_(2)), cy, t, col);
		vk_line(c, (float)(ix + isz - s_(2)), cy, (float)(ix + isz - s_(7)), cy - s_(5), t, col);
		vk_line(c, (float)(ix + isz - s_(2)), cy, (float)(ix + isz - s_(7)), cy + s_(5), t, col);
	}
	vk_text(c, ui.font, VK_REGULAR, s_(13), r.x + s_(14) + isz, r.y, r.h, lab, col, w);
	*x += w + s_(4);
	return hit;
}

/* One thin toolbar: File, Save / Undo / Redo | the three views | records | filter, sort, saved view | New table. */
static void toolbar(struct vk_canvas *c)
{
	int s = win->scale;
	vk_rrect(c, 0, 0, (float)c->w, (float)s_(TOOL_H), 0, C_PANEL);
	vk_rrect(c, 0, (float)(s_(TOOL_H) - s), (float)c->w, (float)s, 0, C_LINE);
	vui_top_row(&ui, R(0, 0, c->w, s_(TOOL_H)));       /* the window buttons; the row's free part moves the window */
	int x = s_(LOOK_DOTS_W - 4), design = mode == M_DESIGN, data = !design;
	{
		/* the three-dot menu: top right, as in every app (maintainer, 2026-11-24) */
		struct vui_rect fr = R(c->w - s_(TOOL_H - 4), s_(7), s_(TOOL_H - 14), s_(TOOL_H - 14));
		if (vui_kebab(&ui, fr, popup == P_MENU)) open_popup(P_MENU, fr);
	}
	int dirty = da.modified || design_dirty();
	if (tbtn_i(c, &x, "Save", VK_ICON_DOWNLOAD, dirty ? 1 : 0, dirty)) do_save(0);
	if (tbtn_i(c, &x, "Undo", VK_ICON_BACK, 0, nundo > 0)) undo_redo(0);
	if (tbtn_i(c, &x, "Redo", -1, 0, nredo > 0)) undo_redo(1);
	x = tsep(c, x);
	vk_rrect(c, (float)(x - s_(3)), (float)s_(5), (float)s_(290), (float)s_(TOOL_H - 10), (float)s_(8), C_BG);
	if (tbtn_i(c, &x, "Datasheet", VK_ICON_SHEET, mode == M_DATA, 1)) go_mode(M_DATA);
	if (tbtn_i(c, &x, "Form", VK_ICON_TEXT, mode == M_FORM, 1)) go_mode(M_FORM);
	if (tbtn_i(c, &x, "Design", VK_ICON_SETTINGS, mode == M_DESIGN, 1)) go_mode(M_DESIGN);
	x = tsep(c, x);
	if (design) {
		if (tbtn_i(c, &x, "Insert row", VK_ICON_PLUS, 0, 1)) design_insert(ed_sel);
		if (tbtn_i(c, &x, "Delete row", VK_ICON_TRASH, 0, ed_n > 1)) design_delete(ed_sel);
	} else {
		if (tbtn_i(c, &x, "New", VK_ICON_PLUS, 0, 1)) cmd_new_record();
		struct vui_rect dr = R(x, s_(7), s_(70), s_(TOOL_H - 14));
		if (tbtn_i(c, &x, "Delete", VK_ICON_TRASH, 0, sel >= 0)) { popup = P_DELREC; pop_anchor = dr; }
	}
	x = tsep(c, x);
	struct vui_rect r = R(x, s_(7), s_(70), s_(TOOL_H - 14));
	if (tbtn_i(c, &x, "Filter", VK_ICON_SEARCH, popup == P_FILTER || (cur.ffield >= 0 && cur.fval[0]), data)) {
		pf_field = cur.ffield >= 0 ? cur.ffield : 0;
		pf_op = cur.fop;
		snprintf(fval_buf, sizeof fval_buf, "%s", cur.fval);
		open_popup(P_FILTER, r);
	}
	r = R(x, s_(7), s_(70), s_(TOOL_H - 14));
	if (tbtn_i(c, &x, "Sort", VK_ICON_UP, popup == P_SORT || cur.sfield >= 0, data)) open_popup(P_SORT, r);
	r = R(x, s_(7), s_(90), s_(TOOL_H - 14));
	if (tbtn_i(c, &x, "Save view", VK_ICON_DATABASE, popup == P_SAVEVIEW, data)) {
		if (cur_saved >= 0) snprintf(view_name, sizeof view_name, "%s", db->v[cur_saved].name);
		else snprintf(view_name, sizeof view_name, "View %d", db->nv + 1);
		open_popup(P_SAVEVIEW, r);
		if (popup) vui_focus_next(&ui);
	}
	x = tsep(c, x);
	if (tbtn_i(c, &x, "New table", VK_ICON_SHEET, 0, db->nt < VB_MAX_TABLES)) go_new_table();
}

static void navpane(struct vk_canvas *c)
{
	int s = win->scale, w = s_(NAV_W), y0 = s_(TOOL_H);
	vk_rrect(c, 0, (float)y0, (float)w, (float)(c->h - y0), 0, C_PANEL);
	vk_rrect(c, (float)w, (float)y0, (float)s, (float)(c->h - y0), 0, C_LINE);
	int y = y0 + s_(8);
	vk_icon(c, VK_ICON_DATABASE, s_(12), y + s_(4), s_(18), C_TEXT2);
	vui_text(&ui, s_(38), y, s_(26), "All Tables", s_(14), C_TEXT, VK_SEMIBOLD, w - s_(50));
	y += s_(34);
	vk_rrect(c, (float)s_(8), (float)y, (float)(w - s_(16)), (float)s, 0, C_LINE);
	y += s_(8);
	vui_text(&ui, s_(16), y, s_(20), "TABLES", s_(11), C_TEXT2, VK_SEMIBOLD, w);
	y += s_(24);
	for (int i = 0; i < db->nt; i++) {
		struct vui_rect r = R(s_(8), y, w - s_(16), s_(32));
		struct vui_rect tx = R(r.x + r.w - s_(30), r.y + s_(5), s_(22), s_(22));
		int over_tx = vui_over(&ui, tx);
		int open = 0, active = i == cur.table;
		for (int k = 0; k < ntabs; k++) if (tabs[k].table == i) open = 1;
		if (vui_row(&ui, r, active, (float)s_(8)) && !over_tx) go_open(i);
		vk_icon(c, VK_ICON_SHEET, r.x + s_(8), r.y + s_(7), s_(18), active ? C_LIGHT : C_TEXT2);
		{ char fb[VB_NAME + 8]; int nwd = r.w - s_(80); vui_text(&ui, r.x + s_(34), r.y, r.h, fit(db->t[i].name, active || open ? VK_SEMIBOLD : VK_REGULAR, s_(14), nwd, fb, sizeof fb), s_(14), C_TEXT, active || open ? VK_SEMIBOLD : VK_REGULAR, nwd); }
		if (vui_over(&ui, r)) {
			if (vui_row(&ui, tx, 0, (float)s_(6))) {     /* delete this table (asks first) */
				if (i != cur.table) go_open(i);
				if (popup == P_NONE && i == cur.table) { popup = P_DELTAB; pop_anchor = tx; }
				return;
			}
			vk_icon(c, VK_ICON_CLOSE, tx.x + s_(3), tx.y + s_(3), s_(16), C_TEXT2);
		} else {
			char n[16];
			snprintf(n, sizeof n, "%d", db->t[i].nrec);
			int nw = vk_text_width(ui.font, VK_REGULAR, s_(12), n);
			vui_text(&ui, r.x + r.w - s_(10) - nw, r.y, r.h, n, s_(12), C_TEXT2, VK_REGULAR, s_(60));
		}
		y += s_(34);
	}
	y += s_(10);
	vk_rrect(c, (float)s_(8), (float)y, (float)(w - s_(16)), (float)s, 0, C_LINE);
	y += s_(8);
	vui_text(&ui, s_(16), y, s_(20), "VIEWS", s_(11), C_TEXT2, VK_SEMIBOLD, w);
	y += s_(24);
	int design = mode == M_DESIGN;
	struct vui_rect r = R(s_(8), y, w - s_(16), s_(30));
	if (design) vui_text(&ui, r.x + s_(12), r.y, r.h, "All records", s_(13), C_OFF, VK_REGULAR, r.w - s_(20));
	else {
		if (vui_row(&ui, r, cur_saved < 0, (float)s_(8))) { int t = cur.table; view_all(t); }
		vui_text(&ui, r.x + s_(12), r.y, r.h, "All records", s_(13), C_TEXT, cur_saved < 0 ? VK_SEMIBOLD : VK_REGULAR, r.w - s_(20));
	}
	y += s_(32);
	for (int i = 0; i < db->nv; i++) {
		if (db->v[i].table != cur.table) continue;
		r = R(s_(8), y, w - s_(16), s_(30));
		if (design) { vui_text(&ui, r.x + s_(12), r.y, r.h, db->v[i].name, s_(13), C_OFF, VK_REGULAR, r.w - s_(20)); y += s_(32); continue; }
		struct vui_rect x = R(r.x + r.w - s_(28), r.y + s_(4), s_(22), s_(22));
		int over_x = vui_over(&ui, x);
		if (vui_row(&ui, r, cur_saved == i, (float)s_(8)) && !over_x) {
			cur = db->v[i];
			cur_saved = i;
			snprintf(search_buf, sizeof search_buf, "%s", cur.search);
			sel = -1; scroll_px = 0; form_loaded = -1;
			requery();
		}
		{ char fb[VB_NAME + 8]; int nwd = r.w - s_(44); vui_text(&ui, r.x + s_(12), r.y, r.h, fit(db->v[i].name, cur_saved == i ? VK_SEMIBOLD : VK_REGULAR, s_(13), nwd, fb, sizeof fb), s_(13), C_TEXT, cur_saved == i ? VK_SEMIBOLD : VK_REGULAR, nwd); }
		if (vui_over(&ui, r)) {
			if (vui_row(&ui, x, 0, (float)s_(6))) {      /* forget this view */
				checkpoint();
				memmove(&db->v[i], &db->v[i + 1], sizeof db->v[0] * (size_t)(db->nv - i - 1));
				db->nv--;
				for (int k = 0; k < ntabs; k++) { if (tabs[k].saved == i) tabs[k].saved = -1; else if (tabs[k].saved > i) tabs[k].saved--; }
				if (cur_saved == i) cur_saved = -1; else if (cur_saved > i) cur_saved--;
				changed();
				return;
			}
			vk_icon(c, VK_ICON_CLOSE, x.x + s_(3), x.y + s_(3), s_(16), C_TEXT2);
		}
		y += s_(32);
	}
}

static void tabstrip(struct vk_canvas *c)
{
	int s = win->scale, x0 = doc_x(), y = s_(TOOL_H), h = s_(TAB_H);
	vk_rrect(c, (float)x0, (float)y, (float)(c->w - x0), (float)h, 0, C_PANEL);
	vk_rrect(c, (float)x0, (float)(y + h - s), (float)(c->w - x0), (float)s, 0, C_LINE);
	int x = x0 + s_(6);
	for (int i = 0; i < ntabs; i++) {
		const char *nm = db->t[tabs[i].table].name;
		int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), nm), w = tw + s_(34) + (ntabs > 1 ? s_(24) : 0);
		if (w < s_(110)) w = s_(110);
		if (w > s_(220)) w = s_(220);
		struct vui_rect r = R(x, y + s_(4), w, h - s_(4));
		int active = i == atab;
		if (active) { vk_rrect(c, (float)r.x, (float)r.y, (float)r.w, (float)r.h + s, 4.0f * s, C_BG); vk_rrect(c, (float)r.x, (float)r.y, (float)r.w, (float)(3 * s), 0, C_ACCENT); }
		struct vui_rect xr = R(r.x + r.w - s_(26), r.y + s_(6), s_(20), s_(20));
		int over_x = ntabs > 1 && vui_over(&ui, xr);
		if (vui_row(&ui, r, 0, (float)s_(4)) && !over_x) go_tab(i);
		vk_icon(c, VK_ICON_SHEET, r.x + s_(8), r.y + s_(8), s_(16), active ? C_LIGHT : C_TEXT2);
		vui_text(&ui, r.x + s_(30), r.y, r.h, nm, s_(13), C_TEXT, active ? VK_SEMIBOLD : VK_REGULAR, r.w - s_(62));
		if (ntabs > 1) {
			if (vui_over(&ui, r) || active) {
				if (vui_row(&ui, xr, 0, (float)s_(5))) { go_close(i); return; }
				vk_icon(c, VK_ICON_CLOSE, xr.x + s_(3), xr.y + s_(3), s_(14), C_TEXT2);
			}
		}
		x += w + s_(3);
	}
}

static void datasheet(struct vk_canvas *c, int x0, int y0, int W, int H)
{
	int s = win->scale;
	struct vb_table *t = T();
	query();
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)H, 0, C_BG);
	int rh = s_(ROW_H), cw = s_(COL_W), hh = s_(ROW_H + 2), rsw = s_(RSW);
	int rows = nidx + 1;                                           /* and the new record row */
	int total = rows * rh, maxs = total - (H - hh) > 0 ? total - (H - hh) : 0;
	int maxh = (t->nf + 1) * cw + rsw - W > 0 ? (t->nf + 1) * cw + rsw - W : 0;
	if (scroll_px > maxs) scroll_px = maxs;
	if (scroll_px < 0) scroll_px = 0;
	if (hscroll_px > maxh) hscroll_px = maxh;
	if (hscroll_px < 0) hscroll_px = 0;
	int first = scroll_px / rh;
	uint32_t grid = C_LINE;
	for (int i = first; i < rows; i++) {
		int y = y0 + hh + i * rh - scroll_px;
		if (y > y0 + H) break;
		int is_new = i == nidx, rec = is_new ? -1 : idx[i];
		if (!is_new && rec == sel) vk_rrect(c, (float)x0, (float)y, (float)W, (float)rh, 0, C_HOVER);
		for (int k = 0; k < t->nf + 1; k++) {
			int cx = x0 + rsw - hscroll_px + k * cw;
			if (cx > x0 + W) break;
			if (cx + cw <= x0 + rsw) continue;
			if (k < t->nf && !is_new) {
				char v[VB_VALUE];
				vb_show(&t->f[k], t->rec[rec][k], v, sizeof v);
				int num = t->f[k].type == VT_NUMBER;
				int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), v);
				if (tw > cw - s_(16)) tw = cw - s_(16);
				vk_text(c, ui.font, VK_REGULAR, s_(13), num ? cx + cw - s_(8) - tw : cx + s_(8), y, rh, v, C_TEXT, cw - s_(16));
			}
			vk_rrect(c, (float)(cx + cw - s), (float)y, (float)s, (float)rh, 0, grid);
		}
		vk_rrect(c, (float)x0, (float)(y + rh - s), (float)W, (float)s, 0, grid);
		/* the record selector */
		vk_rrect(c, (float)x0, (float)y, (float)rsw, (float)rh, 0, !is_new && rec == sel ? C_ACCENT : C_PANEL);
		vk_rrect(c, (float)(x0 + rsw - s), (float)y, (float)s, (float)rh, 0, C_BORDER);
		const char *mark = is_new ? "*" : rec == sel ? ">" : "";
		int mw = vk_text_width(ui.font, VK_SEMIBOLD, s_(13), mark);
		vk_text(c, ui.font, VK_SEMIBOLD, s_(13), x0 + (rsw - mw) / 2, y, rh, mark, C_TEXT, rsw);
		if (is_new && t->nf) vk_text(c, ui.font, VK_REGULAR, s_(13), x0 + rsw + s_(8) - hscroll_px, y, rh, "", C_OFF, cw);
	}
	/* empty grid lines below the last row, so the sheet is not half a void */
	for (int i = rows; ; i++) {
		int y = y0 + hh + i * rh - scroll_px;
		if (y > y0 + H) break;
		if (y + rh < y0 + hh) continue;
		for (int k = 0; k < t->nf + 1; k++) {
			int cx = x0 + rsw - hscroll_px + k * cw;
			if (cx > x0 + W) break;
			if (cx + cw <= x0 + rsw) continue;
			vk_rrect(c, (float)(cx + cw - s), (float)y, (float)s, (float)rh, 0, grid);
		}
		vk_rrect(c, (float)x0, (float)(y + rh - s), (float)W, (float)s, 0, grid);
		vk_rrect(c, (float)x0, (float)y, (float)rsw, (float)rh, 0, C_PANEL);
		vk_rrect(c, (float)(x0 + rsw - s), (float)y, (float)s, (float)rh, 0, C_BORDER);
	}
	/* the selected cell */
	int sp = sel >= 0 ? pos_of(sel) : -1;
	if (sp >= 0 && selc < t->nf) {
		struct vui_rect cr = cell_rect(sp, selc);
		if (cr.x + cr.w > x0 + rsw && cr.x < x0 + W && cr.y >= y0 + hh - 1 && cr.y < y0 + H) {
			int cx0 = cr.x < x0 + rsw ? x0 + rsw : cr.x;
			frame(c, cx0, cr.y, cr.x + cr.w - cx0 - (cr.x + cr.w > x0 + W ? cr.x + cr.w - x0 - W : 0), cr.h - s, 2 * s, C_ACCENT);
		}
	}
	/* a cell being typed in */
	if (editing && edit_rec >= 0) {
		int p = pos_of(edit_rec);
		if (p < 0 || edit_col >= t->nf) editing = 0;
		else {
			struct vui_rect cr = cell_rect(p, edit_col);
			edit_rect = cr;
			int r = vui_field_grow(&ui, cr, &edit_buf, &edit_cap, VB_VALUE, 0, "");
			frame(c, cr.x, cr.y, cr.w, cr.h - s, 2 * s, C_ACCENT);
			edit_grace = 0;
			if (r == 1) {
				if (commit_edit() && edit_col + 1 < t->nf && sel == edit_rec) { selc = edit_col + 1; show_cell(); }
			} else if (r == -1) cancel_edit();
		}
	}
	/* the headings: click to sort by that field (again: the other way, a third time: as entered) */
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)hh, 0, C_PANEL);
	for (int k = 0; k < t->nf + 1; k++) {
		int cx = x0 + rsw - hscroll_px + k * cw;
		if (cx > x0 + W) break;
		if (cx + cw <= x0 + rsw) continue;
		struct vui_rect r = R(cx, y0, cw, hh);
		if (k == t->nf) {
			if (t->nf < VB_MAX_FIELDS && vui_row(&ui, r, 0, 0)) {      /* a new column at once, its name typed in the heading */
				if (!commit_edit()) return;
				char nm[VB_NAME];
				snprintf(nm, sizeof nm, "Field %d", t->nf + 1);
				checkpoint();
				int nk = vb_add_field(t, nm, VT_TEXT);
				if (nk >= 0) { changed(); start_rename(nk, 1); }
				return;
			}
			vk_text(c, ui.font, VK_REGULAR, s_(13), cx + s_(8), y0, hh, "Click to Add", C_OFF, cw - s_(16));
			continue;
		}
		if (editing && edit_rec == -1 && edit_col == k) {          /* this heading is being renamed */
			edit_rect = r;
			if (edit_grace) vui_focus_next(&ui);
			int rr = vui_field_grow(&ui, r, &edit_buf, &edit_cap, VB_VALUE, 0, rename_fresh ? t->f[k].name : "");
			edit_grace = 0;
			if (rr == 1) commit_edit(); else if (rr == -1) cancel_edit();
			continue;
		}
		struct vui_rect ar = R(cx + cw - s_(28), y0, s_(28), hh);   /* the little arrow: the column's type */
		int over_ar = vui_over(&ui, ar);
		if (vui_row(&ui, r, 0, 0) && !over_ar) {                    /* click: the column; twice: rename it */
			long long now = vwin_now_ms();
			int dbl = now - last_click < 400 && last_click_rec == -2 && last_click_col == k;
			last_click = now; last_click_rec = -2; last_click_col = k;
			if (!commit_edit()) return;
			selc = k;
			if (dbl) { last_click = 0; start_rename(k, 0); return; }
			show_cell();
		}
		if (vui_row(&ui, ar, 0, (float)s_(4))) { if (!commit_edit()) return; selc = k; open_dropdown(DD_COLTYPE, k, 0, r); return; }
		vk_text(c, ui.font, VK_REGULAR, s_(11), ar.x + s_(8), y0, hh, "v", over_ar ? C_TEXT : C_OFF, s_(14));
		char h[96];
		snprintf(h, sizeof h, "%s%s", t->f[k].name, cur.sfield == k ? (cur.sdesc ? "  \xe2\x86\x93" : "  \xe2\x86\x91") : "");
		vk_text(c, ui.font, VK_SEMIBOLD, s_(13), cx + s_(8), y0, hh, h, C_TEXT, cw - s_(38));
		vk_rrect(c, (float)(cx + cw - s), (float)y0, (float)s, (float)hh, 0, C_LINE);
	}
	vk_rrect(c, (float)x0, (float)y0, (float)rsw, (float)hh, 0, C_PANEL);
	vk_rrect(c, (float)(x0 + rsw - s), (float)y0, (float)s, (float)hh, 0, C_BORDER);
	vk_rrect(c, (float)x0, (float)(y0 + hh - s), (float)W, (float)s, 0, C_BORDER);
}

static void form(struct vk_canvas *c, int x0, int y0, int W, int H)
{
	int s = win->scale;
	struct vb_table *t = T();
	query();
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)H, 0, C_BG);
	if (sel < 0 || sel >= t->nrec) {
		vui_text(&ui, x0 + s_(32), y0 + s_(32), s_(30), t->nrec ? "Pick a record in the datasheet, or press New." : "No records yet. Press New to add one.", s_(14), C_TEXT2, VK_REGULAR, W - s_(64));
		return;
	}
	if (form_loaded != sel || form_tab != cur.table || form_version != version) form_load(sel);
	int rec = sel;
	int cw = W - s_(64) > s_(640) ? s_(640) : W - s_(64), cx = x0 + s_(32), y = y0 + s_(20);
	vk_rrect_border(c, (float)cx, (float)y, (float)cw, (float)(t->nf * s_(72) + s_(16)), (float)s_(12), (float)s, C_TILE, C_BORDER);
	y += s_(8);
	for (int k = 0; k < t->nf && k < ff_cap; k++) {
		const struct vb_field *f = &t->f[k];
		vui_text(&ui, cx + s_(20), y, s_(24), f->name, s_(13), C_TEXT, VK_SEMIBOLD, s_(220));
		vui_text(&ui, cx + s_(20), y + s_(22), s_(20), f->required ? "Required" : vb_type_name[f->type], s_(11), C_TEXT2, VK_REGULAR, s_(220));
		int fx = cx + s_(240), fw = cw - s_(260);
		if (f->type == VT_YESNO) {
			int on = t->rec[rec][k][0] == '1';
			if (vui_toggle(&ui, fx, y + s_(8), on, 1)) { vui_buf_set(&ff[k].val, &ff[k].cap, VB_VALUE, on ? "No" : "Yes"); form_apply(k); }
			vui_text(&ui, fx + s_(56), y + s_(6), s_(28), t->rec[rec][k][0] ? (on ? "Yes" : "No") : "(empty)", s_(13), C_TEXT2, VK_REGULAR, s_(100));
		} else if (f->type == VT_CHOICE && f->choices[0]) {
			char ch[512];
			snprintf(ch, sizeof ch, "%s", f->choices);
			int bx = fx;
			char *sv = NULL;
			for (char *o = strtok_r(ch, ",", &sv); o; o = strtok_r(NULL, ",", &sv)) {
				while (*o == ' ') o++;
				int ow = vk_text_width(ui.font, VK_REGULAR, s_(13), o) + s_(24);
				if (bx + ow > fx + fw) break;
				int on = !strcasecmp(t->rec[rec][k], o);
				if (vui_button(&ui, R(bx, y + s_(4), ow, s_(32)), o, on ? 1 : 0, 1)) { vui_buf_set(&ff[k].val, &ff[k].cap, VB_VALUE, on ? "" : o); form_apply(k); }
				bx += ow + s_(6);
			}
		} else {
			char hint[40];
			snprintf(hint, sizeof hint, "%s", f->type == VT_DATE ? "e.g. 24/11/2026" : f->type == VT_NUMBER ? "a number" : f->type == VT_CHOICE ? "add choices in Design view" : "");
			vui_field_grow(&ui, R(fx, y + s_(2), fw, s_(36)), &ff[k].val, &ff[k].cap, VB_VALUE, 0, hint);
			form_apply(k);
		}
		if (ff[k].err[0]) vui_text(&ui, fx, y + s_(40), s_(20), ff[k].err, s_(11), C_DANGER, VK_REGULAR, fw);
		y += s_(72);
	}
}

static void design(struct vk_canvas *c, int x0, int y0, int W, int H)
{
	int s = win->scale;
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)H, 0, C_BG);
	/* the table's name */
	vui_text(&ui, x0 + s_(14), y0 + s_(8), s_(34), "Table name", s_(13), C_TEXT2, VK_REGULAR, s_(100));
	vui_field(&ui, R(x0 + s_(110), y0 + s_(8), s_(300), s_(34)), tname_buf, sizeof tname_buf, 0, "Name");
	/* the field grid */
	int rh = s_(DROW_H), top = y0 + s_(52), c1 = x0 + s_(RSW), c2 = c1 + s_(260), c3 = c2 + s_(150);
	int pt = y0 + H - s_(PROPS_H);                              /* where Field Properties begin */
	int vis = (pt - top - rh) / rh;
	if (vis < 1) vis = 1;
	int total = ed_n + (ed_n < VB_MAX_FIELDS ? 1 : 0);
	if (ed_top > total - vis) ed_top = total - vis;
	if (ed_top < 0) ed_top = 0;
	if (ed_sel < ed_top) ed_top = ed_sel;
	if (ed_sel >= ed_top + vis) ed_top = ed_sel - vis + 1;
	uint32_t grid = C_LINE;
	vk_rrect(c, (float)x0, (float)top, (float)W, (float)rh, 0, C_PANEL);
	vui_text(&ui, c1 + s_(8), top, rh, "Field Name", s_(13), C_TEXT, VK_SEMIBOLD, s_(240));
	vui_text(&ui, c2 + s_(8), top, rh, "Data Type", s_(13), C_TEXT, VK_SEMIBOLD, s_(130));
	vui_text(&ui, c3 + s_(8), top, rh, "Description (Optional)", s_(13), C_TEXT, VK_SEMIBOLD, W - (c3 - x0) - s_(16));
	vk_rrect(c, (float)x0, (float)(top + rh - s), (float)W, (float)s, 0, C_BORDER);
	for (int i = 0; i < vis && ed_top + i < total; i++) {
		int k = ed_top + i, y = top + rh + i * rh;
		int selrow = k == ed_sel;
		if (selrow && k < ed_n) vk_rrect(c, (float)x0, (float)y, (float)W, (float)rh, 0, C_HOVER);
		vk_rrect(c, (float)x0, (float)(y + rh - s), (float)W, (float)s, 0, grid);
		vk_rrect(c, (float)x0, (float)y, (float)s_(RSW), (float)rh, 0, selrow && k < ed_n ? C_ACCENT : C_PANEL);
		vk_rrect(c, (float)(c1 - s), (float)y, (float)s, (float)rh, 0, C_BORDER);
		vk_rrect(c, (float)(c2 - s), (float)y, (float)s, (float)rh, 0, grid);
		vk_rrect(c, (float)(c3 - s), (float)y, (float)s, (float)rh, 0, grid);
		if (k >= ed_n) {                                         /* the empty row: click to add a field */
			if (vui_row(&ui, R(c1, y, W - s_(RSW), rh), 0, 0)) { design_insert(ed_n); return; }
			vk_text(c, ui.font, VK_REGULAR, s_(13), c1 + s_(8), y, rh, "Click to add a field", C_OFF, s_(240));
			continue;
		}
		struct vb_field *f = &ed_f[k];
		if (vui_row(&ui, R(x0, y, s_(RSW), rh), 0, 0)) { ed_sel = k; vui_focus(&ui, -1); }
		if (selrow) vk_text(c, ui.font, VK_SEMIBOLD, s_(13), x0 + s_(9), y, rh, ">", C_TEXT, s_(RSW));
		if (selrow) {
			vui_field(&ui, R(c1 + s_(2), y + s_(1), s_(256), rh - s_(3)), f->name, sizeof f->name, 0, "Field name");
			vui_field(&ui, R(c3 + s_(2), y + s_(1), W - (c3 - x0) - s_(6), rh - s_(3)), f->desc, sizeof f->desc, 0, "");
		} else {
			if (vui_row(&ui, R(c1, y, s_(260), rh), 0, 0)) { ed_sel = k; vui_focus(&ui, -1); }
			if (vui_row(&ui, R(c3, y, W - (c3 - x0), rh), 0, 0)) { ed_sel = k; vui_focus(&ui, -1); }
			vk_text(c, ui.font, VK_REGULAR, s_(13), c1 + s_(8), y, rh, f->name, C_TEXT, s_(240));
			vk_text(c, ui.font, VK_REGULAR, s_(13), c3 + s_(8), y, rh, f->desc, C_TEXT2, W - (c3 - x0) - s_(16));
		}
		struct vui_rect tr = R(c2, y, s_(150), rh);
		if (vui_row(&ui, tr, 0, 0)) { ed_sel = k; vui_focus(&ui, -1); open_dropdown(DD_TYPE, k, 0, tr); }
		vk_text(c, ui.font, VK_REGULAR, s_(13), c2 + s_(8), y, rh, vb_type_name[f->type], C_TEXT, s_(110));
		vk_text(c, ui.font, VK_REGULAR, s_(11), c2 + s_(150) - s_(22), y, rh, "v", C_TEXT2, s_(14));
	}
	/* Field Properties of the selected field */
	vk_rrect(c, (float)x0, (float)pt, (float)W, (float)(H - (pt - y0)), 0, C_PANEL);
	vk_rrect(c, (float)x0, (float)pt, (float)W, (float)s, 0, C_LINE);
	vui_text(&ui, x0 + s_(14), pt + s_(8), s_(24), "Field Properties", s_(13), C_TEXT, VK_SEMIBOLD, s_(200));
	int ty = pt + s_(34);
	vk_rrect(c, (float)(x0 + s_(14)), (float)(ty + s_(24)), (float)(vk_text_width(ui.font, VK_SEMIBOLD, s_(12), "General") + s_(4)), (float)(2 * s), 0, C_ACCENT);
	vui_text(&ui, x0 + s_(14), ty, s_(24), "General", s_(12), C_TEXT2, VK_SEMIBOLD, s_(100));
	if (ed_sel >= 0 && ed_sel < ed_n) {
		struct vb_field *f = &ed_f[ed_sel];
		int ly = ty + s_(36), lx = x0 + s_(14), cx = x0 + s_(170);
		vui_text(&ui, lx, ly, s_(34), "Required", s_(13), C_TEXT, VK_REGULAR, s_(150));
		if (vui_toggle(&ui, cx, ly + s_(5), f->required, 1)) f->required = !f->required;
		vui_text(&ui, cx + s_(56), ly, s_(34), f->required ? "Yes" : "No", s_(13), C_TEXT2, VK_REGULAR, s_(60));
		ly += s_(42);
		vui_text(&ui, lx, ly, s_(34), "Default Value", s_(13), C_TEXT, VK_REGULAR, s_(150));
		vui_field(&ui, R(cx, ly, s_(300), s_(34)), f->defval, sizeof f->defval, 0, f->type == VT_DATE ? "e.g. 24/11/2026" : f->type == VT_YESNO ? "Yes or No" : "");
		ly += s_(42);
		vui_text(&ui, lx, ly, s_(34), "Choices", s_(13), f->type == VT_CHOICE ? C_TEXT : C_OFF, VK_REGULAR, s_(150));
		if (f->type == VT_CHOICE) vui_field(&ui, R(cx, ly, s_(300), s_(34)), f->choices, sizeof f->choices, 0, "Red, Green, Blue");
		else vui_text(&ui, cx, ly, s_(34), "only for the Choice data type", s_(12), C_OFF, VK_REGULAR, s_(300));
		int hx = cx + s_(330);
		if (W - (hx - x0) > s_(200)) {
			vui_text(&ui, hx, ty + s_(36), s_(24), "Required: the field cannot be left empty.", s_(12), C_TEXT2, VK_REGULAR, W - (hx - x0) - s_(14));
			vui_text(&ui, hx, ty + s_(60), s_(24), "Default Value: what a new record starts with.", s_(12), C_TEXT2, VK_REGULAR, W - (hx - x0) - s_(14));
			vui_text(&ui, hx, ty + s_(84), s_(24), "Changes are kept when you save the table.", s_(12), C_TEXT2, VK_REGULAR, W - (hx - x0) - s_(14));
		}
	}
}

static void navigator(struct vk_canvas *c, int x0, int y0, int W)
{
	int s = win->scale, h = s_(NAVBAR_H);
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)h, 0, C_PANEL);
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)s, 0, C_LINE);
	query();
	int p = sel >= 0 ? pos_of(sel) : -1, x = x0 + s_(10), y = y0 + s_(4), bh = h - s_(8), bw = s_(34);
	vui_text(&ui, x, y, bh, "Record:", s_(13), C_TEXT2, VK_REGULAR, s_(60));
	x += s_(64);
	if (vui_button(&ui, R(x, y, bw, bh), "|<", 0, nidx > 0 && p != 0)) show_pos(0);
	x += bw + s_(3);
	if (vui_button(&ui, R(x, y, bw, bh), "<", 0, nidx > 0 && p != 0)) show_pos(p < 0 ? 0 : p - 1);
	x += bw + s_(6);
	char pos[64];
	if (p >= 0) snprintf(pos, sizeof pos, "%d of %d", p + 1, nidx);
	else snprintf(pos, sizeof pos, "%s %d", sel >= 0 ? "not shown, of" : "of", nidx);
	int pw = s_(100);
	vk_rrect_border(c, (float)x, (float)y, (float)pw, (float)bh, (float)s_(6), (float)s, C_FIELD, C_BORDER);
	label(c, R(x, y, pw, bh), pos, C_TEXT);
	x += pw + s_(6);
	if (vui_button(&ui, R(x, y, bw, bh), ">", 0, nidx > 0 && (p < 0 || p + 1 < nidx))) show_pos(p + 1);
	x += bw + s_(3);
	if (vui_button(&ui, R(x, y, bw, bh), ">|", 0, nidx > 0 && p != nidx - 1)) show_pos(nidx - 1);
	x += bw + s_(3);
	if (vui_button(&ui, R(x, y, bw + s_(6), bh), ">*", 0, 1)) cmd_new_record();
	x += bw + s_(20);
	int filtered = cur.ffield >= 0 && cur.fval[0];
	const char *fl = filtered ? "Filtered" : "No Filter";
	int fw = vk_text_width(ui.font, filtered ? VK_SEMIBOLD : VK_REGULAR, s_(13), fl);
	vui_text(&ui, x, y, bh, fl, s_(13), filtered ? C_ACCENT : C_TEXT2, filtered ? VK_SEMIBOLD : VK_REGULAR, fw + s_(4));
	x += fw + s_(20);
	int sw = x0 + W - x - s_(10);
	if (sw > s_(300)) sw = s_(300);
	if (sw > s_(80)) {
		search_fid = ui.nid;
		vui_field(&ui, R(x, y, sw, bh), search_buf, sizeof search_buf, 0, "Search");
		if (strcmp(search_buf, cur.search)) { snprintf(cur.search, sizeof cur.search, "%s", search_buf); requery(); scroll_px = 0; }
	}
}

static void status_line(struct vk_canvas *c)
{
	int s = win->scale, y = win->h - s_(ST_H), x0 = doc_x();
	vk_rrect(c, (float)x0, (float)y, (float)c->w, (float)s_(ST_H), 0, C_PANEL);
	vk_rrect(c, (float)x0, (float)y, (float)c->w, (float)s, 0, C_LINE);
	static const char *const mname[3] = { "Datasheet View", "Form View", "Design View" };
	vk_text(c, ui.font, VK_SEMIBOLD, s_(12), x0 + s_(12), y, s_(ST_H), mname[mode], C_TEXT, s_(160));
	char left[400];
	if (da.status[0]) snprintf(left, sizeof left, "%s", da.status);
	else snprintf(left, sizeof left, "%s", da.file_path[0] ? da_base(da.file_path) : "New database");
	if (!da.status[0] && da.modified) {
		int lw = vk_text_width(ui.font, VK_REGULAR, s_(12), left);
		vk_circle(c, (float)(x0 + s_(190) + lw + s_(12)), (float)(y + s_(ST_H) / 2), (float)s_(3), C_ACCENT);
		vk_text(c, ui.font, VK_REGULAR, s_(12), x0 + s_(190) + lw + s_(22), y, s_(ST_H), "Unsaved", C_TEXT2, s_(80));
	}
	vk_text(c, ui.font, VK_REGULAR, s_(12), x0 + s_(190), y, s_(ST_H), left, C_TEXT2, c->w - x0 - s_(190) - s_(120));
	/* the view buttons, at the right as Access has them */
	static const int icons[3] = { VK_ICON_SHEET, VK_ICON_TEXT, VK_ICON_SETTINGS };
	for (int i = 0; i < 3; i++) {
		struct vui_rect r = R(c->w - s_(8) - (3 - i) * s_(34), y + s_(2), s_(32), s_(ST_H) - s_(4));
		if (vui_row(&ui, r, mode == i, (float)s_(5))) go_mode(i);
		vk_icon(c, icons[i], r.x + (r.w - s_(16)) / 2, r.y + (r.h - s_(16)) / 2, s_(16), mode == i ? C_LIGHT : C_TEXT2);
	}
}

/* ---- popups ------------------------------------------------------------------------------------------------------------- */

static void open_dropdown(int kind, int a, int b, struct vui_rect anchor)
{
	dd_kind = kind; dd_a = a; dd_b = b; dd_n = 0; dd_cur = 0;
	free(dd_text);
	dd_text = NULL;
	if (kind == DD_TYPE || kind == DD_COLTYPE) {
		for (int ty = 0; ty < VT_COUNT; ty++) dd_item[dd_n++] = vb_type_name[ty];
		dd_cur = kind == DD_COLTYPE ? T()->f[a].type : ed_f[a].type;
	} else {
		const struct vb_field *f = &T()->f[b];
		dd_item[dd_n++] = "(empty)";
		char *sv = NULL;
		if (!(dd_text = strdup(f->choices))) return;
		for (char *o = strtok_r(dd_text, ",", &sv); o && dd_n < 24; o = strtok_r(NULL, ",", &sv)) {
			while (*o == ' ') o++;
			size_t l = strlen(o);
			while (l && o[l - 1] == ' ') o[--l] = 0;
			if (!*o) continue;
			if (!strcasecmp(o, T()->rec[a][b])) dd_cur = dd_n;
			dd_item[dd_n++] = o;
		}
	}
	popup = P_DROP;
	pop_anchor = anchor;
}

static void pop_geom(int *px, int *py, int *pw, int *ph)
{
	int s = win->scale;
	struct vb_table *t = T();
	switch (popup) {
	case P_MENU: *pw = s_(290); *ph = 5 * s_(36) + s_(8); break;
	case P_FILTER: *pw = s_(360); *ph = s_(150) + ((t->nf + 2) / 3) * s_(36); break;
	case P_SORT: *pw = s_(260); *ph = (t->nf + 1) * s_(36) + s_(56); break;
	case P_SAVEVIEW: *pw = s_(300); *ph = s_(120); break;
	case P_DELREC: case P_DELTAB: *pw = s_(280); *ph = s_(100); break;
	case P_DROP: *pw = pop_anchor.w > s_(160) ? pop_anchor.w : s_(160); *ph = dd_n * s_(32) + s_(8); break;
	case P_DSAVE: *pw = s_(340); *ph = s_(124); break;
	default: *pw = *ph = 0;
	}
	*px = pop_anchor.x;
	*py = pop_anchor.y + pop_anchor.h + 4 * s;
	if (*px + *pw > win->w - 6 * s) *px = win->w - *pw - 6 * s;
	if (*px < 6 * s) *px = 6 * s;
	if (*py + *ph > win->h - 6 * s) *py = win->h - *ph - 6 * s;
}

static void draw_popup(struct vk_canvas *c)
{
	(void)c;
	if (popup == P_NONE) return;
	int s = win->scale, px, py, pw, ph;
	pop_geom(&px, &py, &pw, &ph);
	struct vb_table *t = T();
	vk_rrect_border(c, (float)px, (float)py, (float)pw, (float)ph, (float)(10 * s), (float)s, C_TILE, C_BORDER);
	int x = px + s_(14), y = py + s_(10), w = pw - s_(28);
	if (popup == P_MENU) {
		static const char *const items[5] = { "New", "Open...", "Save", "Save as...", "Export this table to CSV (.csv)..." };
		for (int i = 0; i < 5; i++) {
			struct vui_rect r = R(px + s_(4), py + s_(4) + i * s_(36), pw - s_(8), s_(36));
			if (vui_row(&ui, r, 0, (float)s_(6))) {
				popup = P_NONE;
				commit_edit();
				if (i == 0) da_launch("database", NULL);
				else if (i == 1) da_cmd_open();
				else if (i == 2) do_save(0);
				else if (i == 3) do_save(1);
				else da_cmd_export();
				return;
			}
			vui_text(&ui, r.x + s_(12), r.y, r.h, items[i], s_(14), C_TEXT, VK_REGULAR, r.w - s_(16));
		}
		return;
	}
	if (popup == P_DROP) {
		for (int i = 0; i < dd_n; i++) {
			struct vui_rect r = R(px + s_(4), py + s_(4) + i * s_(32), pw - s_(8), s_(32));
			if (vui_row(&ui, r, i == dd_cur, (float)s_(6))) {
				popup = P_NONE;
				if (dd_kind == DD_TYPE) { if (dd_a < ed_n) ed_f[dd_a].type = i; }
				else if (dd_kind == DD_COLTYPE) {
					struct vb_table *tt = T();
					if (dd_a < tt->nf && tt->f[dd_a].type != i) {
						checkpoint();
						int em = vb_set_type(tt, dd_a, i);
						changed();
						if (em > 0) da_say("%d value%s did not fit %s and became empty (Ctrl+Z undoes it).", em, em == 1 ? "" : "s", vb_type_name[i]);
					}
				}
				else {
					struct vb_table *tt = T();
					char val[VB_VALUE], err[160];
					if (dd_a < tt->nrec && dd_b < tt->nf) {
						if (vb_check(&tt->f[dd_b], i == 0 ? "" : dd_item[i], val, sizeof val, err, sizeof err)) da_say("%s", err);
						else if (strcmp(val, tt->rec[dd_a][dd_b])) { checkpoint(); vb_set(tt, dd_a, dd_b, val); changed(); }
					}
				}
				return;
			}
			vui_text(&ui, r.x + s_(12), r.y, r.h, dd_item[i], s_(14), C_TEXT, VK_REGULAR, r.w - s_(16));
		}
		return;
	}
	if (popup == P_FILTER) {
		vui_text(&ui, x, y, s_(22), "Show records where", s_(13), C_TEXT2, VK_REGULAR, w);
		y += s_(26);
		int bw = (w - 2 * s_(6)) / 3;
		for (int k = 0; k < t->nf; k++) {
			struct vui_rect r = R(x + (k % 3) * (bw + s_(6)), y + (k / 3) * s_(36), bw, s_(32));
			if (vui_button(&ui, r, t->f[k].name, pf_field == k ? 1 : 0, 1)) pf_field = k;
		}
		y += ((t->nf + 2) / 3) * s_(36) + s_(4);
		int ow = (w - 3 * s_(6)) / 4;
		for (int i = 0; i < VO_COUNT; i++) if (vui_button(&ui, R(x + i * (ow + s_(6)), y, ow, s_(30)), vb_op_name[i], pf_op == i ? 1 : 0, 1)) pf_op = i;
		y += s_(38);
		int r = vui_field(&ui, R(x, y, w - s_(170), s_(34)), fval_buf, sizeof fval_buf, 0, "Value");
		int apply = r == 1 || vui_button(&ui, R(x + w - s_(160), y, s_(76), s_(34)), "Apply", 1, 1);
		int clear = vui_button(&ui, R(x + w - s_(78), y, s_(78), s_(34)), "Clear", 0, cur.ffield >= 0);
		if (apply || clear) {
			cur.ffield = clear ? -1 : pf_field;
			cur.fop = pf_op;
			snprintf(cur.fval, sizeof cur.fval, "%s", clear ? "" : fval_buf);
			popup = P_NONE;
			vui_focus(&ui, -1);
			requery();
			scroll_px = 0;
		}
		return;
	}
	if (popup == P_SORT) {
		for (int k = -1; k < t->nf; k++) {
			struct vui_rect r = R(px + s_(4), py + s_(4) + (k + 1) * s_(36), pw - s_(8), s_(36));
			if (vui_row(&ui, r, cur.sfield == k, (float)s_(6))) { cur.sfield = k; requery(); }
			vui_text(&ui, r.x + s_(12), r.y, r.h, k < 0 ? "As entered" : t->f[k].name, s_(14), C_TEXT, VK_REGULAR, r.w - s_(16));
		}
		int by = py + ph - s_(44), bw = (w - s_(6)) / 2;
		if (vui_button(&ui, R(x, by, bw, s_(32)), "Up (A-Z, 1-9)", cur.sdesc ? 0 : 1, cur.sfield >= 0)) { cur.sdesc = 0; requery(); }
		if (vui_button(&ui, R(x + bw + s_(6), by, bw, s_(32)), "Down (Z-A, 9-1)", cur.sdesc ? 1 : 0, cur.sfield >= 0)) { cur.sdesc = 1; requery(); }
		return;
	}
	if (popup == P_SAVEVIEW) {
		vui_text(&ui, x, y, s_(22), "Save this search, filter and order as", s_(13), C_TEXT2, VK_REGULAR, w);
		int r = vui_field(&ui, R(x, y + s_(28), w, s_(34)), view_name, sizeof view_name, 0, "Name of the view");
		if (r == 1 || vui_button(&ui, R(x + w - s_(90), py + ph - s_(44), s_(90), s_(32)), "Save", 1, view_name[0] != 0)) {
			if (!view_name[0]) return;
			int at = -1;
			for (int i = 0; i < db->nv; i++) if (db->v[i].table == cur.table && !strcasecmp(db->v[i].name, view_name)) at = i;
			if (at < 0 && db->nv >= VB_MAX_VIEWS) { da_message("Cannot save the view", "A database can have %d views at most.", VB_MAX_VIEWS); return; }
			checkpoint();
			if (at < 0) at = db->nv++;
			db->v[at] = cur;
			snprintf(db->v[at].name, sizeof db->v[at].name, "%s", view_name);
			cur_saved = at;
			popup = P_NONE;
			vui_focus(&ui, -1);
			changed();
			da_say("View \"%s\" saved.", view_name);
		}
		if (r == -1) { popup = P_NONE; vui_focus(&ui, -1); }
		return;
	}
	if (popup == P_DELREC || popup == P_DELTAB) {
		vui_text(&ui, x, y, s_(24), popup == P_DELREC ? "Delete this record?" : "Delete the whole table?", s_(14), C_TEXT, VK_SEMIBOLD, w);
		int by = py + ph - s_(44);
		if (vui_button(&ui, R(x + w - s_(100), by, s_(100), s_(32)), "Delete", 2, 1)) {
			int which = popup;
			popup = P_NONE;
			if (which == P_DELREC) cmd_del_record();
			else {
				int dt = cur.table;
				cancel_edit();
				checkpoint();
				vb_del_table(db, dt);
				if (!db->nt) { int nt = vb_add_table(db, "Table 1"); vb_add_field(&db->t[nt], "Name", VT_TEXT); }
				tab_table_deleted(dt);
				changed();
			}
		}
		if (vui_button(&ui, R(x + w - s_(206), by, s_(100), s_(32)), "Cancel", 0, 1)) popup = P_NONE;
		return;
	}
	if (popup == P_DSAVE) {
		vui_text(&ui, x, y, s_(24), "Save changes to the design of this table?", s_(14), C_TEXT, VK_SEMIBOLD, w);
		vui_text(&ui, x, y + s_(26), s_(22), "A new data type can empty values that do not fit it.", s_(12), C_TEXT2, VK_REGULAR, w);
		int by = py + ph - s_(44), bw = (w - 2 * s_(6)) / 3;
		if (vui_button(&ui, R(x, by, bw, s_(32)), "Save", 1, 1)) { popup = P_NONE; if (apply_design()) run_pending(); }
		if (vui_button(&ui, R(x + bw + s_(6), by, bw, s_(32)), "Don't save", 2, 1)) { popup = P_NONE; run_pending(); }
		if (vui_button(&ui, R(x + 2 * (bw + s_(6)), by, bw, s_(32)), "Cancel", 0, 1)) popup = P_NONE;
	}
}

static int in_popup(int x, int y)
{
	int px, py, pw, ph;
	pop_geom(&px, &py, &pw, &ph);
	return x >= px && x < px + pw && y >= py && y < py + ph;
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	if (cur.table >= db->nt) tabs_settle();
	int smx = ui.mx, smy = ui.my, blocked = da_modal() || popup != P_NONE;
	if (blocked) ui.mx = ui.my = -1;
	int popup_before = popup;
	int mx = doc_x(), my = doc_y(), mw = doc_w();
	if (mode == M_DESIGN) design(c, mx, my, mw, doc_h());
	else {
		int dh = data_h();
		if (mode == M_FORM) form(c, mx, my, mw, dh);
		else datasheet(c, mx, my, mw, dh);
		navigator(c, mx, my + dh, mw);
	}
	navpane(c);
	tabstrip(c);
	toolbar(c);
	status_line(c);
	int opened_now = popup != popup_before;
	if (blocked) { ui.mx = smx; ui.my = smy; }
	if (!da_modal()) {
		int was = popup;
		draw_popup(c);
		if (was != P_NONE && popup == was && ui.press && !opened_now && !in_popup(ui.click_x, ui.click_y)) { popup = P_NONE; vui_focus(&ui, -1); }
	}
	da_draw_modal(c);
	vui_end(&ui);
	da_update_title();
	if (da.status_until) vwin_wake_sooner(win, da.status_until);
}

/* ---- input -------------------------------------------------------------------------------------------------------------- */

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	vui_pointer(&ui, what, x, y, button);
	/* (a move or the pointer leaving: vui asks for what changed; until 2026-12-06 every move redrew the whole window) */
	if (what == VW_PTR_MOVE || what == VW_PTR_LEAVE) return;
	if (da_modal() || popup != P_NONE || what != VW_PTR_DOWN || button != BTN_LEFT) { vwin_redraw(win); return; }
	if (editing && !(x >= edit_rect.x && x < edit_rect.x + edit_rect.w && y >= edit_rect.y && y < edit_rect.y + edit_rect.h)) {
		if (!commit_edit()) { vwin_redraw(win); return; }
	}
	if (mode != M_DATA) { vwin_redraw(win); return; }
	int gx = doc_x(), gy = doc_y() + s_(ROW_H + 2);
	if (x < gx || y < gy || y >= doc_y() + data_h()) { vwin_redraw(win); return; }
	if (editing) { vwin_redraw(win); return; }
	query();
	int i = (y - gy + scroll_px) / s_(ROW_H);
	int k = x < gx + s_(RSW) ? -1 : (x - gx - s_(RSW) + hscroll_px) / s_(COL_W);
	if (i < 0 || i > nidx || k >= T()->nf) { vwin_redraw(win); return; }
	if (i == nidx) {                                        /* the new record row */
		cmd_new_record();
		if (k >= 0) selc = k;
		show_cell();
		vwin_redraw(win);
		return;
	}
	int rec = idx[i];
	long long now = vwin_now_ms();
	int dbl = now - last_click < 400 && rec == last_click_rec && k == last_click_col;
	last_click = now;
	last_click_rec = rec;
	last_click_col = k;
	sel = rec;
	if (k >= 0) selc = k;
	show_cell();
	if (dbl && k >= 0) { last_click = 0; start_edit(NULL); }
	vwin_redraw(win);
}

static void on_scroll(struct vwin *w, int x, int y, int dy)
{
	(void)w; (void)x; (void)y;
	if (da_modal() || popup != P_NONE || mode == M_FORM) return;
	if (mode == M_DESIGN) { ed_top += dy > 0 ? 1 : -1; if (ed_top < 0) ed_top = 0; }
	else {
		scroll_px += dy * 2;
		if (scroll_px < 0) scroll_px = 0;
	}
	vwin_redraw(win);
}

static void utf8(uint32_t ch, char *out)
{
	if (ch < 0x80) { out[0] = (char)ch; out[1] = 0; }
	else if (ch < 0x800) { out[0] = (char)(0xc0 | ch >> 6); out[1] = (char)(0x80 | (ch & 63)); out[2] = 0; }
	else if (ch < 0x10000) { out[0] = (char)(0xe0 | ch >> 12); out[1] = (char)(0x80 | (ch >> 6 & 63)); out[2] = (char)(0x80 | (ch & 63)); out[3] = 0; }
	else { out[0] = (char)(0xf0 | ch >> 18); out[1] = (char)(0x80 | (ch >> 12 & 63)); out[2] = (char)(0x80 | (ch >> 6 & 63)); out[3] = (char)(0x80 | (ch & 63)); out[4] = 0; }
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	int ctrl = mods & VW_CTRL, shift = mods & VW_SHIFT;
	if (da.dbg) fprintf(stderr, "key %u ch %u mods %d focus %d\n", code, ch, mods, ui.focus);
	if (da_key(code, ch, mods)) return;
	if (ctrl) {
		switch (code) {
		case KEY_S: if (shift || da.modified || design_dirty()) do_save(shift); return;
		case KEY_O: commit_edit(); da_cmd_open(); return;
		case KEY_N: da_launch("database", NULL); return;
		case KEY_Z: undo_redo(0); return;
		case KEY_Y: undo_redo(1); return;
		case KEY_F: popup = P_NONE; if (mode != M_DESIGN && search_fid >= 0) vui_focus(&ui, search_fid); vwin_redraw(win); return;
		}
	}
	if (editing && code == KEY_ESC) { cancel_edit(); return; }
	if (editing && code == KEY_TAB) {
		if (commit_edit()) { int k = selc + (shift ? -1 : 1); if (k >= 0 && k < T()->nf) selc = k; show_cell(); }
		vwin_redraw(win);
		return;
	}
	if (ui.focus >= 0 || editing) {                          /* (a cell being typed in takes the keys even before its field has the focus) */
		if (code == KEY_ESC && popup == P_NONE) { vui_focus(&ui, -1); vwin_redraw(win); return; }
		vui_key(&ui, code, ch, mods);
		vwin_redraw(win);
		return;
	}
	if (popup != P_NONE) { if (code == KEY_ESC) popup = P_NONE; vwin_redraw(win); return; }
	if (mode == M_DESIGN) {
		switch (code) {
		case KEY_UP: if (ed_sel > 0) ed_sel--; break;
		case KEY_DOWN: if (ed_sel + 1 < ed_n) ed_sel++; break;
		case KEY_INSERT: design_insert(ed_sel); break;
		case KEY_DELETE: design_delete(ed_sel); break;
		}
		vwin_redraw(win);
		return;
	}
	query();
	int p = sel >= 0 ? pos_of(sel) : -1;
	switch (code) {
	case KEY_UP: if (nidx) show_pos(p <= 0 ? 0 : p - 1); break;
	case KEY_DOWN: if (nidx) show_pos(p < 0 ? 0 : p + 1); break;
	case KEY_LEFT: if (mode == M_DATA && selc > 0) { selc--; show_cell(); } break;
	case KEY_RIGHT: if (mode == M_DATA && selc + 1 < T()->nf) { selc++; show_cell(); } break;
	case KEY_TAB:
		if (mode != M_DATA) break;
		if (shift) { if (selc > 0) selc--; else if (p > 0) { selc = T()->nf - 1; show_pos(p - 1); } }
		else { if (selc + 1 < T()->nf) selc++; else if (p >= 0 && p + 1 < nidx) { selc = 0; show_pos(p + 1); } }
		show_cell();
		break;
	case KEY_ENTER: case KEY_KPENTER: case KEY_F2: if (mode == M_DATA && sel >= 0) start_edit(NULL); break;
	case KEY_ESC: if (mode == M_FORM) go_mode(M_DATA); break;
	case KEY_DELETE: if (sel >= 0) { popup = P_DELREC; pop_anchor = R(win->w / 2 - s_(140), win->h / 3, s_(10), s_(10)); } break;
	default:
		if (mode == M_DATA && !ctrl && !(mods & VW_ALT) && ch >= 32 && ch != 127 && sel >= 0) {   /* typing replaces the cell */
			char u[8];
			utf8(ch, u);
			start_edit(u);
		}
	}
	vwin_redraw(win);
}

static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(win); return; }
	if (da.status_until && now >= da.status_until) { da.status[0] = 0; da.status_until = 0; }
	vwin_redraw(win);
	if (quit_at) vwin_wake_sooner(win, quit_at);
}

static void on_resized(struct vwin *w) { win = w; }
static void on_focus(struct vwin *w, int has) { (void)w; (void)has; vwin_redraw(win); }
static int on_close(struct vwin *w)
{
	(void)w;
	commit_edit();
	if (mode == M_DESIGN && design_dirty()) apply_design();      /* (then "Save your changes?" asks about the file) */
	return da_close();
}

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

/* ---- the document's side of vdocapp -------------------------------------------------------------------------------------- */

static char *doc_save(size_t *n) { return vb_save(db, n); }
static char *doc_export(size_t *n, char *err, size_t el)
{
	char *x = vb_csv(db, cur.table, n);
	if (!x) snprintf(err, el, "Out of memory.");
	return x;
}
static int doc_load(const char *data, size_t n, char *err, size_t el)
{
	if (vb_load(db, data, n, err, el)) return -1;
	for (int i = 0; i < nundo; i++) free(undo_s[i]);
	for (int i = 0; i < nredo; i++) free(redo_s[i]);
	nundo = nredo = 0;
	ntabs = 0;
	atab = -1;
	view_all(0);
	mode = M_DATA;
	atab = 0;
	ntabs = 1;
	tab_store();
	version++;
	return 0;
}
static int doc_blank(void)
{
	return db->nt == 1 && db->t[0].nrec == 0 && db->nv == 0 && db->t[0].nf == 1 && !strcmp(db->t[0].name, "Table 1");
}

static const struct da_spec spec = {
	.app_id = "database", .name = "Database", .sock_dir = "vbase", .ext = ".vxb", .export_ext = ".csv",
	.export_label = "Export the table to CSV (.csv)", .env_prefix = "VBASE",
	.save = doc_save, .export_ = doc_export, .load = doc_load, .blank = doc_blank,
};

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	int secs = 0, lw = 1300, lh = 780;
	const char *file = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--size") && i + 2 < argc) { lw = atoi(argv[++i]); lh = atoi(argv[++i]); }
		else if (argv[i][0] != '-') file = argv[i];
	}
	da_setup(&spec);
	db = vb_new();
	if (!db || !tabs_room(1)) return 1;
	view_all(0);
	atab = 0;
	ntabs = 1;
	tab_store();
	win = vwin_create("Untitled - Database", "database", lw, lh, 880, 520, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	ui.rows_ok = 1;                    /* a hover or a caret blink redraws only its rows (review 2026-12-06) */
	da_start(win, &ui);
	if (file) da_open_path(file);
	if (secs) { quit_at = vwin_now_ms() + secs * 1000L; vwin_wake_at(win, quit_at); }
	vwin_redraw(win);
	vwin_run(win);
	da_finish();
	free(idx);
	vb_free(db);
	return 0;
}
