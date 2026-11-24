/* Database (2026-11-24, maintainer: "making lightweight versions of microsofts spreadsheets/databases"; his choices: tables with
 * typed columns, forms, search / filter / sort with saved views; saved as .vxb, a table exported as .csv). One of Voidix's own
 * apps: trusted, runs as root like Writer. The data is vbase.c; the file dialogs and Open are vdocapp.c.
 *
 * On the left the tables and, under them, the views of the shown table ("All records" and the saved ones). The toolbar:
 * New, Open, Save, ☰ (Save as, Export the table to CSV), + Record, Grid / Form, the search box, Filter (one condition),
 * Sort, Save view, Fields (the table's name and its fields: name, type, choices). The records show as a grid (click a
 * heading to sort by it, double click or Enter opens the record in the form) or one at a time in the form, where every
 * change is kept at once when it fits the field's type (else the field says what is wrong).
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

#define SIDE_W 210
#define TB_H 50
#define ROW_H 30
#define COL_W 170
#define ST_H 26
#define BTN 34

static int s_(int n) { return n * win->scale; }
static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

/* ---- state ------------------------------------------------------------------------------------------------------------- */

static struct vb_view cur;                  /* what is shown: the table and its search, condition and order */
static int cur_saved = -1;                  /* the saved view it came from, -1 "All records" */
static int *idx, nidx = -1;                 /* the records shown (indexes into the table), -1: to be worked out */
static int sel = -1;                        /* the selected record (index into the table) */
static int form_mode;                       /* 0 grid, 1 form */
static int scroll_px;                       /* grid scroll (physical px) */
static char search_buf[128];
static int search_fid = -1;                 /* the search box's widget number (for Ctrl+F) */
static long long last_click;
static int last_click_rec = -1;
static int swallow_up;                      /* the release of the double click that opened the form is not a click in it */

/* the form: what is typed, per field, for record form_loaded of table form_tab */
static char fbuf[VB_MAX_FIELDS][VB_VALUE], ferr[VB_MAX_FIELDS][160];
static int form_loaded = -1, form_tab = -1, form_cp = -1;
static unsigned version, form_version;      /* version goes up with every change of the data */

enum { P_NONE, P_MENU, P_FILTER, P_SORT, P_SAVEVIEW, P_FIELDS, P_DELREC, P_DELTAB };
static int popup;
static struct vui_rect pop_anchor;
static char fval_buf[128], view_name[VB_NAME], tname_buf[VB_NAME];
static int pf_field, pf_op;
static struct vb_field ed_f[VB_MAX_FIELDS];
static int ed_orig[VB_MAX_FIELDS], ed_n;
static char ed_name[VB_MAX_FIELDS][VB_NAME], ed_choices[VB_MAX_FIELDS][512];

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
	scroll_px = 0;
	form_loaded = -1;
	requery();
}

/* ---- undo (the whole database in its file form before each change) ------------------------------------------------------ */

#define UNDO_MAX 60
static char *undo_s[UNDO_MAX], *redo_s[UNDO_MAX];
static size_t undo_n[UNDO_MAX], redo_n[UNDO_MAX];
static int nundo, nredo;

static void push(char **st, size_t *sn, int *n, char *d, size_t len)
{
	if (*n == UNDO_MAX) { free(st[0]); memmove(st, st + 1, sizeof *st * (UNDO_MAX - 1)); memmove(sn, sn + 1, sizeof *sn * (UNDO_MAX - 1)); (*n)--; }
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
	if (cur.table >= db->nt) cur.table = 0;
	if (cur_saved >= db->nv) cur_saved = -1;
	if (sel >= T()->nrec) sel = -1;
	form_loaded = -1;
	form_cp = -1;
	changed();
}

/* ---- the form's typing ------------------------------------------------------------------------------------------------- */

static void form_load(int rec)
{
	struct vb_table *t = T();
	for (int k = 0; k < t->nf; k++) {
		if (rec >= 0 && rec < t->nrec) vb_show(&t->f[k], t->rec[rec][k], fbuf[k], sizeof fbuf[k]);
		else fbuf[k][0] = 0;
		ferr[k][0] = 0;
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
	if (rec < 0 || rec >= t->nrec || form_tab != cur.table || k >= t->nf) return;
	char val[VB_VALUE];
	if (vb_check(&t->f[k], fbuf[k], val, sizeof val, ferr[k], sizeof ferr[k])) return;
	ferr[k][0] = 0;
	if (!strcmp(val, t->rec[rec][k])) return;
	if (form_cp != rec) { checkpoint(); form_cp = rec; }     /* one undo step for a record's changes */
	vb_set(t, rec, k, val);
	changed();
	form_version = version;                                  /* (our own change: the buffers are right) */
}

/* ---- commands ----------------------------------------------------------------------------------------------------------- */

static void cmd_new_record(void)
{
	checkpoint();
	int r = vb_add_record(T());
	if (r < 0) { da_message("Cannot add a record", "The table is full or memory ran out."); return; }
	sel = r;
	form_mode = 1;
	changed();
	form_load(sel);
	form_cp = sel;
	vui_focus_next(&ui);
}

static void cmd_del_record(void)
{
	if (sel < 0 || sel >= T()->nrec) return;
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
	view_all(t);
	changed();
}

static void open_fields(void)
{
	struct vb_table *t = T();
	ed_n = t->nf;
	for (int k = 0; k < t->nf; k++) {
		ed_f[k] = t->f[k];
		ed_orig[k] = k;
		snprintf(ed_name[k], sizeof ed_name[k], "%s", t->f[k].name);
		snprintf(ed_choices[k], sizeof ed_choices[k], "%s", t->f[k].choices);
	}
	snprintf(tname_buf, sizeof tname_buf, "%s", t->name);
	popup = P_FIELDS;
}

static void apply_fields(void)
{
	struct vb_table *t = T();
	struct vb_field nf[VB_MAX_FIELDS];
	for (int k = 0; k < ed_n; k++) {
		nf[k] = ed_f[k];
		snprintf(nf[k].name, sizeof nf[k].name, "%s", ed_name[k][0] ? ed_name[k] : "Field");
		snprintf(nf[k].choices, sizeof nf[k].choices, "%s", ed_choices[k]);
	}
	checkpoint();
	int em = vb_reshape(t, nf, ed_orig, ed_n);
	if (em < 0) { da_message("Cannot change the fields", "Out of memory."); return; }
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
	popup = P_NONE;
	form_loaded = -1;
	changed();
	if (em) da_say("%d value%s did not fit the new type and became empty (Ctrl+Z undoes it).", em, em == 1 ? "" : "s");
}

/* ---- drawing ------------------------------------------------------------------------------------------------------------ */

static int tool_btn(struct vui_rect r, int active)
{
	return vui_row(&ui, r, active, (float)s_(8));
}

static void label(struct vk_canvas *c, struct vui_rect r, const char *t, uint32_t col)
{
	int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), t);
	vk_text(c, ui.font, VK_REGULAR, s_(13), r.x + (r.w - tw) / 2, r.y, r.h, t, col, r.w);
}

static void open_popup(int p, struct vui_rect r) { popup = popup == p ? P_NONE : p; pop_anchor = r; }

static void sidebar(struct vk_canvas *c)
{
	int s = win->scale, w = s_(SIDE_W);
	vk_rrect(c, 0, 0, (float)w, (float)c->h, 0, C_PANEL);
	vk_rrect(c, (float)w, 0, (float)s, (float)c->h, 0, C_LINE);
	int y = s_(14);
	vui_text(&ui, s_(16), y, s_(20), "TABLES", s_(11), C_TEXT2, VK_SEMIBOLD, w);
	y += s_(24);
	for (int i = 0; i < db->nt; i++) {
		struct vui_rect r = R(s_(8), y, w - s_(16), s_(34));
		if (vui_row(&ui, r, i == cur.table, (float)s_(8)) && i != cur.table) view_all(i);
		vk_icon(c, VK_ICON_DATABASE, r.x + s_(8), r.y + s_(8), s_(18), i == cur.table ? C_LIGHT : C_TEXT2);
		char t[96];
		snprintf(t, sizeof t, "%s", db->t[i].name);
		vui_text(&ui, r.x + s_(34), r.y, r.h, t, s_(14), C_TEXT, i == cur.table ? VK_SEMIBOLD : VK_REGULAR, r.w - s_(70));
		char n[16];
		snprintf(n, sizeof n, "%d", db->t[i].nrec);
		int nw = vk_text_width(ui.font, VK_REGULAR, s_(12), n);
		vui_text(&ui, r.x + r.w - s_(10) - nw, r.y, r.h, n, s_(12), C_TEXT2, VK_REGULAR, s_(60));
		y += s_(36);
	}
	if (vui_button(&ui, R(s_(12), y + s_(4), w - s_(24), s_(30)), "+ New table", 0, db->nt < VB_MAX_TABLES)) cmd_new_table();
	y += s_(52);
	vui_text(&ui, s_(16), y, s_(20), "VIEWS", s_(11), C_TEXT2, VK_SEMIBOLD, w);
	y += s_(24);
	struct vui_rect r = R(s_(8), y, w - s_(16), s_(32));
	if (vui_row(&ui, r, cur_saved < 0, (float)s_(8))) view_all(cur.table);
	vui_text(&ui, r.x + s_(12), r.y, r.h, "All records", s_(13), C_TEXT, cur_saved < 0 ? VK_SEMIBOLD : VK_REGULAR, r.w - s_(20));
	y += s_(34);
	for (int i = 0; i < db->nv; i++) {
		if (db->v[i].table != cur.table) continue;
		r = R(s_(8), y, w - s_(16), s_(32));
		struct vui_rect x = R(r.x + r.w - s_(28), r.y + s_(5), s_(22), s_(22));
		int over_x = vui_over(&ui, x);
		if (vui_row(&ui, r, cur_saved == i, (float)s_(8)) && !over_x) {
			cur = db->v[i];
			cur_saved = i;
			snprintf(search_buf, sizeof search_buf, "%s", cur.search);
			sel = -1; scroll_px = 0; form_loaded = -1;
			requery();
		}
		vui_text(&ui, r.x + s_(12), r.y, r.h, db->v[i].name, s_(13), C_TEXT, cur_saved == i ? VK_SEMIBOLD : VK_REGULAR, r.w - s_(44));
		if (vui_over(&ui, r)) {
			if (vui_row(&ui, x, 0, (float)s_(6))) {      /* forget this view */
				checkpoint();
				memmove(&db->v[i], &db->v[i + 1], sizeof db->v[0] * (size_t)(db->nv - i - 1));
				db->nv--;
				if (cur_saved == i) cur_saved = -1; else if (cur_saved > i) cur_saved--;
				changed();
				return;
			}
			vk_icon(c, VK_ICON_CLOSE, x.x + s_(3), x.y + s_(3), s_(16), C_TEXT2);
		}
		y += s_(34);
	}
}

static void toolbar(struct vk_canvas *c)
{
	int s = win->scale, x = s_(SIDE_W) + s_(12), y = s_(8), bw = s_(BTN);
	vk_rrect(c, (float)(s_(SIDE_W) + s), 0, (float)c->w, (float)s_(TB_H), 0, C_PANEL);
	vk_rrect(c, (float)(s_(SIDE_W) + s), (float)(s_(TB_H) - s), (float)c->w, (float)s, 0, C_LINE);
	static const char *const lab[3] = { "New", "Open", "Save" };
	static const int w[3] = { 52, 58, 58 };
	for (int i = 0; i < 3; i++) {
		if (vui_button(&ui, R(x, y, w[i] * s, bw), lab[i], i == 2 && da.modified ? 1 : 0, i != 2 || da.modified)) {
			if (i == 0) da_launch("database", NULL); else if (i == 1) da_cmd_open(); else da_cmd_save(0);
		}
		x += (w[i] + 4) * s;
	}
	struct vui_rect r = R(x, y, bw, bw);
	if (tool_btn(r, popup == P_MENU)) open_popup(P_MENU, r);
	for (int i = 0; i < 3; i++) vk_rrect(c, (float)(r.x + 10 * s), (float)(r.y + 11 * s + i * 5 * s), (float)(14 * s), (float)(2 * s), (float)s, C_TEXT);
	x += bw + s_(14);
	if (vui_button(&ui, R(x, y, s_(92), bw), "+ Record", 1, 1)) cmd_new_record();
	x += s_(100);
	static const char *const modes[2] = { "Grid", "Form" };
	for (int i = 0; i < 2; i++) {
		r = R(x, y, s_(56), bw);
		if (tool_btn(r, form_mode == i)) { form_mode = i; if (form_mode && sel < 0) { query(); if (nidx) sel = idx[0]; } }
		label(c, r, modes[i], C_TEXT);
		x += s_(58);
	}
	x += s_(10);
	int sw = s_(200);
	search_fid = ui.nid;
	int rr = vui_field(&ui, R(x, y, sw, bw), search_buf, sizeof search_buf, 0, "Search");
	(void)rr;
	if (strcmp(search_buf, cur.search)) { snprintf(cur.search, sizeof cur.search, "%s", search_buf); requery(); scroll_px = 0; }
	x += sw + s_(10);
	r = R(x, y, s_(70), bw);
	if (tool_btn(r, popup == P_FILTER || (cur.ffield >= 0 && cur.fval[0]))) {
		pf_field = cur.ffield >= 0 ? cur.ffield : 0;
		pf_op = cur.fop;
		snprintf(fval_buf, sizeof fval_buf, "%s", cur.fval);
		open_popup(P_FILTER, r);
	}
	label(c, r, "Filter", C_TEXT);
	x += s_(74);
	r = R(x, y, s_(62), bw);
	if (tool_btn(r, popup == P_SORT || cur.sfield >= 0)) open_popup(P_SORT, r);
	label(c, r, "Sort", C_TEXT);
	x += s_(66);
	r = R(x, y, s_(94), bw);
	if (tool_btn(r, popup == P_SAVEVIEW)) {
		if (cur_saved >= 0) snprintf(view_name, sizeof view_name, "%s", db->v[cur_saved].name);
		else snprintf(view_name, sizeof view_name, "View %d", db->nv + 1);
		open_popup(P_SAVEVIEW, r);
		if (popup) vui_focus_next(&ui);
	}
	label(c, r, "Save view", C_TEXT);
	x += s_(98);
	r = R(x, y, s_(70), bw);
	if (tool_btn(r, popup == P_FIELDS)) { if (popup == P_FIELDS) popup = P_NONE; else { open_fields(); pop_anchor = r; } }
	label(c, r, "Fields", C_TEXT);
}

static void grid(struct vk_canvas *c, int x0, int y0, int W, int H)
{
	int s = win->scale;
	struct vb_table *t = T();
	query();
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)H, 0, VK_RGB(0xffffff));
	int rh = s_(ROW_H), cw = s_(COL_W), hh = s_(ROW_H + 2);
	int total = nidx * rh, maxs = total - (H - hh) > 0 ? total - (H - hh) : 0;
	if (scroll_px > maxs) scroll_px = maxs;
	if (scroll_px < 0) scroll_px = 0;
	int first = scroll_px / rh;
	for (int i = first; i < nidx; i++) {
		int y = y0 + hh + i * rh - scroll_px;
		if (y > y0 + H) break;
		int rec = idx[i];
		if (rec == sel) vk_rrect(c, (float)x0, (float)y, (float)W, (float)rh, 0, VK_RGB(0xdde8f8));
		else if (i % 2) vk_rrect(c, (float)x0, (float)y, (float)W, (float)rh, 0, VK_RGB(0xf7f8fa));
		for (int k = 0; k < t->nf; k++) {
			int cx = x0 + k * cw;
			if (cx > x0 + W) break;
			char v[VB_VALUE];
			vb_show(&t->f[k], t->rec[rec][k], v, sizeof v);
			int num = t->f[k].type == VT_NUMBER;
			int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), v);
			if (tw > cw - s_(16)) tw = cw - s_(16);
			vk_text(c, ui.font, VK_REGULAR, s_(13), num ? cx + cw - s_(8) - tw : cx + s_(8), y, rh, v, VK_RGB(0x1b1d22), cw - s_(16));
		}
		vk_rrect(c, (float)x0, (float)(y + rh - s), (float)W, (float)s, 0, VK_RGB(0xeceef2));
	}
	/* the headings: click to sort by that field (again: the other way, a third time: as entered) */
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)hh, 0, VK_RGB(0xf1f2f5));
	for (int k = 0; k < t->nf; k++) {
		int cx = x0 + k * cw;
		if (cx > x0 + W) break;
		struct vui_rect r = R(cx, y0, cw, hh);
		if (vui_row(&ui, r, 0, 0)) {
			if (cur.sfield != k) { cur.sfield = k; cur.sdesc = 0; }
			else if (!cur.sdesc) cur.sdesc = 1;
			else cur.sfield = -1;
			requery();
		}
		char h[96];
		snprintf(h, sizeof h, "%s%s", t->f[k].name, cur.sfield == k ? (cur.sdesc ? "  \xe2\x86\x93" : "  \xe2\x86\x91") : "");
		vk_text(c, ui.font, VK_SEMIBOLD, s_(13), cx + s_(8), y0, s_(ROW_H) - s_(4), h, VK_RGB(0x2a2e38), cw - s_(16));
		vk_text(c, ui.font, VK_REGULAR, s_(10), cx + s_(8), y0 + s_(17), s_(14), vb_type_name[t->f[k].type], VK_RGB(0x8a8f9c), cw - s_(16));
		vk_rrect(c, (float)(cx + cw - s), (float)y0, (float)s, (float)H, 0, VK_RGB(0xe3e5ea));
	}
	vk_rrect(c, (float)x0, (float)(y0 + hh - s), (float)W, (float)s, 0, VK_RGB(0xc9ccd4));
	if (!nidx) {
		const char *m = t->nrec ? "No records match the search or filter." : "No records yet. Press + Record to add one.";
		int tw = vk_text_width(ui.font, VK_REGULAR, s_(14), m);
		vk_text(c, ui.font, VK_REGULAR, s_(14), x0 + (W - tw) / 2, y0 + hh + s_(40), s_(30), m, VK_RGB(0x6b7280), W);
	}
}

static void form(struct vk_canvas *c, int x0, int y0, int W, int H)
{
	int s = win->scale;
	struct vb_table *t = T();
	query();
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)H, 0, C_BG);
	if (sel < 0 || sel >= t->nrec) {
		vui_text(&ui, x0 + s_(32), y0 + s_(32), s_(30), t->nrec ? "Pick a record in the grid, or press + Record." : "No records yet. Press + Record to add one.", s_(14), C_TEXT2, VK_REGULAR, W - s_(64));
		return;
	}
	if (form_loaded != sel || form_tab != cur.table || form_version != version) form_load(sel);
	int rec = sel, go = -1;                                  /* (moving to another record happens after this picture) */
	int cw = W - s_(64) > s_(640) ? s_(640) : W - s_(64), cx = x0 + s_(32), y = y0 + s_(20);
	/* moving between the records the view shows */
	int p = pos_of(sel);
	char t2[80];
	if (p >= 0) snprintf(t2, sizeof t2, "Record %d of %d", p + 1, nidx);
	else snprintf(t2, sizeof t2, "Record (not in this view)");
	if (vui_button(&ui, R(cx, y, s_(40), s_(32)), "<", 0, p > 0)) go = idx[p - 1];
	if (vui_button(&ui, R(cx + s_(46), y, s_(40), s_(32)), ">", 0, p >= 0 && p + 1 < nidx)) go = idx[p + 1];
	vui_text(&ui, cx + s_(100), y, s_(32), t2, s_(14), C_TEXT2, VK_REGULAR, s_(260));
	if (vui_button(&ui, R(cx + cw - s_(140), y, s_(140), s_(32)), "Delete record", 2, 1)) { popup = P_DELREC; pop_anchor = R(cx + cw - s_(140), y, s_(140), s_(32)); }
	y += s_(52);
	vk_rrect_border(c, (float)cx, (float)y, (float)cw, (float)(t->nf * s_(72) + s_(16)), (float)s_(12), (float)s, C_TILE, C_BORDER);
	y += s_(8);
	for (int k = 0; k < t->nf; k++) {
		const struct vb_field *f = &t->f[k];
		vui_text(&ui, cx + s_(20), y, s_(24), f->name, s_(13), C_TEXT, VK_SEMIBOLD, s_(220));
		vui_text(&ui, cx + s_(20), y + s_(22), s_(20), vb_type_name[f->type], s_(11), C_TEXT2, VK_REGULAR, s_(220));
		int fx = cx + s_(240), fw = cw - s_(260);
		if (f->type == VT_YESNO) {
			int on = t->rec[rec][k][0] == '1';
			if (vui_toggle(&ui, fx, y + s_(8), on, 1)) { snprintf(fbuf[k], sizeof fbuf[k], "%s", on ? "No" : "Yes"); form_apply(k); }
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
				if (vui_button(&ui, R(bx, y + s_(4), ow, s_(32)), o, on ? 1 : 0, 1)) { snprintf(fbuf[k], sizeof fbuf[k], "%s", on ? "" : o); form_apply(k); }
				bx += ow + s_(6);
			}
		} else {
			char hint[40];
			snprintf(hint, sizeof hint, "%s", f->type == VT_DATE ? "e.g. 24/11/2026" : f->type == VT_NUMBER ? "a number" : f->type == VT_CHOICE ? "add choices in Fields" : "");
			vui_field(&ui, R(fx, y + s_(2), fw, s_(36)), fbuf[k], sizeof fbuf[k], 0, hint);
			form_apply(k);
		}
		if (ferr[k][0]) vui_text(&ui, fx, y + s_(40), s_(20), ferr[k], s_(11), C_DANGER, VK_REGULAR, fw);
		y += s_(72);
	}
	if (go >= 0) { sel = go; form_loaded = -1; vui_focus(&ui, -1); vwin_redraw(win); }
}

static void status_line(struct vk_canvas *c)
{
	int s = win->scale, y = win->h - s_(ST_H), x0 = s_(SIDE_W) + s;
	vk_rrect(c, (float)x0, (float)y, (float)c->w, (float)s_(ST_H), 0, C_PANEL);
	vk_rrect(c, (float)x0, (float)y, (float)c->w, (float)s, 0, C_LINE);
	char left[400];
	if (da.status[0]) snprintf(left, sizeof left, "%s", da.status);
	else snprintf(left, sizeof left, "%s%s", da.file_path[0] ? da_base(da.file_path) : "Not saved yet", da.modified ? "  -  unsaved changes" : "");
	vk_text(c, ui.font, VK_REGULAR, s_(12), x0 + s_(12), y, s_(ST_H), left, C_TEXT2, (c->w - x0) / 2);
	query();
	char r[160];
	if (cur.search[0] || (cur.ffield >= 0 && cur.fval[0])) snprintf(r, sizeof r, "%d of %d records", nidx, T()->nrec);
	else snprintf(r, sizeof r, "%d record%s", T()->nrec, T()->nrec == 1 ? "" : "s");
	int tw = vk_text_width(ui.font, VK_REGULAR, s_(12), r);
	vk_text(c, ui.font, VK_REGULAR, s_(12), c->w - s_(12) - tw, y, s_(ST_H), r, C_TEXT2, c->w / 2);
}

/* ---- popups ------------------------------------------------------------------------------------------------------------- */

static void pop_geom(int *px, int *py, int *pw, int *ph)
{
	int s = win->scale;
	struct vb_table *t = T();
	switch (popup) {
	case P_MENU: *pw = s_(250); *ph = 2 * s_(36) + s_(8); break;
	case P_FILTER: *pw = s_(360); *ph = s_(150) + ((t->nf + 2) / 3) * s_(36); break;
	case P_SORT: *pw = s_(260); *ph = (t->nf + 1) * s_(36) + s_(56); break;
	case P_SAVEVIEW: *pw = s_(300); *ph = s_(120); break;
	case P_FIELDS: *pw = s_(720); *ph = s_(150) + ed_n * s_(84) + s_(50); break;
	case P_DELREC: case P_DELTAB: *pw = s_(280); *ph = s_(100); break;
	default: *pw = *ph = 0;
	}
	*px = pop_anchor.x;
	*py = pop_anchor.y + pop_anchor.h + 4 * s;
	if (popup == P_FIELDS) { *px = (win->w - *pw) / 2; *py = s_(TB_H) + s_(8); }
	if (*px + *pw > win->w - 6 * s) *px = win->w - *pw - 6 * s;
	if (*px < 6 * s) *px = 6 * s;
	if (*py + *ph > win->h - 6 * s && popup == P_FIELDS) *ph = win->h - 6 * s - *py;
}

static void draw_popup(struct vk_canvas *c)
{
	if (popup == P_NONE) return;
	int s = win->scale, px, py, pw, ph;
	pop_geom(&px, &py, &pw, &ph);
	struct vb_table *t = T();
	vk_rrect_border(c, (float)px, (float)py, (float)pw, (float)ph, (float)(10 * s), (float)s, C_TILE, C_BORDER);
	int x = px + s_(14), y = py + s_(10), w = pw - s_(28);
	if (popup == P_MENU) {
		static const char *const items[2] = { "Save as...", "Export this table to CSV (.csv)..." };
		for (int i = 0; i < 2; i++) {
			struct vui_rect r = R(px + s_(4), py + s_(4) + i * s_(36), pw - s_(8), s_(36));
			if (vui_row(&ui, r, 0, (float)s_(6))) { popup = P_NONE; if (i == 0) da_cmd_save(1); else da_cmd_export(); return; }
			vui_text(&ui, r.x + s_(12), r.y, r.h, items[i], s_(14), C_TEXT, VK_REGULAR, r.w - s_(16));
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
				checkpoint();
				vb_del_table(db, cur.table);
				if (!db->nt) { int nt = vb_add_table(db, "Table 1"); vb_add_field(&db->t[nt], "Name", VT_TEXT); }
				view_all(0);
				changed();
			}
		}
		if (vui_button(&ui, R(x + w - s_(206), by, s_(100), s_(32)), "Cancel", 0, 1)) popup = P_NONE;
		return;
	}
	if (popup == P_FIELDS) {
		vui_text(&ui, x, y, s_(26), "Table name", s_(13), C_TEXT2, VK_REGULAR, s_(120));
		vui_field(&ui, R(x + s_(120), y, s_(280), s_(34)), tname_buf, sizeof tname_buf, 0, "Name");
		if (vui_button(&ui, R(x + w - s_(140), y, s_(140), s_(32)), "Delete table", 2, 1)) { popup = P_DELTAB; pop_anchor = R(x + w - s_(140), y, s_(140), s_(32)); return; }
		y += s_(50);
		vui_text(&ui, x, y, s_(22), "FIELDS (a type change keeps the values that fit the new type)", s_(11), C_TEXT2, VK_SEMIBOLD, w);
		y += s_(28);
		for (int k = 0; k < ed_n; k++) {
			if (y + s_(84) > py + ph - s_(56)) { vui_text(&ui, x, y, s_(22), "(make the window taller to see more fields)", s_(12), C_TEXT2, VK_REGULAR, w); break; }
			vui_field(&ui, R(x, y, s_(200), s_(34)), ed_name[k], sizeof ed_name[k], 0, "Field name");
			int tx = x + s_(210);
			for (int ty = 0; ty < VT_COUNT; ty++) {
				struct vui_rect r = R(tx + ty * s_(78), y, s_(74), s_(34));
				if (vui_button(&ui, r, vb_type_name[ty], ed_f[k].type == ty ? 1 : 0, 1)) ed_f[k].type = ty;
			}
			struct vui_rect del = R(x + w - s_(34), y + s_(2), s_(30), s_(30));
			if (vui_row(&ui, del, 0, (float)s_(6)) && ed_n > 1) {
				memmove(&ed_f[k], &ed_f[k + 1], sizeof ed_f[0] * (size_t)(ed_n - k - 1));
				memmove(&ed_orig[k], &ed_orig[k + 1], sizeof ed_orig[0] * (size_t)(ed_n - k - 1));
				memmove(ed_name[k], ed_name[k + 1], sizeof ed_name[0] * (size_t)(ed_n - k - 1));
				memmove(ed_choices[k], ed_choices[k + 1], sizeof ed_choices[0] * (size_t)(ed_n - k - 1));
				ed_n--;
				vui_focus(&ui, -1);
				return;
			}
			vk_icon(c, VK_ICON_TRASH, del.x + s_(5), del.y + s_(5), s_(20), ed_n > 1 ? C_TEXT2 : C_OFF);
			if (ed_f[k].type == VT_CHOICE) vui_field(&ui, R(x + s_(210), y + s_(40), w - s_(250), s_(32)), ed_choices[k], sizeof ed_choices[k], 0, "Choices, with commas: Red, Green, Blue");
			y += s_(84);
		}
		int by = py + ph - s_(46);
		if (vui_button(&ui, R(x, by, s_(130), s_(34)), "+ Add field", 0, ed_n < VB_MAX_FIELDS)) {
			memset(&ed_f[ed_n], 0, sizeof ed_f[0]);
			ed_orig[ed_n] = -1;
			snprintf(ed_name[ed_n], sizeof ed_name[0], "Field %d", ed_n + 1);
			ed_choices[ed_n][0] = 0;
			ed_n++;
		}
		if (vui_button(&ui, R(x + w - s_(100), by, s_(100), s_(34)), "Done", 1, 1)) { vui_focus(&ui, -1); apply_fields(); }
		if (vui_button(&ui, R(x + w - s_(206), by, s_(100), s_(34)), "Cancel", 0, 1)) { vui_focus(&ui, -1); popup = P_NONE; }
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
	for (int y = 0; y < c->h; y++) { uint32_t *row = vk_row(c, y); for (int x = 0; x < c->w; x++) row[x] = C_BG; }
	if (cur.table >= db->nt) view_all(0);
	int smx = ui.mx, smy = ui.my, blocked = da_modal() || popup != P_NONE;
	if (blocked) ui.mx = ui.my = -1;
	int popup_before = popup;
	int mx = s_(SIDE_W) + win->scale, my = s_(TB_H), mw = c->w - mx, mh = c->h - my - s_(ST_H);
	if (form_mode) form(c, mx, my, mw, mh);
	else grid(c, mx, my, mw, mh);
	sidebar(c);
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
	long long cd = vui_caret_due(&ui);
	if (cd) vwin_wake_sooner(win, cd);
}

/* ---- input -------------------------------------------------------------------------------------------------------------- */

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	vui_pointer(&ui, what, x, y, button);
	if (swallow_up && what == VW_PTR_UP) { swallow_up = 0; ui.click = 0; ui.press = 0; vwin_redraw(win); return; }
	if (da_modal() || popup != P_NONE || form_mode || what != VW_PTR_DOWN || button != BTN_LEFT) { vwin_redraw(win); return; }
	int gx = s_(SIDE_W) + win->scale, gy = s_(TB_H) + s_(ROW_H + 2);
	if (x < gx || y < gy || y >= win->h - s_(ST_H)) return;
	query();
	int i = (y - gy + scroll_px) / s_(ROW_H);
	if (i < 0 || i >= nidx) return;
	int rec = idx[i];
	long long now = vwin_now_ms();
	if (now - last_click < 400 && rec == last_click_rec) { sel = rec; form_mode = 1; form_loaded = -1; last_click = 0; swallow_up = 1; vwin_redraw(win); return; }
	last_click = now;
	last_click_rec = rec;
	sel = rec;
	vwin_redraw(win);
}

static void on_scroll(struct vwin *w, int x, int y, int dy)
{
	(void)w; (void)x; (void)y;
	if (da_modal() || popup != P_NONE || form_mode) return;
	scroll_px += dy * 2;
	if (scroll_px < 0) scroll_px = 0;
	vwin_redraw(win);
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	int ctrl = mods & VW_CTRL, shift = mods & VW_SHIFT;
	if (da.dbg) fprintf(stderr, "key %u ch %u mods %d focus %d\n", code, ch, mods, ui.focus);
	if (da_key(code, ch, mods)) return;
	if (ctrl) {
		switch (code) {
		case KEY_S: if (shift || da.modified) da_cmd_save(shift); return;
		case KEY_O: da_cmd_open(); return;
		case KEY_N: da_launch("database", NULL); return;
		case KEY_Z: undo_redo(0); return;
		case KEY_Y: undo_redo(1); return;
		case KEY_F: popup = P_NONE; if (search_fid >= 0) vui_focus(&ui, search_fid); vwin_redraw(win); return;
		}
	}
	if (ui.focus >= 0) {
		if (code == KEY_ESC && popup == P_NONE) { vui_focus(&ui, -1); vwin_redraw(win); return; }
		vui_key(&ui, code, ch, mods);
		vwin_redraw(win);
		return;
	}
	if (popup != P_NONE) { if (code == KEY_ESC) popup = P_NONE; vwin_redraw(win); return; }
	query();
	int p = sel >= 0 ? pos_of(sel) : -1;
	switch (code) {
	case KEY_UP: if (nidx) { p = p <= 0 ? 0 : p - 1; sel = idx[p]; form_loaded = -1; } break;
	case KEY_DOWN: if (nidx) { p = p < 0 ? 0 : p + 1 >= nidx ? nidx - 1 : p + 1; sel = idx[p]; form_loaded = -1; } break;
	case KEY_ENTER: case KEY_KPENTER: if (sel >= 0) { form_mode = 1; form_loaded = -1; } break;
	case KEY_ESC: if (form_mode) form_mode = 0; break;
	case KEY_DELETE: if (sel >= 0) { popup = P_DELREC; pop_anchor = R(win->w / 2 - s_(140), win->h / 3, s_(10), s_(10)); } break;
	}
	if (!form_mode && p >= 0) {                              /* keep the selected record on the screen */
		int top = p * s_(ROW_H), area = win->h - s_(TB_H) - s_(ST_H) - s_(ROW_H + 2);
		if (top < scroll_px) scroll_px = top;
		if (top + s_(ROW_H) > scroll_px + area) scroll_px = top + s_(ROW_H) - area;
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
static int on_close(struct vwin *w) { (void)w; return da_close(); }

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
	view_all(0);
	for (int i = 0; i < nundo; i++) free(undo_s[i]);
	for (int i = 0; i < nredo; i++) free(redo_s[i]);
	nundo = nredo = 0;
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
	int secs = 0, lw = 1200, lh = 780;
	const char *file = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--size") && i + 2 < argc) { lw = atoi(argv[++i]); lh = atoi(argv[++i]); }
		else if (argv[i][0] != '-') file = argv[i];
	}
	da_setup(&spec);
	db = vb_new();
	if (!db) return 1;
	view_all(0);
	win = vwin_create("Untitled - Database", "database", lw, lh, 760, 460, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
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
