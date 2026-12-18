/* Spreadsheet (2026-11-24, maintainer: "making lightweight versions of microsofts spreadsheets/databases"; his choices: basic
 * formulas, cell formatting, sort and filter, charts; saved as .vxs, exported as .xlsx for Excel). One of Voidix's own apps:
 * trusted, runs as root like Writer, so it opens and saves where the Files app found the file. The sheet itself (cells,
 * formulas, files) is vsheet.c; the file dialogs and Open are vdocapp.c.
 *
 * File and Home share the document ribbon. Insert, Formulas and Data work on the selected range.
 * The formula bar, grid and selection totals stay in place when switching tabs.
 *
 * Keys as in Excel: arrows move (Shift: select), Enter / Tab move on after typing, typing starts a new value, F2 or a double
 * click edits the one there, Delete empties, Esc cancels typing, Shift+F3 opens Insert Function. Ctrl+C / X / V copy, cut and paste (formulas move their
 * references), Ctrl+Z / Y undo and redo, Ctrl+B / I bold and italic, Ctrl+S / O / N save, open and new.
 * Charts are made from the selected cells (the first column gives the names, each other column a series, a first row of text
 * the series' names), sit over the grid, are moved by dragging, sized by their corner, and removed with Delete.
 *
 *   vspreadsheet [--secs N] [FILE]       (for tests: VSHEET_ROOT, VSHEET_HOME, VSHEET_DEBUG)
 */
#define _GNU_SOURCE
#include "ribbon.h"
#include "vdocapp.h"
#include "vsheet.h"
#include "vsformula.h"
#include <ctype.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct vwin *win;
static struct vui ui;
static struct vsheet *sh;
static long long quit_at;

/* ---- layout (logical px) ------------------------------------------------------------------------------------------------- */

#define FB_H 38                  /* the formula bar */
#define HDR_H 24                 /* the column letters */
#define ROW_H 24
#define RHDR_W 52                /* the row numbers */
#define ST_H 26                  /* the status line */
#define BTN 34

#define C_GRID_BG C_BG
#define C_GRID_LINE C_LINE
#define C_HDR_BG C_PANEL
#define C_HDR_TEXT C_TEXT2
#define C_SEL_LINE C_LIGHT
#define C_SEL_FILL VK_RGBA(C_ACCENT, 0x40)                  /* (the accent of Settings: vui follows the look) */

static int s_(int n) { return n * win->scale; }
static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

static struct { int tb_h, fb_y, grid_x, grid_y, grid_w, grid_h, st_y; } G;

/* ---- state ------------------------------------------------------------------------------------------------------------- */

static int cur_r, cur_c, anc_r, anc_c;          /* the cell with the frame, and the other corner of the selection */
static int top_row, left_col;                   /* the first row and column shown */
static int editing, edit_cur;                   /* typing into the current cell; caret (byte offset) */
static char *edit_buf = vk_nothing;             /* the text being typed: of the size it needs, up to VS_MAX_SRC bytes (2026-12-06: */
static size_t edit_cap;                         /* was 4 KB always); given back when the typing ends */
static char *hidden;                            /* VS_ROWS flags: rows hidden by the filters */
static int any_filter;
static int chart_sel = -1;                      /* the selected chart */
static int drag;                                /* 1 cells, 2 column width, 3 chart move, 4 chart size */
static int drag_col, drag_x0, drag_w0, drag_cx, drag_cy, drag_cw, drag_ch;
static long long last_click;
static int last_click_r = -1, last_click_c = -1;
static int wheel_acc;
static int tab_col = -1;                        /* where a run of Tab started: Enter goes back to that column (Excel) */

enum { P_NONE, P_MENU, P_TCOL, P_FILL, P_NUM, P_CHART, P_FILTER, P_FIND };
static char find_text[256];
static int popup;
static struct vui_rect pop_anchor;
static char filter_buf[200];
static int filter_col, filter_fid = -1, filter_fresh;
static int name_fid = -1;
static char name_buf[40];

enum { FX_ROWS = 6 };
static int fx_open, fx_fresh, fx_search_id = -1, fx_input_id = -1;
static int fx_selected, fx_top, fx_total, fx_wheel;
static char fx_search[96];
static char *fx_input = vk_nothing;
static size_t fx_capacity;


/* ---- undo: the whole sheet in its file form before each change (sheets are small) ---------------------------------------- */

#define UNDO_MAX 60
static char *undo_s[UNDO_MAX], *redo_s[UNDO_MAX];
static size_t undo_n[UNDO_MAX], redo_n[UNDO_MAX];
static int nundo, nredo;

static void refresh(void);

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
	st[*n] = d;
	sn[*n] = len;
	(*n)++;
}

static void remember_undo(char *data, size_t len)
{
	push(undo_s, undo_n, &nundo, data, len);
	for (int i = 0; i < nredo; i++) free(redo_s[i]);
	nredo = 0;
}

static void checkpoint(void)                    /* before every change of the sheet */
{
	size_t n;
	char *d = vs_save(sh, &n);
	if (!d) return;
	remember_undo(d, n);
}

static void changed(void)
{
	vs_recalc(sh);
	da.modified = 1;
	refresh();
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
	char *now = vs_save(sh, &n), err[100];
	if (!now) return;
	(*nf)--;
	if (vs_load(sh, from[*nf], fn[*nf], err, sizeof err)) { free(now); (*nf)++; return; }
	free(from[*nf]);
	push(to, tn, nt, now, n);
	chart_sel = -1;
	changed();
}

/* ---- helpers ------------------------------------------------------------------------------------------------------------ */

static void sel_box(int *r0, int *c0, int *r1, int *c1)
{
	*r0 = cur_r < anc_r ? cur_r : anc_r; *r1 = cur_r < anc_r ? anc_r : cur_r;
	*c0 = cur_c < anc_c ? cur_c : anc_c; *c1 = cur_c < anc_c ? anc_c : cur_c;
}

static void refresh(void)                       /* the filters' hidden rows */
{
	if (!hidden) hidden = calloc(VS_ROWS, 1);
	if (!hidden) return;
	memset(hidden, 0, VS_ROWS);
	any_filter = 0;
	for (int c = 0; c < VS_COLS; c++) if (sh->filter[c]) any_filter = 1;
	if (!any_filter) return;
	int rows, cols;
	vs_used(sh, &rows, &cols);
	for (int r = 1; r < rows; r++) hidden[r] = (char)vs_row_hidden(sh, r);
}

static int row_hidden(int r) { return hidden && r >= 0 && r < VS_ROWS && hidden[r]; }

static int colw(int c) { return s_(sh->colw[c]); }

/* x of column c's left edge, relative to the grid's left (physical), from left_col. */
static int col_x(int c)
{
	int x = 0;
	if (c >= left_col) for (int k = left_col; k < c; k++) x += colw(k);
	else for (int k = c; k < left_col; k++) x -= colw(k);
	return x;
}

/* y of row r's top relative to the grid's top (physical), from top_row; hidden rows take no space. */
static int row_y(int r)
{
	int y = 0, h = s_(ROW_H);
	if (r >= top_row) { for (int k = top_row; k < r; k++) if (!row_hidden(k)) y += h; }
	else for (int k = r; k < top_row; k++) if (!row_hidden(k)) y -= h;
	return y;
}

/* Which cell is at window point x, y (in the grid); 0 if none. */
static int cell_at(int x, int y, int *r, int *c)
{
	int gx = x - G.grid_x - s_(RHDR_W), gy = y - G.grid_y - s_(HDR_H);
	if (gx < 0 || gy < 0) return 0;
	int xx = 0, cc = left_col;
	while (cc < VS_COLS - 1 && xx + colw(cc) <= gx) xx += colw(cc++);
	int yy = 0, rr = top_row, h = s_(ROW_H);
	for (;;) {
		while (rr < VS_ROWS - 1 && row_hidden(rr)) rr++;
		if (yy + h > gy || rr >= VS_ROWS - 1) break;
		yy += h;
		rr++;
	}
	*r = rr;
	*c = cc;
	return 1;
}

static int visible_rows(void) { return G.grid_h / s_(ROW_H) - 1; }

/* Scroll so the current cell is shown. */
static void show_cur(void)
{
	if (cur_r < top_row) top_row = cur_r;
	while (row_y(cur_r) + s_(ROW_H) > G.grid_h - s_(HDR_H) && top_row < cur_r) { top_row++; while (row_hidden(top_row) && top_row < cur_r) top_row++; }
	if (cur_c < left_col) left_col = cur_c;
	while (col_x(cur_c) + colw(cur_c) > G.grid_w - s_(RHDR_W) && left_col < cur_c) left_col++;
}

static void move_to(int r, int c, int extend)
{
	if (r < 0) r = 0;
	if (r >= VS_ROWS) r = VS_ROWS - 1;
	if (c < 0) c = 0;
	if (c >= VS_COLS) c = VS_COLS - 1;
	cur_r = r; cur_c = c;
	if (!extend) { anc_r = r; anc_c = c; }
	chart_sel = -1;
	tab_col = -1;                                        /* (Tab sets it again after moving) */
	show_cur();
	vwin_redraw(win);
}

/* The next row up or down that is not hidden. */
static int step_row(int r, int d)
{
	int n = r + d;
	while (n > 0 && n < VS_ROWS - 1 && row_hidden(n)) n += d;
	return n < 0 ? 0 : n >= VS_ROWS ? VS_ROWS - 1 : n;
}

/* ---- editing ------------------------------------------------------------------------------------------------------------ */

static void edit_start(const char *with)
{
	editing = 1;
	if (with) vui_buf_set(&edit_buf, &edit_cap, VS_MAX_SRC + 1, with);
	else {
		struct vs_cell *cl = vs_get(sh, cur_r, cur_c);
		vui_buf_set(&edit_buf, &edit_cap, VS_MAX_SRC + 1, cl && cl->src ? cl->src : "");
	}
	edit_cur = (int)strlen(edit_buf);
	vwin_redraw(win);
}

static void edit_commit(void)
{
	if (!editing) return;
	editing = 0;
	struct vs_cell *cl = vs_get(sh, cur_r, cur_c);
	const char *old = cl && cl->src ? cl->src : "";
	if (strcmp(old, edit_buf)) {
		checkpoint();
		if (vs_set_src(sh, cur_r, cur_c, edit_buf)) da_message("Cannot change the cell", "Out of memory.");
		changed();
	}
	vui_buf_free(&edit_buf, &edit_cap);
	vwin_redraw(win);
}

static void edit_cancel(void) { editing = 0; vui_buf_free(&edit_buf, &edit_cap); vwin_redraw(win); }

static void go_to_start(void)
{
	edit_commit();
	name_buf[0] = 0;
	vui_focus_next(&ui);
	drag = 0;
}

static void go_to_range(void)
{
	struct vs_range range;
	if (!vs_parse_range(name_buf, &range)) {
		da_say("Enter a cell or range, for example A1 or A1:C5.");
		return;
	}
	if (row_hidden(range.r0)) { da_say("The first row of this range is hidden by a filter."); return; }
	move_to(range.r0, range.c0, 0);
	anc_r = range.r1; anc_c = range.c1;
	vui_focus(&ui, -1);
}

static void cmd_fill(int right)
{
	edit_commit();
	struct vs_range a;
	sel_box(&a.r0, &a.c0, &a.r1, &a.c1);
	if (right ? a.c0 == a.c1 : a.r0 == a.r1) {
		da_say("Select the source and the cells to fill %s.", right ? "to its right" : "below it");
		return;
	}
	if (!right && row_hidden(a.r0)) { da_say("The source row is hidden by a filter."); return; }
	if ((a.r1 - a.r0 + right) * (a.c1 - a.c0 + !right) > VS_MAX_FILL) {
		da_say("Select up to %d destination cells to fill.", VS_MAX_FILL);
		return;
	}
	size_t len;
	char *before = vs_save(sh, &len);
	if (!before) { da_say("Cannot save the undo step for this fill."); return; }
	int count = vs_fill(sh, a, right, hidden);
	if (count > 0) {
		remember_undo(before, len);
		changed();
		da_say("Filled %d cell%s %s.", count, count == 1 ? "" : "s", right ? "right" : "down");
	} else {
		free(before);
		da_say(count == 0 ? "The selected cells already match." : "Could not fill these cells.");
	}
}

static void cmd_autosum(void)
{
	edit_commit();
	struct vs_range sum;
	sel_box(&sum.r0, &sum.c0, &sum.r1, &sum.c1);
	int r = cur_r, c = cur_c;
	if (sum.r0 == sum.r1 && sum.c0 == sum.c1) {
		if (!vs_sum_range(sh, r, c, &sum)) { da_say("AutoSum needs numbers above or to the left, or a selected range."); return; }
	} else if (sum.c0 == sum.c1) {
		r = sum.r1 + 1; c = sum.c0;
	} else if (sum.r0 == sum.r1) {
		r = sum.r0; c = sum.c1 + 1;
	} else {
		da_say("Select a single row or column for AutoSum.");
		return;
	}
	if (r >= VS_ROWS || c >= VS_COLS || row_hidden(r)) { da_say("There is no visible cell beside this selection for the sum."); return; }
	char first[16], last[16], formula[48];
	vs_refname(sum.r0, sum.c0, first);
	vs_refname(sum.r1, sum.c1, last);
	snprintf(formula, sizeof formula, "=SUM(%s:%s)", first, last);
	move_to(r, c, 0);
	edit_start(formula);
}

static void edit_insert(const char *t)
{
	size_t l = strlen(edit_buf), tl = strlen(t);
	if (l + tl > VS_MAX_SRC) return;
	if (l + tl + 1 > edit_cap) {                /* more room: twice as much, at least 64 bytes, at most VS_MAX_SRC + 1 */
		size_t nc = edit_cap * 2 > l + tl + 1 ? edit_cap * 2 : l + tl + 1;
		if (nc < 64) nc = 64;
		if (nc > VS_MAX_SRC + 1) nc = VS_MAX_SRC + 1;
		char *p = realloc(edit_cap ? edit_buf : NULL, nc);
		if (!p) return;
		if (!edit_cap) p[0] = 0;
		edit_buf = p;
		edit_cap = nc;
	}
	memmove(edit_buf + edit_cur + tl, edit_buf + edit_cur, l - (size_t)edit_cur + 1);
	memcpy(edit_buf + edit_cur, t, tl);
	edit_cur += (int)tl;
}

static int u8_prev(const char *s, int i) { while (i > 0 && (((unsigned char)s[--i]) & 0xc0) == 0x80) { } return i; }
static int u8_next(const char *s, int i) { if (!s[i]) return i; i++; while (s[i] && (((unsigned char)s[i]) & 0xc0) == 0x80) i++; return i; }

/* ---- changing the selection --------------------------------------------------------------------------------------------- */

typedef void (*cellfn)(struct vs_cell *cl, int arg);
static void each_selected(cellfn fn, int arg, int create)
{
	int r0, c0, r1, c1, ur, uc;
	sel_box(&r0, &c0, &r1, &c1);
	vs_used(sh, &ur, &uc);                                  /* a whole column or row: only as far as the sheet is used */
	if (r0 == 0 && r1 == VS_ROWS - 1) r1 = ur > 0 ? ur - 1 : 0;
	if (c0 == 0 && c1 == VS_COLS - 1) c1 = uc > 0 ? uc - 1 : 0;
	if ((long)(r1 - r0 + 1) * (c1 - c0 + 1) > 200000) { da_say("Too many cells selected for that."); return; }
	checkpoint();
	for (int r = r0; r <= r1; r++)
		for (int c = c0; c <= c1; c++) {
			if (row_hidden(r)) continue;
			struct vs_cell *cl = create ? vs_cell(sh, r, c) : vs_get(sh, r, c);
			if (cl) fn(cl, arg);
		}
	changed();
}

static void f_flag(struct vs_cell *cl, int a) { if (a > 0) cl->f.flags |= (uint8_t)a; else cl->f.flags &= (uint8_t)~(-a); }
static void f_align(struct vs_cell *cl, int a) { cl->f.align = (uint8_t)a; }
static void f_num(struct vs_cell *cl, int a) { cl->f.num = (uint8_t)a; if (a == VN_NUMBER || a == VN_POUNDS) cl->f.dec = 2; else if (a == VN_PERCENT) cl->f.dec = 0; }
static void f_dec(struct vs_cell *cl, int a) { int d = cl->f.dec + a; if (cl->f.num == VN_GENERAL && a > 0) { cl->f.num = VN_NUMBER; d = 1; } cl->f.dec = (uint8_t)(d < 0 ? 0 : d > 8 ? 8 : d); }
static void f_col(struct vs_cell *cl, int a) { cl->f.col = (uint8_t)a; }
static void f_fill(struct vs_cell *cl, int a) { cl->f.fill = (uint8_t)a; }
static void f_clear(struct vs_cell *cl, int a) { (void)a; free(cl->src); cl->src = NULL; }

static const struct vs_fmt *cur_fmt(void)
{
	static const struct vs_fmt none;
	struct vs_cell *cl = vs_get(sh, cur_r, cur_c);
	return cl ? &cl->f : &none;
}

/* The block of data around the current cell (Excel's "current region"), for sorting and charts when one cell is selected. */
static void data_block(int *r0, int *c0, int *r1, int *c1)
{
	sel_box(r0, c0, r1, c1);
	if (*r0 != *r1 || *c0 != *c1) return;
	int grow = 1;
#define FULL(r, c) ((r) >= 0 && (c) >= 0 && (r) < VS_ROWS && (c) < VS_COLS && vs_get(sh, r, c) && vs_get(sh, r, c)->src && vs_get(sh, r, c)->src[0])
	while (grow) {
		grow = 0;
		for (int c = *c0; c <= *c1; c++) { if (FULL(*r0 - 1, c)) { (*r0)--; grow = 1; break; } }
		for (int c = *c0; c <= *c1; c++) { if (FULL(*r1 + 1, c)) { (*r1)++; grow = 1; break; } }
		for (int r = *r0; r <= *r1; r++) { if (FULL(r, *c0 - 1)) { (*c0)--; grow = 1; break; } }
		for (int r = *r0; r <= *r1; r++) { if (FULL(r, *c1 + 1)) { (*c1)++; grow = 1; break; } }
	}
#undef FULL
}

static int row_is_header(int r, int c0, int c1)    /* a first row of text over numbers */
{
	int text = 0, num = 0;
	for (int c = c0; c <= c1; c++) {
		struct vs_cell *a = vs_get(sh, r, c), *b = vs_get(sh, r + 1, c);
		if (a && a->src && a->src[0] && a->kind == VC_TEXT) text++;
		if (b && b->src && b->src[0] && b->kind == VC_NUM) num++;
	}
	return text > 0 && num > 0;
}

static void cmd_sort(int down)
{
	edit_commit();
	int r0, c0, r1, c1;
	data_block(&r0, &c0, &r1, &c1);
	if (r0 == r1) { da_say("Select the rows to sort (or a cell in a table)."); return; }
	if (row_is_header(r0, c0, c1)) r0++;                    /* the headings stay on top */
	checkpoint();
	vs_sort(sh, r0, r1, c0, c1, cur_c < c0 || cur_c > c1 ? c0 : cur_c, down);
	char a[16], b[16];
	vs_refname(r0, c0, a);
	vs_refname(r1, c1, b);
	changed();
	da_say("Sorted %s:%s %s.", a, b, down ? "Z to A" : "A to Z");
}

static void cmd_chart(int kind)
{
	edit_commit();
	if (chart_sel >= 0) {                                    /* a chart is selected: change its kind */
		checkpoint();
		sh->chart[chart_sel].kind = kind;
		changed();
		return;
	}
	if (sh->ncharts >= VS_MAX_CHARTS) { da_say("A sheet can have %d charts at most.", VS_MAX_CHARTS); return; }
	int r0, c0, r1, c1;
	data_block(&r0, &c0, &r1, &c1);
	int nums = 0;
	for (int r = r0; r <= r1; r++) for (int c = c0; c <= c1; c++) { struct vs_cell *cl = vs_get(sh, r, c); if (cl && cl->kind == VC_NUM && cl->src && cl->src[0]) nums++; }
	if (!nums) { da_say("Select cells with numbers to make a chart of them."); return; }
	checkpoint();
	struct vs_chart *ch = &sh->chart[sh->ncharts];
	memset(ch, 0, sizeof *ch);
	*ch = (struct vs_chart){ kind, r0, c0, r1, c1, 0, 0, 440, 280, "" };
	int x = 0;
	for (int c = 0; c <= c1; c++) x += sh->colw[c];
	ch->x = x + 24;
	ch->y = r0 * ROW_H;
	if (row_is_header(r0, c0, c1) && c1 > c0) {
		struct vs_cell *t = vs_get(sh, r0, c0 + 1);
		if (t && t->str) snprintf(ch->title, sizeof ch->title, "%s", t->str);
	}
	chart_sel = sh->ncharts++;
	changed();
}

/* ---- the clipboard ------------------------------------------------------------------------------------------------------ */
/* Our own copy keeps what was typed and the formats, so formulas move their references when pasted (as in Excel); the system
   clipboard gets the shown values as tab-separated text for other apps. A paste of text from elsewhere fills the cells. */

struct clipcell { int dr, dc; char *src; struct vs_fmt f; };
static struct clipcell *clip;
static int nclip, clip_r0, clip_c0, clip_cut;
static char *clip_text;

static void clip_free(void)
{
	for (int i = 0; i < nclip; i++) free(clip[i].src);
	free(clip);
	clip = NULL;
	nclip = 0;
	free(clip_text);
	clip_text = NULL;
}

static void cmd_copy(int cut)
{
	edit_commit();
	int r0, c0, r1, c1;
	sel_box(&r0, &c0, &r1, &c1);
	if ((long)(r1 - r0 + 1) * (c1 - c0 + 1) > 100000) { da_say("Too many cells to copy."); return; }
	clip_free();
	clip = calloc((size_t)(r1 - r0 + 1) * (size_t)(c1 - c0 + 1), sizeof *clip);
	if (!clip) return;
	size_t cap = 4096, len = 0;
	char *t = malloc(cap);
	for (int r = r0; r <= r1; r++) {
		for (int c = c0; c <= c1; c++) {
			struct vs_cell *cl = vs_get(sh, r, c);
			struct clipcell *k = &clip[nclip++];
			k->dr = r - r0; k->dc = c - c0;
			if (cl) { k->src = cl->src ? strdup(cl->src) : NULL; k->f = cl->f; }
			char d[512];
			vs_display(cl, d, sizeof d);
			size_t dl = strlen(d);
			if (t && len + dl + 2 >= cap) { char *n = realloc(t, cap = (len + dl + 2) * 2); if (!n) { free(t); t = NULL; } else t = n; }
			if (t) { memcpy(t + len, d, dl); len += dl; t[len++] = c < c1 ? '\t' : '\n'; }
		}
	}
	if (t) { t[len] = 0; vwin_clip_set(win, t); clip_text = t; }
	clip_r0 = r0; clip_c0 = c0; clip_cut = cut;
	da_say("%s %d cell%s.", cut ? "Cut" : "Copied", nclip, nclip == 1 ? "" : "s");
}

static void cmd_paste(void)
{
	edit_commit();
	char *sys = vwin_clip_get(win);
	int ours = clip && clip_text && sys && !strcmp(sys, clip_text);
	if (!ours && !sys) return;
	checkpoint();
	if (ours) {
		if (clip_cut) for (int i = 0; i < nclip; i++) vs_set_src(sh, clip_r0 + clip[i].dr, clip_c0 + clip[i].dc, "");
		for (int i = 0; i < nclip; i++) {
			int r = cur_r + clip[i].dr, c = cur_c + clip[i].dc;
			if (r >= VS_ROWS || c >= VS_COLS) continue;
			char *m = clip[i].src ? vs_shift(clip[i].src, clip_cut ? 0 : r - (clip_r0 + clip[i].dr), clip_cut ? 0 : c - (clip_c0 + clip[i].dc)) : NULL;
			vs_set_src(sh, r, c, m ? m : "");
			free(m);
			struct vs_cell *cl = vs_cell(sh, r, c);
			if (cl) cl->f = clip[i].f;
		}
		if (clip_cut) { clip_cut = 0; free(clip_text); clip_text = NULL; }
	} else {
		int r = cur_r, c = cur_c;
		for (char *p = sys, *q; *p; p = q) {
			q = p + strcspn(p, "\t\n");
			char sep = *q;
			*q = 0;
			if (*p && p[strlen(p) - 1] == '\r') p[strlen(p) - 1] = 0;
			if (r < VS_ROWS && c < VS_COLS) vs_set_src(sh, r, c, p);
			if (sep == '\t') { c++; q++; }
			else if (sep == '\n') { r++; c = cur_c; q++; }
		}
	}
	free(sys);
	changed();
}

/* ---- charts ------------------------------------------------------------------------------------------------------------- */

static const uint32_t series_col[6] = { 0x4a7ac4, 0xe8833a, 0x3aa76d, 0xc0392b, 0x8e5cc2, 0x2bb3c0 };

static double cell_num(int r, int c, int *ok)
{
	struct vs_cell *cl = vs_get(sh, r, c);
	*ok = cl && cl->src && cl->src[0] && cl->kind == VC_NUM;
	return *ok ? cl->num : 0;
}

/* A filled pie slice from angle a0 to a1 (radians, clockwise from 12 o'clock), edges smoothed by 4 samples a pixel. */
static void pie_slice(struct vk_canvas *c, float cx, float cy, float rad, double a0, double a1, uint32_t col)
{
	int x0 = (int)(cx - rad - 1), x1 = (int)(cx + rad + 1), y0 = (int)(cy - rad - 1), y1 = (int)(cy + rad + 1);
	for (int y = y0 < vk_top(c) ? vk_top(c) : y0; y <= y1 && y < vk_bottom(c); y++) {
		uint32_t *row = vk_row(c, y);
		for (int x = x0 < 0 ? 0 : x0; x <= x1 && x < c->w; x++) {
			int cov = 0;
			for (int k = 0; k < 4; k++) {
				float px = (float)x + 0.25f + 0.5f * (float)(k & 1) - cx, py = (float)y + 0.25f + 0.5f * (float)(k >> 1) - cy;
				if (px * px + py * py > rad * rad) continue;
				double a = atan2(px, -py);
				if (a < 0) a += 2 * M_PI;
				if (a >= a0 && a < a1) cov++;
			}
			if (cov) row[x] = vk_blend(row[x], VK_RGB(col), (unsigned)(cov * 255 / 4));
		}
	}
}

static void draw_chart(struct vk_canvas *cv, const struct vs_chart *ch, int sel)
{
	int ox = G.grid_x + s_(RHDR_W) - col_x(0), oy = G.grid_y + s_(HDR_H) - row_y(0);
	int x = ox + s_(ch->x), y = oy + s_(ch->y), w = s_(ch->w), h = s_(ch->h);
	vk_rrect_border(cv, (float)x, (float)y, (float)w, (float)h, (float)s_(8), (float)(sel ? s_(2) : s_(1)), C_TILE, sel ? C_SEL_LINE : C_BORDER);
	if (sel) vk_rrect(cv, (float)(x + w - s_(10)), (float)(y + h - s_(10)), (float)s_(8), (float)s_(8), (float)s_(2), C_SEL_LINE);
	int head = row_is_header(ch->r0, ch->c0, ch->c1) ? 1 : 0;
	int labels = ch->c1 > ch->c0 ? 1 : 0;                       /* the first column names the points */
	int r0 = ch->r0 + head, nser = ch->c1 - ch->c0 + 1 - labels;
	if (nser > 6) nser = 6;
	int npt = ch->r1 - r0 + 1;
	if (npt > 200) npt = 200;
	int title_h = s_(30);
	vk_text(cv, ui.font, VK_SEMIBOLD, s_(13), x + s_(12), y + s_(4), title_h, ch->title[0] ? ch->title : (ch->kind == CH_PIE ? "Pie chart" : ch->kind == CH_LINE ? "Line chart" : "Bar chart"), C_TEXT, w - s_(24));
	if (npt <= 0 || nser <= 0) return;
	int keyed = ch->kind != CH_PIE && (nser > 1 || head);       /* bars and lines with a key along the bottom */
	int px = x + s_(44), py = y + title_h + s_(6), pw = w - s_(56), ph = h - title_h - s_(keyed ? 52 : 40);
	if (pw < s_(40) || ph < s_(30)) return;
	if (ch->kind == CH_PIE) {
		double total = 0;
		int ok;
		for (int i = 0; i < npt; i++) { double v = cell_num(r0 + i, ch->c0 + labels, &ok); if (ok && v > 0) total += v; }
		if (total <= 0) return;
		float rad = (float)(ph < pw / 2 ? ph : pw / 2) / 2.0f;
		float cx = (float)px + rad + s_(4), cy = (float)py + (float)ph / 2 + s_(10);
		double a = 0;
		int ly = py;
		for (int i = 0; i < npt; i++) {
			double v = cell_num(r0 + i, ch->c0 + labels, &ok);
			if (!ok || v <= 0) continue;
			double a1 = a + v / total * 2 * M_PI;
			uint32_t col = series_col[i % 6] ^ (uint32_t)((i / 6) * 0x202020);
			pie_slice(cv, cx, cy, rad, a, a1, col);
			a = a1;
			if (ly < py + ph) {                           /* the key */
				char name[96], t[140];
				if (labels) vs_display(vs_get(sh, r0 + i, ch->c0), name, sizeof name); else snprintf(name, sizeof name, "%d", i + 1);
				snprintf(t, sizeof t, "%s (%.0f%%)", name, v / total * 100);
				int kx = (int)(cx + rad) + s_(20);
				vk_rrect(cv, (float)kx, (float)(ly + s_(6)), (float)s_(10), (float)s_(10), (float)s_(2), VK_RGB(col));
				vk_text(cv, ui.font, VK_REGULAR, s_(11), kx + s_(16), ly, s_(22), t, C_TEXT, x + w - kx - s_(24));
				ly += s_(20);
			}
		}
		return;
	}
	/* bars and lines: the value axis from min(0, smallest) to the largest */
	double lo = 0, hi = 0;
	int ok;
	for (int sidx = 0; sidx < nser; sidx++)
		for (int i = 0; i < npt; i++) {
			double v = cell_num(r0 + i, ch->c0 + labels + sidx, &ok);
			if (!ok) continue;
			if (v < lo) lo = v;
			if (v > hi) hi = v;
		}
	if (hi == lo) hi = lo + 1;
	double step = pow(10, floor(log10((hi - lo) / 4)));
	if ((hi - lo) / step > 8) step *= 2.5;
	if ((hi - lo) / step > 8) step *= 2;
	lo = floor(lo / step) * step;
	hi = ceil(hi / step) * step;
	for (double t = lo; t <= hi + step / 2; t += step) {
		int ty = py + ph - (int)((t - lo) / (hi - lo) * ph);
		vk_rrect(cv, (float)px, (float)ty, (float)pw, 1, 0, C_LINE);
		char lab[32];
		snprintf(lab, sizeof lab, "%g", fabs(t) < step / 1e6 ? 0.0 : t);
		int tw = vk_text_width(ui.font, VK_REGULAR, s_(10), lab);
		vk_text(cv, ui.font, VK_REGULAR, s_(10), px - s_(6) - tw, ty - s_(8), s_(16), lab, C_TEXT2, s_(40));
	}
	int zero_y = py + ph - (int)((0 - lo) / (hi - lo) * ph);
	float slot = (float)pw / (float)npt;
	for (int i = 0; i < npt; i++) {                           /* the names under the axis */
		char name[64];
		if (labels) vs_display(vs_get(sh, r0 + i, ch->c0), name, sizeof name); else snprintf(name, sizeof name, "%d", i + 1);
		if (slot < s_(18) && i % (int)(s_(18) / slot + 1)) continue;
		int tw = vk_text_width(ui.font, VK_REGULAR, s_(10), name);
		if (tw > (int)slot - s_(2)) tw = (int)slot - s_(2);
		vk_text(cv, ui.font, VK_REGULAR, s_(10), px + (int)(slot * (float)i + slot / 2) - tw / 2, py + ph + s_(4), s_(16), name, C_TEXT2, (int)slot);
	}
	for (int sidx = 0; sidx < nser; sidx++) {
		uint32_t col = VK_RGB(series_col[sidx]);
		float bw = slot * 0.7f / (float)nser;
		float lx = 0, ly = 0;
		int have = 0;
		for (int i = 0; i < npt; i++) {
			double v = cell_num(r0 + i, ch->c0 + labels + sidx, &ok);
			if (!ok) { have = 0; continue; }
			int vy = py + ph - (int)((v - lo) / (hi - lo) * ph);
			if (ch->kind == CH_BAR) {
				float bx = (float)px + slot * (float)i + slot * 0.15f + bw * (float)sidx;
				int top = vy < zero_y ? vy : zero_y, bot = vy < zero_y ? zero_y : vy;
				vk_rrect(cv, bx, (float)top, bw - (float)s_(1), (float)(bot - top), 0, col);
			} else {
				float cx = (float)px + slot * (float)i + slot / 2;
				if (have) vk_line(cv, lx, ly, cx, (float)vy, (float)s_(2), col);
				vk_circle(cv, cx, (float)vy, (float)s_(3), col);
				lx = cx; ly = (float)vy; have = 1;
			}
		}
		if (nser > 1 || head) {                                /* the key, along the bottom */
			char name[64] = "";
			if (head) vs_display(vs_get(sh, ch->r0, ch->c0 + labels + sidx), name, sizeof name);
			if (!name[0]) snprintf(name, sizeof name, "Series %d", sidx + 1);
			int kx = px + sidx * s_(110);
			if (kx + s_(100) > x + w) break;
			vk_rrect(cv, (float)kx, (float)(y + h - s_(16)), (float)s_(10), (float)s_(10), (float)s_(2), col);
			vk_text(cv, ui.font, VK_REGULAR, s_(10), kx + s_(14), y + h - s_(20), s_(18), name, C_TEXT, s_(90));
		}
	}
}

static int chart_at(int wx, int wy, int *corner)
{
	int ox = G.grid_x + s_(RHDR_W) - col_x(0), oy = G.grid_y + s_(HDR_H) - row_y(0);
	for (int i = sh->ncharts - 1; i >= 0; i--) {
		const struct vs_chart *ch = &sh->chart[i];
		int x = ox + s_(ch->x), y = oy + s_(ch->y), w = s_(ch->w), h = s_(ch->h);
		if (wx >= x && wx < x + w && wy >= y && wy < y + h) {
			*corner = wx >= x + w - s_(16) && wy >= y + h - s_(16);
			return i;
		}
	}
	return -1;
}

/* ---- insert function ---------------------------------------------------------------------------------------------------- */

static void fx_start(void)
{
	const struct vs_cell *cl = vs_get(sh, cur_r, cur_c);
	const char *src = editing ? edit_buf : cl && cl->src ? cl->src : "";
	vui_buf_set(&fx_input, &fx_capacity, VS_MAX_SRC + 1, *src == '=' ? src : "=");
	fx_search[0] = 0;
	fx_selected = fx_top = fx_total = fx_wheel = 0;
	fx_search_id = fx_input_id = -1;
	fx_open = fx_fresh = 1;
	popup = P_NONE;
	vwin_redraw(win);
}

static void fx_close(void)
{
	fx_open = 0;
	vui_buf_free(&fx_input, &fx_capacity);
	vui_focus(&ui, -1);
}

static void fx_choose(const struct vs_function *fn)
{
	char formula[64];
	snprintf(formula, sizeof formula, "=%s()", fn->name);
	vui_buf_set(&fx_input, &fx_capacity, VS_MAX_SRC + 1, formula);
	vui_focus(&ui, fx_input_id);
	ui.cursor = ui.anchor = (int)strlen(fx_input) - 1;
	if (ui.cursor < 0) ui.cursor = ui.anchor = 0;
}

static void fx_limit(void)
{
	int last_top = fx_total > FX_ROWS ? fx_total - FX_ROWS : 0;
	if (fx_top > last_top) fx_top = last_top;
	if (fx_top < 0) fx_top = 0;
}

static int fx_match(const struct vs_function *fn)
{
	return !*fx_search || strcasestr(fn->name, fx_search) ||
	       strcasestr(vs_category_name(fn->category), fx_search) || strcasestr(fn->description, fx_search);
}

static void fx_panel(struct vk_canvas *c)
{
	int w = c->w < s_(624) ? c->w - s_(24) : s_(600);
	int x0 = (c->w - w) / 2, y0 = (c->h - s_(386)) / 2;
	int x = x0 + s_(18), y = y0 + s_(12), width = w - s_(36);
	vk_rrect(c, 0, 0, (float)c->w, (float)c->h, 0, VK_RGBA(0x14161c, 0x90));
	vk_rrect_border(c, (float)x0, (float)y0, (float)w, (float)s_(386), (float)s_(12),
	                1, C_PANEL, C_BORDER);
	char cell[16], title[48];
	vs_refname(cur_r, cur_c, cell);
	snprintf(title, sizeof title, "Insert Function · %s", cell);
	vui_text(&ui, x, y, s_(28), title, s_(18), C_TEXT, VK_SEMIBOLD, width);

	fx_search_id = ui.nid;
	if (fx_fresh) {
		fx_fresh = 0;
		vui_focus_next(&ui);
	}
	char previous[sizeof fx_search];
	memcpy(previous, fx_search, sizeof previous);
	int search_key = vui_field(&ui, R(x, y + s_(35), width, s_(32)), fx_search, sizeof fx_search, 0, "Search functions");
	if (strcmp(previous, fx_search)) fx_top = fx_selected = 0;

	/* Draw the formula field before the variable-length list so its widget number stays fixed. */
	fx_input_id = ui.nid;
	int formula_key = vui_field_grow(&ui, R(x, y + s_(292), width, s_(32)),
	                                &fx_input, &fx_capacity, VS_MAX_SRC + 1, 0, "=FUNCTION(arguments)");
	vui_text(&ui, x, y + s_(271), s_(21), "Formula", s_(12), C_TEXT2, VK_SEMIBOLD, width);

	const struct vs_function *fn, *selected = NULL;
	int count = 0;
	for (size_t i = 0; (fn = vs_function_at(i)); i++) count += fx_match(fn) != 0;
	fx_total = count;
	fx_limit();
	int match = 0;
	for (size_t i = 0; (fn = vs_function_at(i)); i++) {
		if (!fx_match(fn)) continue;
		if (match == fx_selected) selected = fn;
		if (match >= fx_top && match < fx_top + FX_ROWS) {
			struct vui_rect row = R(x, y + s_(74 + 23 * (match - fx_top)), width, s_(23));
			if (vui_row(&ui, row, match == fx_selected, (float)s_(5))) {
				fx_selected = match;
				selected = fn;
				fx_choose(fn);
			}
			vui_text(&ui, row.x + s_(8), row.y, row.h, fn->name, s_(13), C_TEXT, VK_SEMIBOLD, width - s_(140));
			vui_text(&ui, row.x + width - s_(122), row.y, row.h, vs_category_name(fn->category),
			         s_(12), C_TEXT2, VK_REGULAR, s_(114));
		}
		match++;
	}
	if (!fx_total) vui_text(&ui, x, y + s_(74), s_(23), "No matching functions", s_(13), C_TEXT2, VK_REGULAR, width);
	if (fx_total > FX_ROWS) {
		char position[48];
		snprintf(position, sizeof position, "%d–%d of %d", fx_top + 1, fx_top + FX_ROWS, fx_total);
		int z = y + s_(334);
		if (vui_button(&ui, R(x, z, s_(30), s_(28)), "↑", 0, fx_top > 0)) fx_top -= FX_ROWS;
		if (vui_button(&ui, R(x + s_(34), z, s_(30), s_(28)), "↓", 0, fx_top + FX_ROWS < fx_total)) fx_top += FX_ROWS;
		vui_text(&ui, x + s_(74), z, s_(28), position, s_(12), C_TEXT2, VK_REGULAR, s_(110));
		fx_limit();
	}
	if (selected) {
		char signature[180];
		snprintf(signature, sizeof signature, "%s(%s)", selected->name, selected->arguments);
		vui_text(&ui, x, y + s_(214), s_(22), signature, s_(13), C_TEXT, VK_SEMIBOLD, width);
		vui_text(&ui, x, y + s_(238), s_(24), selected->description, s_(13), C_TEXT2, VK_REGULAR, width);
		if (search_key > 0) fx_choose(selected);
	}
	int cancel = vui_button(&ui, R(x + width - s_(192), y + s_(334), s_(90), s_(28)), "Cancel", 0, 1);
	int ready = fx_input[0] && (fx_input[0] != '=' || fx_input[1]);
	int insert = vui_button(&ui, R(x + width - s_(92), y + s_(334), s_(92), s_(28)), "Insert", 1, ready);
	if (cancel || formula_key < 0 || search_key < 0) fx_close();
	else if (ready && (insert || formula_key > 0)) {
		if (fx_input[0] == '=') edit_start(fx_input);
		else {
			char formula[VS_MAX_SRC + 1];
			snprintf(formula, sizeof formula, "=%.*s", VS_MAX_SRC - 1, fx_input);
			edit_start(formula);
		}
		edit_commit();
		fx_close();
	}
}

/* ---- the toolbar -------------------------------------------------------------------------------------------------------- */

static int tool_btn(struct vui_rect r, int active, int enabled)
{
	int smx = ui.mx, smy = ui.my;
	if (!enabled) ui.mx = ui.my = -1;
	int c = vui_row(&ui, r, active, (float)s_(8));
	ui.mx = smx; ui.my = smy;
	return enabled ? c : 0;
}

static void label_btn(struct vk_canvas *c, struct vui_rect r, const char *t, int active, int on_click)
{
	(void)active; (void)on_click;
	int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), t);
	vk_text(c, ui.font, VK_REGULAR, s_(13), r.x + (r.w - tw) / 2, r.y, r.h, t, C_TEXT, r.w);
}

static void open_popup(int p, struct vui_rect r) { popup = popup == p ? P_NONE : p; pop_anchor = r; }

static const char *const numfmt_name[4] = { "General", "Number", "Percent", "Pounds (\xc2\xa3)" };

static void start_find(void)
{
	edit_commit();
	popup = P_FIND;
	vui_focus_next(&ui);
}

static void find_cell(int backward)
{
	if (!*find_text) return;
	const struct vs_cell *cell = vs_find(sh, find_text, cur_r, cur_c, backward, hidden);
	if (!cell) { da_say("No matching visible cell."); return; }
	move_to(cell->r, cell->c, 0);
	char address[16];
	vs_refname(cell->r, cell->c, address);
	da_say("Found in %s", address);
}

static void toolbar(struct vk_canvas *c)
{
	int s = win->scale, bw = s_(BTN);
	static int tab = 1;
	static const char *const tasks[] = { "File", "Home", "Insert", "Formulas", "Data" };
	int action = rb_header(&ui,da.sp->name,da_base(da.file_path),da.modified || editing,nundo,nredo,tasks,
	                       sizeof tasks / sizeof tasks[0],&tab,"Excel (.xlsx)");
	if (action) {
		edit_commit();
		switch (action) {
		case RB_SAVE: da_cmd_save(0); break;
		case RB_UNDO: case RB_REDO: undo_redo(action == RB_REDO); break;
		case RB_NEW: da_launch(da.sp->app_id,NULL); break;
		case RB_OPEN: da_cmd_open(); break;
		case RB_AS: da_cmd_save(1); break;
		case RB_EXPORT: da_cmd_export(); break;
		}
	}
	struct vui_rect menu = R(c->w-44*s,7*s,34*s,34*s);
	if (vui_kebab(&ui,menu,popup == P_MENU)) open_popup(P_MENU,menu);
	if (!tab) return;
	if (tab == 2) {
		rb_group(&ui,0,276,chart_sel >= 0 ? "Change chart type" : "Insert chart");
		static const char *const kinds[] = { "Bar", "Line", "Pie" };
		for (int i=0; i<3; i++)
			if (rb_cmd(&ui,10+i*86,-1,84,VK_ICON_ACTIVITY,kinds[i],chart_sel>=0 && sh->chart[chart_sel].kind==i,1)) cmd_chart(i);
		rb_group(&ui,276,166,"Formula");
		if (rb_cmd(&ui,286,-1,146,VK_ICON_SHEET,"Insert function",0,1)) fx_start();
		return;
	}
	if (tab == 3) {
		rb_group(&ui,0,242,"Functions");
		if (rb_cmd(&ui,10,-1,130,VK_ICON_SHEET,"Insert function",0,1)) fx_start();
		if (rb_cmd(&ui,142,-1,90,VK_ICON_PLUS,"AutoSum",0,1)) cmd_autosum();
		rb_group(&ui,242,150,"Copy formulas");
		if (rb_cmd(&ui,252,0,130,VK_ICON_DOWNLOAD,"Fill down",0,1)) cmd_fill(0);
		if (rb_cmd(&ui,252,1,130,VK_ICON_COPY,"Fill right",0,1)) cmd_fill(1);
		return;
	}
	int wide = c->w/s >= 820;
	if (tab == 1) {
	const struct vs_fmt *f = cur_fmt();
		int left = wide ? 158 : 0;
		if (wide) {
			rb_group(&ui,0,left,"Clipboard");
			if (rb_cmd(&ui,6,-1,64,VK_ICON_PASTE,"Paste",0,1)) cmd_paste();
			if (rb_cmd(&ui,72,0,80,VK_ICON_CUT,"Cut",0,1)) cmd_copy(1);
			if (rb_cmd(&ui,72,1,80,VK_ICON_COPY,"Copy",0,1)) cmd_copy(0);
		}
		rb_group(&ui,left,94,"Font");
		rb_group(&ui,left+94,134,"Alignment");
		rb_group(&ui,left+228,216,"Number");
		{
			int x = (left+10)*s, y = 86*s;
			static const char *const lab[2] = { "B", "I" };
			for (int i = 0; i < 2; i++) {
				struct vui_rect r = R(x, y, bw, bw);
				int fl = i ? VS_ITALIC : VS_BOLD, on = (f->flags & fl) != 0;
				if (tool_btn(r, on, 1)) { edit_commit(); each_selected(f_flag, on ? -fl : fl, 1); }
				int st = i ? VK_ITALIC : VK_SEMIBOLD, tw = vk_text_width(ui.font, st, 16 * s, lab[i]);
				vk_text(c, ui.font, st, 16 * s, r.x + (r.w - tw) / 2, r.y, r.h, lab[i], C_TEXT, tw + 4);
				x += bw + 4 * s;
			}
		}
		{
			int x = (left+10)*s, y = 123*s;
			struct vui_rect r = R(x, y, bw, bw);
			if (tool_btn(r, popup == P_TCOL, 1)) open_popup(P_TCOL, r);
			int tw = vk_text_width(ui.font, VK_SEMIBOLD, 15 * s, "A");
			vk_text(c, ui.font, VK_SEMIBOLD, 15 * s, r.x + (r.w - tw) / 2, r.y - 3 * s, r.h, "A", C_TEXT, tw + 4);
			vk_rrect(c, (float)(r.x + 9 * s), (float)(r.y + r.h - 10 * s), (float)(r.w - 18 * s), (float)(4 * s), (float)(2 * s), VK_RGB(f->col ? vs_palette[f->col] : LOOK_TEXT));
			r = R(x + bw + 4 * s, y, bw, bw);
			if (tool_btn(r, popup == P_FILL, 1)) open_popup(P_FILL, r);
			vk_rrect_border(c, (float)(r.x + 9 * s), (float)(r.y + 9 * s), (float)(r.w - 18 * s), (float)(r.h - 18 * s), (float)(4 * s), (float)s,
			                f->fill ? VK_RGB(vs_fills[(f->fill - 1) % VS_NCOLOURS]) : VK_RGBA(0, 0), C_TEXT);
		}
		{
			int x = (left+106)*s, y = 86*s;
			for (int i = 0; i < 3; i++) {
				struct vui_rect r = R(x, y, bw, bw);
				if (tool_btn(r, f->align == i + 1, 1)) { edit_commit(); each_selected(f_align, f->align == i + 1 ? VA_AUTO : i + 1, 1); }
				for (int k = 0; k < 4; k++) {                    /* lines of text: left, centre, right */
					int l = (k % 2 ? 10 : 16) * s, lx = i == 0 ? r.x + 9 * s : i == 1 ? r.x + (r.w - l) / 2 : r.x + r.w - 9 * s - l;
					vk_rrect(c, (float)lx, (float)(r.y + 10 * s + k * 4 * s), (float)l, (float)(3 * s) / 2, 0, C_TEXT);
				}
				x += bw + 4 * s;
			}
		}
		{
			int x = (left+238)*s, y = 86*s;
			struct vui_rect r = R(x, y, 112 * s, bw);
			if (tool_btn(r, popup == P_NUM, 1)) open_popup(P_NUM, r);
			vk_text(c, ui.font, VK_REGULAR, 13 * s, r.x + 10 * s, r.y, r.h, numfmt_name[f->num & 3], C_TEXT, r.w - 30 * s);
			vk_line(c, (float)(r.x + r.w - 18 * s), (float)(r.y + 15 * s), (float)(r.x + r.w - 14 * s), (float)(r.y + 19 * s), (float)s * 1.5f, C_TEXT);
			vk_line(c, (float)(r.x + r.w - 14 * s), (float)(r.y + 19 * s), (float)(r.x + r.w - 10 * s), (float)(r.y + 15 * s), (float)s * 1.5f, C_TEXT);
			x += 116 * s;

			for (int i = 0; i < 2; i++) {
				struct vui_rect d = R(x, y, 38 * s, bw);
				if (tool_btn(d, 0, 1)) { edit_commit(); each_selected(f_dec, i ? 1 : -1, 1); }
				label_btn(c, d, i ? "+.0" : "-.0", 0, 0);
				x += 40 * s;
			}
		}
		{
			if (rb_cmd(&ui,left+106,1,110,VK_ICON_NONE,"Automatic",f->align==VA_AUTO,1)) {
				edit_commit();
				each_selected(f_align,VA_AUTO,1);
			}
			if (rb_cmd(&ui,left+238,1,94,VK_ICON_NONE,"Percent",f->num==VN_PERCENT,1)) {
				edit_commit();
				each_selected(f_num,VN_PERCENT,1);
			}
			if (rb_cmd(&ui,left+332,1,100,VK_ICON_NONE,"Currency",f->num==VN_POUNDS,1)) {
				edit_commit();
				each_selected(f_num,VN_POUNDS,1);
			}
		}
	}
	int start = tab == 1 ? (wide ? 602 : 444) : 0;
	rb_group(&ui,start,192,"Sort and filter");
	if (rb_cmd(&ui,start+6,0,92,VK_ICON_UP,"A to Z",0,1)) cmd_sort(0);
	if (rb_cmd(&ui,start+6,1,92,VK_ICON_DOWNLOAD,"Z to A",0,1)) cmd_sort(1);
	{
		struct vui_rect r = rb_rect(&ui,start+100,86,84,71);
		if (rb_cmd(&ui,start+100,-1,84,VK_ICON_SEARCH,"Filter",popup == P_FILTER || any_filter,1)) {
			edit_commit();
			filter_col = cur_c;
			snprintf(filter_buf, sizeof filter_buf, "%s", sh->filter[cur_c] ? sh->filter[cur_c] : "");
			filter_fresh = 1;
			open_popup(P_FILTER, r);
			if (popup == P_FILTER) vui_focus_next(&ui);
		}
		}
	if (tab == 4) {
		rb_group(&ui,356,110,"Editing");
		if (rb_cmd(&ui,366,-1,90,VK_ICON_SEARCH,"Find",popup == P_FIND,1)) start_find();
		rb_group(&ui,192,164,"Selection");
		if (rb_cmd(&ui,202,0,144,VK_ICON_SHEET,"Go to range",0,1)) go_to_start();
		if (rb_cmd(&ui,202,1,144,VK_ICON_NONE,"Clear filters",0,any_filter)) {
			edit_commit();
			checkpoint();
			for (int k=0; k<VS_COLS; k++) vs_set_filter(sh,k,NULL);
			changed();
		}
	} else if (c->w/s >= start+306) {
		rb_group(&ui,start+192,112,"Functions");
		if (rb_cmd(&ui,start+202,-1,92,VK_ICON_PLUS,"AutoSum",0,1)) cmd_autosum();
	}
	if (tab == 1 && c->w/s >= start+420) {
		start += 112;
		rb_group(&ui,start+192,112,"Charts");
		if (rb_cmd(&ui,start+202,-1,92,VK_ICON_ACTIVITY,chart_sel >= 0 ? "Chart type" : "Chart",popup==P_CHART,1))
			open_popup(P_CHART,rb_rect(&ui,start+202,86,92,71));
	}
	vk_rrect(c, 0, (float)(G.tb_h - s), (float)c->w, 1, 0, C_LINE);
}

/* ---- popups ------------------------------------------------------------------------------------------------------------- */

static void pop_geom(int *px, int *py, int *pw, int *ph, int *n)
{
	int s = win->scale;
	if (popup == P_FIND) {
		*pw = 412*s; *ph = 90*s; *px = win->w - *pw - 12*s; *py = 84*s; *n = 0;
		return;
	}
	*n = popup == P_MENU ? 5 : popup == P_NUM ? 4 : popup == P_CHART ? 3 : 0;
	if (popup == P_TCOL || popup == P_FILL) { *pw = 4 * 30 * s + 5 * 6 * s; *ph = (popup == P_FILL ? 3 : 2) * 30 * s + (popup == P_FILL ? 4 : 3) * 6 * s; }
	else if (popup == P_FILTER) { *pw = 320 * s; *ph = 150 * s; }
	else { *pw = (popup == P_MENU ? 240 : 170) * s; *ph = *n * 36 * s + 8 * s; }
	*px = pop_anchor.x;
	*py = pop_anchor.y + pop_anchor.h + 4 * s;
	if (*px + *pw > win->w - 6 * s) *px = win->w - *pw - 6 * s;
	if (*px < 6 * s) *px = 6 * s;
}

static void draw_popup(struct vk_canvas *c)
{
	if (popup == P_NONE) { filter_fid = -1; return; }
	int s = win->scale, px, py, pw, ph, n;
	pop_geom(&px, &py, &pw, &ph, &n);
	vk_rrect_border(c, (float)px, (float)py, (float)pw, (float)ph, (float)(10 * s), 1, C_TILE, C_BORDER);
	if (popup == P_FIND) {
		vui_text(&ui,px+12*s,py+4*s,30*s,"Find in visible cells and formulas",13*s,C_TEXT,VK_SEMIBOLD,360*s);
		int id = ui.nid, y = py+40*s;
		int key = vui_field(&ui,R(px+12*s,y,180*s,34*s),find_text,sizeof find_text,0,"Find  (Ctrl+F)");
		int prev = vui_button(&ui,R(px+200*s,y,92*s,34*s),"Previous",0,*find_text);
		int next = vui_button(&ui,R(px+298*s,y,64*s,34*s),"Next",1,*find_text);
		if (vui_button(&ui,R(px+368*s,y,34*s,34*s),"×",0,1) || key == -1) {
			popup = P_NONE;
			vui_focus(&ui,-1);
		} else if (prev || next || key == 1) {
			find_cell(prev);
			vui_focus(&ui,id);
		}
		return;
	}
	if (popup == P_TCOL || popup == P_FILL) {
		int sw = 30 * s, fill = popup == P_FILL, pick = -1;
		const struct vs_fmt *f = cur_fmt();
		int cnt = fill ? VS_NCOLOURS + 1 : VS_NCOLOURS;
		for (int i = 0; i < cnt; i++) {
			struct vui_rect r = R(px + 6 * s + (i % 4) * (sw + 6 * s), py + 6 * s + (i / 4) * (sw + 6 * s), sw, sw);
			int cur = fill ? f->fill == (i < VS_NCOLOURS ? i + 1 : 0) : f->col == i;
			if (vui_row(&ui, r, cur, (float)(8 * s))) pick = i;
			if (fill && i == VS_NCOLOURS) {                  /* no fill */
				vk_rrect_border(c, (float)(r.x + 5 * s), (float)(r.y + 5 * s), (float)(sw - 10 * s), (float)(sw - 10 * s), (float)(6 * s), (float)s, VK_RGBA(0, 0), C_TEXT2);
				vk_line(c, (float)(r.x + 8 * s), (float)(r.y + sw - 8 * s), (float)(r.x + sw - 8 * s), (float)(r.y + 8 * s), (float)s, C_TEXT2);
			} else vk_rrect(c, (float)(r.x + 5 * s), (float)(r.y + 5 * s), (float)(sw - 10 * s), (float)(sw - 10 * s), (float)(6 * s), VK_RGB(fill ? vs_fills[i] : vs_palette[i]));
		}
		if (pick >= 0) { popup = P_NONE; edit_commit(); if (fill) each_selected(f_fill, pick < VS_NCOLOURS ? pick + 1 : 0, 1); else each_selected(f_col, pick, 1); }
		return;
	}
	if (popup == P_FILTER) {
		char cn[4], t[120];
		vs_colname(filter_col, cn);
		snprintf(t, sizeof t, "Show rows where column %s contains", cn);
		vui_text(&ui, px + 14 * s, py + 8 * s, 24 * s, t, 13 * s, C_TEXT, VK_REGULAR, pw - 28 * s);
		filter_fid = ui.nid;
		int r = vui_field(&ui, R(px + 14 * s, py + 38 * s, pw - 28 * s, 36 * s), filter_buf, sizeof filter_buf, 0, "Text (empty: all rows)");
		if (filter_fresh) { filter_fresh = 0; ui.anchor = 0; ui.cursor = (int)strlen(filter_buf); vwin_redraw(win); }
		int bw2 = 88 * s, by = py + ph - 46 * s;
		int apply = r == 1 || vui_button(&ui, R(px + pw - 14 * s - bw2, by, bw2, 34 * s), "Apply", 1, 1);
		int clear_all = vui_button(&ui, R(px + 14 * s, by, 120 * s, 34 * s), "Clear all", 0, any_filter);
		if (r == -1) { popup = P_NONE; vui_focus(&ui, -1); }
		if (apply || clear_all) {
			checkpoint();
			if (clear_all) for (int k = 0; k < VS_COLS; k++) vs_set_filter(sh, k, NULL);
			else vs_set_filter(sh, filter_col, filter_buf);
			popup = P_NONE;
			vui_focus(&ui, -1);
			changed();
			if (row_hidden(cur_r)) move_to(0, cur_c, 0);
			int shown = 0, rows, cols;
			vs_used(sh, &rows, &cols);
			for (int k = 1; k < rows; k++) if (!row_hidden(k)) shown++;
			if (any_filter) da_say("Filter on: %d of %d rows shown.", shown, rows > 1 ? rows - 1 : 0);
			else da_say("Filter off: all rows shown.");
		}
		return;
	}
	int pick = -1;
	const struct vs_fmt *f = cur_fmt();
	for (int i = 0; i < n; i++) {
		struct vui_rect r = R(px + 4 * s, py + 4 * s + i * 36 * s, pw - 8 * s, 36 * s);
		int cur = popup == P_NUM ? (f->num & 3) == i : popup == P_CHART && chart_sel >= 0 ? sh->chart[chart_sel].kind == i : 0;
		if (vui_row(&ui, r, cur, (float)(6 * s))) pick = i;
		static const char *const menu[] = { "Save as...", "Export to Excel (.xlsx)...",
		                                   "AutoSum   Alt+=", "Fill down   Ctrl+D", "Fill right   Ctrl+R" };
		static const char *const charts[3] = { "Bar chart", "Line chart", "Pie chart" };
		const char *t = popup == P_MENU ? menu[i] : popup == P_NUM ? numfmt_name[i] : charts[i];
		vui_text(&ui, r.x + 12 * s, r.y, r.h, t, 14 * s, C_TEXT, VK_REGULAR, r.w - 16 * s);
	}
	if (pick >= 0) {
		int which = popup;
		popup = P_NONE;
		edit_commit();
		if (which == P_MENU) {
			if (pick == 0) da_cmd_save(1);
			else if (pick == 1) da_cmd_export();
			else if (pick == 2) cmd_autosum();
			else cmd_fill(pick == 4);
		}
		else if (which == P_NUM) each_selected(f_num, pick, 1);
		else if (which == P_CHART) cmd_chart(pick);
	}
}

static int in_popup(int x, int y)
{
	int px, py, pw, ph, n;
	pop_geom(&px, &py, &pw, &ph, &n);
	return x >= px && x < px + pw && y >= py && y < py + ph;
}

/* ---- the formula bar, the grid and the status line --------------------------------------------------------------------------- */

static void formula_bar(struct vk_canvas *c, int blocked)
{
	int s = win->scale, y = G.fb_y;
	vk_rrect(c, 0, (float)y, (float)c->w, (float)s_(FB_H), 0, C_PANEL);
	name_fid = ui.nid;
	int focus = ui.focus;
	if (blocked) ui.focus = -1;
	if (ui.focus != -2 && ui.focus != name_fid) {
		int r0, c0, r1, c1;
		sel_box(&r0, &c0, &r1, &c1);
		vs_refname(cur_r, cur_c, name_buf);
		if (r0 != r1 || c0 != c1) {
			char a[16], b[16];
			vs_refname(r0, c0, a); vs_refname(r1, c1, b);
			snprintf(name_buf, sizeof name_buf, "%s:%s", a, b);
		}
	}
	int go = vui_field(&ui, R(8 * s, y + 5 * s, 96 * s, 28 * s), name_buf, sizeof name_buf, 0, "Go to");
	if (blocked) ui.focus = focus;
	if (go > 0) go_to_range();
	if (go < 0) vui_focus(&ui, -1);
	if (vui_button(&ui, R(108 * s, y + 5 * s, 28 * s, 28 * s), "ƒx", 0, 1)) fx_start();
	int fx = 140 * s, fw = c->w - fx - 8 * s;
	vk_rrect_border(c, (float)fx, (float)(y + 5 * s), (float)fw, (float)(28 * s), (float)(6 * s), editing ? s : 1, C_FIELD, editing ? C_ACCENT : C_BORDER);
	const char *t;
	if (editing) t = edit_buf;
	else { struct vs_cell *cl = vs_get(sh, cur_r, cur_c); t = cl && cl->src ? cl->src : ""; }
	vk_text(c, ui.font, VK_REGULAR, 14 * s, fx + 8 * s, y + 5 * s, 28 * s, t, C_TEXT, fw - 16 * s);
	if (editing) {
		char pre[VS_MAX_SRC + 1];
		snprintf(pre, sizeof pre, "%.*s", edit_cur, edit_buf);
		int cx = fx + 8 * s + vk_text_width(ui.font, VK_REGULAR, 14 * s, pre);
		if (cx < fx + fw - 4 * s) vk_rrect(c, (float)cx, (float)(y + 10 * s), (float)s * 1.5f, (float)(18 * s), 0, C_TEXT);
	}
	vk_rrect(c, 0, (float)(y + s_(FB_H) - s), (float)c->w, 1, 0, C_LINE);
}

static void grid(struct vk_canvas *c)
{
	int s = win->scale, x0 = G.grid_x, y0 = G.grid_y, W = G.grid_w, H = G.grid_h;
	int cx0 = x0 + s_(RHDR_W), cy0 = y0 + s_(HDR_H), rh = s_(ROW_H);
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)H, 0, C_GRID_BG);
	int r0, c0, r1, c1;
	sel_box(&r0, &c0, &r1, &c1);
	/* the columns shown */
	int ncols = 0, cols[400], cxs[400];
	for (int cc = left_col, x = cx0; cc < VS_COLS && x < x0 + W && ncols < 400; cc++) { cols[ncols] = cc; cxs[ncols] = x; ncols++; x += colw(cc); }
	/* the rows shown */
	int nrows = 0, rows[400], rys[400];
	for (int rr = top_row, y = cy0; rr < VS_ROWS && y < y0 + H && nrows < 400; rr++) { if (row_hidden(rr)) continue; rows[nrows] = rr; rys[nrows] = y; nrows++; y += rh; }
	/* cells: fill, then text (text may run over empty cells to its right, as in Excel) */
	for (int i = 0; i < nrows; i++)
		for (int k = 0; k < ncols; k++) {
			struct vs_cell *cl = vs_get(sh, rows[i], cols[k]);
			if (cl && cl->f.fill) vk_rrect(c, (float)cxs[k], (float)rys[i], (float)colw(cols[k]), (float)rh, 0, VK_RGB(vs_fills[(cl->f.fill - 1) % VS_NCOLOURS]));
			if (rows[i] >= r0 && rows[i] <= r1 && cols[k] >= c0 && cols[k] <= c1 && (r0 != r1 || c0 != c1))
				vk_rrect(c, (float)cxs[k], (float)rys[i], (float)colw(cols[k]), (float)rh, 0, C_SEL_FILL);
		}
	for (int k = 0; k < ncols; k++) vk_rrect(c, (float)(cxs[k] + colw(cols[k]) - s), (float)cy0, 1, (float)(y0 + H - cy0), 0, C_GRID_LINE);
	for (int i = 0; i < nrows; i++) vk_rrect(c, (float)cx0, (float)(rys[i] + rh - s), (float)(x0 + W - cx0), 1, 0, C_GRID_LINE);
	for (int i = 0; i < nrows; i++)
		for (int k = 0; k < ncols; k++) {
			if (editing && rows[i] == cur_r && cols[k] == cur_c) continue;
			struct vs_cell *cl = vs_get(sh, rows[i], cols[k]);
			if (!cl || !cl->src || !cl->src[0]) continue;
			char t[600];
			vs_display(cl, t, sizeof t);
			int st = ((cl->f.flags & VS_BOLD) ? VK_SEMIBOLD : 0) | ((cl->f.flags & VS_ITALIC) ? VK_ITALIC : 0);
			int px = s_(13), tw = vk_text_width(ui.font, st, px, t), cw = colw(cols[k]);
			int al = cl->f.align ? cl->f.align : (cl->kind == VC_NUM ? VA_RIGHT : cl->kind == VC_ERR ? VA_CENTRE : VA_LEFT);
			int room = cw - s_(10);
			if (al == VA_LEFT && cl->kind == VC_TEXT) {               /* over the empty cells to the right */
				for (int j = k + 1; j < ncols && tw > room; j++) {
					struct vs_cell *nx = vs_get(sh, rows[i], cols[j]);
					if (nx && nx->src && nx->src[0]) break;
					room += colw(cols[j]);
					if (nx && nx->f.fill) break;
				}
				if (tw < room) room = tw + s_(2);
			}
			if (cl->kind == VC_NUM && tw > cw - s_(8) && !cl->isbool) { snprintf(t, sizeof t, "###"); tw = vk_text_width(ui.font, st, px, t); }
			int tx = al == VA_RIGHT ? cxs[k] + cw - s_(5) - tw : al == VA_CENTRE ? cxs[k] + (cw - tw) / 2 : cxs[k] + s_(5);
			if (tx < cxs[k] + s_(2)) tx = cxs[k] + s_(2);
			int asc, desc;
			vk_text_metrics(ui.font, st, px, &asc, &desc);
			int base = rys[i] + (rh + asc - desc) / 2;
			int clip_w = al == VA_LEFT ? room + s_(5) : cw;
			if (cxs[k] + clip_w > x0 + W) clip_w = x0 + W - cxs[k];
			vk_text_at(c, ui.font, st, px, tx, base, t, (cl->f.col ? VK_RGB(vs_palette[cl->f.col % VS_NCOLOURS]) : cl->f.fill ? VK_RGB(vs_palette[0]) : C_TEXT), cxs[k], rys[i], clip_w, rh);
		}
	/* the current cell: its frame, and what is being typed into it */
	int fr = -1, fk = -1;
	for (int i = 0; i < nrows; i++) if (rows[i] == cur_r) fr = i;
	for (int k = 0; k < ncols; k++) if (cols[k] == cur_c) fk = k;
	if (fr >= 0 && fk >= 0) {
		int fx = cxs[fk], fy = rys[fr], fw = colw(cur_c);
		if (editing) {
			int tw = vk_text_width(ui.font, VK_REGULAR, s_(13), edit_buf) + s_(14);
			if (tw > fw) fw = tw > x0 + W - fx ? x0 + W - fx : tw;
			vk_rrect(c, (float)fx, (float)fy, (float)fw, (float)rh, 0, C_FIELD);
			int asc, desc;
			vk_text_metrics(ui.font, VK_REGULAR, s_(13), &asc, &desc);
			int base = fy + (rh + asc - desc) / 2;
			vk_text_at(c, ui.font, VK_REGULAR, s_(13), fx + s_(5), base, edit_buf, C_TEXT, fx, fy, fw, rh);
			char pre[VS_MAX_SRC + 1];
			snprintf(pre, sizeof pre, "%.*s", edit_cur, edit_buf);
			int kx = fx + s_(5) + vk_text_width(ui.font, VK_REGULAR, s_(13), pre);
			if (kx < fx + fw) vk_rrect(c, (float)kx, (float)(fy + s_(4)), (float)s * 1.5f, (float)(rh - s_(8)), 0, C_TEXT);
		}
		vk_rrect_border(c, (float)(fx - s), (float)(fy - s), (float)(fw + s), (float)(rh + s), 0, (float)(2 * s), VK_RGBA(0, 0), C_SEL_LINE);
	}
	/* the charts */
	for (int i = 0; i < sh->ncharts; i++) draw_chart(c, &sh->chart[i], i == chart_sel);
	/* the headings: column letters and row numbers, over everything */
	vk_rrect(c, (float)x0, (float)y0, (float)W, (float)s_(HDR_H), 0, C_HDR_BG);
	vk_rrect(c, (float)x0, (float)y0, (float)s_(RHDR_W), (float)H, 0, C_HDR_BG);
	for (int k = 0; k < ncols; k++) {
		char cn[4];
		vs_colname(cols[k], cn);
		int insel = cols[k] >= c0 && cols[k] <= c1;
		if (insel) vk_rrect(c, (float)cxs[k], (float)y0, (float)colw(cols[k]), (float)s_(HDR_H), 0, C_HOVER);
		int tw = vk_text_width(ui.font, VK_REGULAR, s_(12), cn);
		vk_text(c, ui.font, insel ? VK_SEMIBOLD : VK_REGULAR, s_(12), cxs[k] + (colw(cols[k]) - tw) / 2, y0, s_(HDR_H), cn, sh->filter[cols[k]] ? C_SEL_LINE : C_HDR_TEXT, colw(cols[k]));
		if (sh->filter[cols[k]]) vk_rrect(c, (float)(cxs[k] + colw(cols[k]) - s_(10)), (float)(y0 + s_(9)), (float)s_(6), (float)s_(6), (float)s_(3), C_SEL_LINE);
		vk_rrect(c, (float)(cxs[k] + colw(cols[k]) - s), (float)y0, 1, (float)s_(HDR_H), 0, C_BORDER);
	}
	for (int i = 0; i < nrows; i++) {
		char rn[12];
		snprintf(rn, sizeof rn, "%d", rows[i] + 1);
		int insel = rows[i] >= r0 && rows[i] <= r1;
		if (insel) vk_rrect(c, (float)x0, (float)rys[i], (float)s_(RHDR_W), (float)rh, 0, C_HOVER);
		int tw = vk_text_width(ui.font, VK_REGULAR, s_(12), rn);
		vk_text(c, ui.font, insel ? VK_SEMIBOLD : VK_REGULAR, s_(12), x0 + (s_(RHDR_W) - tw) / 2, rys[i], rh, rn,
		        i + 1 < nrows && rows[i + 1] != rows[i] + 1 ? C_SEL_LINE : C_HDR_TEXT, s_(RHDR_W));   /* blue: rows hidden below */
		vk_rrect(c, (float)x0, (float)(rys[i] + rh - s), (float)s_(RHDR_W), 1, 0, C_BORDER);
	}
	vk_rrect(c, (float)x0, (float)y0, (float)s_(RHDR_W), (float)s_(HDR_H), 0, C_HDR_BG);
	vk_rrect(c, (float)x0, (float)(cy0 - s), (float)W, 1, 0, C_BORDER);
	vk_rrect(c, (float)(cx0 - s), (float)y0, 1, (float)H, 0, C_BORDER);
}

static void status_line(struct vk_canvas *c)
{
	int s = win->scale, y = G.st_y;
	vk_rrect(c, 0, (float)y, (float)c->w, (float)s_(ST_H), 0, C_PANEL);
	vk_rrect(c, 0, (float)y, (float)c->w, 1, 0, C_LINE);
	char left[400];
	if (da.status[0]) snprintf(left, sizeof left, "%s", da.status);
	else snprintf(left, sizeof left, "%s%s", da.file_path[0] ? da_base(da.file_path) : "Not saved yet", da.modified ? "  -  unsaved changes" : "");
	vk_text(c, ui.font, VK_REGULAR, 12 * s, 12 * s, y, s_(ST_H), left, C_TEXT2, c->w / 2);
	int r0, c0, r1, c1;
	sel_box(&r0, &c0, &r1, &c1);
	if ((r0 != r1 || c0 != c1) && (long)(r1 - r0 + 1) * (c1 - c0 + 1) <= 100000) {
		double sum = 0;
		long n = 0, filled = 0;
		for (int i = 0; i < sh->n; i++) {
			struct vs_cell *cl = sh->cells[i];
			if (cl->r < r0 || cl->r > r1 || cl->c < c0 || cl->c > c1 || !cl->src || !cl->src[0] || row_hidden(cl->r)) continue;
			filled++;
			if (cl->kind == VC_NUM && !cl->isbool) { sum += cl->num; n++; }
		}
		char t[160];
		if (n) snprintf(t, sizeof t, "Sum %.10g    Average %.10g    Count %ld", sum, sum / (double)n, filled);
		else snprintf(t, sizeof t, "Count %ld", filled);
		int tw = vk_text_width(ui.font, VK_REGULAR, 12 * s, t);
		vk_text(c, ui.font, VK_REGULAR, 12 * s, c->w - 12 * s - tw, y, s_(ST_H), t, C_TEXT2, c->w / 2);
	}
}

static void relayout(void)
{
	G.tb_h = s_(RIBBON_H);
	G.fb_y = G.tb_h;
	G.grid_x = 0;
	G.grid_y = G.fb_y + s_(FB_H);
	G.grid_w = win->w;
	G.st_y = win->h - s_(ST_H);
	G.grid_h = G.st_y - G.grid_y;
}

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	relayout();
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	int smx = ui.mx, smy = ui.my;
	int blocked = da_modal() || popup != P_NONE || fx_open;
	if (blocked) ui.mx = ui.my = -1;
	int popup_before = popup;
	grid(c);
	formula_bar(c, blocked);
	toolbar(c);
	status_line(c);
	int opened_now = popup != popup_before;
	if (blocked) { ui.mx = smx; ui.my = smy; }
	if (fx_open) fx_panel(c);
	if (!da_modal() && !fx_open) {
		int was = popup;
		draw_popup(c);
		if (was != P_NONE && popup == was && ui.press && !opened_now && !in_popup(ui.click_x, ui.click_y)) popup = P_NONE;
	}
	da_draw_modal(c);
	if (ui.focus >= 0 && ui.focus != name_fid && popup != P_FILTER && popup != P_FIND && !da_modal() && !fx_open) ui.focus = -1;
	vui_end(&ui);
	da_update_title();
	if (da.status_until) vwin_wake_sooner(win, da.status_until);
}

/* ---- input -------------------------------------------------------------------------------------------------------------- */

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	vui_pointer(&ui, what, x, y, button);
	if (what == VW_PTR_UP) { if (drag >= 3) changed(); drag = 0; }
	if (da_modal() || popup != P_NONE || fx_open) return;
	if (what == VW_PTR_MOVE && drag) {
		int r, c;
		if (drag == 1 && cell_at(x, y < G.grid_y + s_(HDR_H) ? G.grid_y + s_(HDR_H) : y, &r, &c)) {
			if (r != cur_r || c != cur_c) { cur_r = r; cur_c = c; show_cur(); vwin_redraw(win); }
		} else if (drag == 2) {
			int nw = (drag_w0 + x - drag_x0) / win->scale;
			sh->colw[drag_col] = (uint16_t)(nw < 24 ? 24 : nw > 1200 ? 1200 : nw);
			vwin_redraw(win);
		} else if (drag == 3 || drag == 4) {
			struct vs_chart *ch = &sh->chart[chart_sel];
			int dx = (x - drag_x0) / win->scale, dy = (y - drag_w0) / win->scale;
			if (drag == 3) { ch->x = drag_cx + dx; ch->y = drag_cy + dy; if (ch->x < 0) ch->x = 0; if (ch->y < 0) ch->y = 0; }
			else { ch->w = drag_cw + dx < 160 ? 160 : drag_cw + dx; ch->h = drag_ch + dy < 110 ? 110 : drag_ch + dy; }
			vwin_redraw(win);
		}
		return;
	}
	if (what != VW_PTR_DOWN || button != BTN_LEFT) return;
	if (y < G.grid_y || y >= G.grid_y + G.grid_h) {
		if (y >= G.fb_y + s_(5) && y < G.fb_y + s_(33) && x >= s_(8) && x < s_(104) && ui.focus != name_fid)
			go_to_start();
		else if (y >= G.fb_y && y < G.grid_y && x >= s_(140) && !editing) edit_start(NULL);   /* the formula bar */
		return;
	}
	int corner, ci = chart_at(x, y, &corner);
	if (ci >= 0 && y >= G.grid_y + s_(HDR_H)) {
		edit_commit();
		if (chart_sel != ci) checkpoint();
		chart_sel = ci;
		drag = corner ? 4 : 3;
		drag_x0 = x; drag_w0 = y;
		drag_cx = sh->chart[ci].x; drag_cy = sh->chart[ci].y; drag_cw = sh->chart[ci].w; drag_ch = sh->chart[ci].h;
		vwin_redraw(win);
		return;
	}
	edit_commit();
	chart_sel = -1;
	/* the column letters: select the column, or drag its right edge to size it */
	if (y < G.grid_y + s_(HDR_H) && x >= s_(RHDR_W)) {
		int gx = x - G.grid_x - s_(RHDR_W), xx = 0;
		for (int c = left_col; c < VS_COLS; c++) {
			xx += colw(c);
			if (abs(gx - xx) <= s_(4)) { drag = 2; drag_col = c; drag_x0 = x; drag_w0 = colw(c); return; }
			if (gx < xx) { anc_r = 0; anc_c = c; cur_r = VS_ROWS - 1; cur_c = c; vwin_redraw(win); return; }
		}
		return;
	}
	if (x < s_(RHDR_W) && y >= G.grid_y + s_(HDR_H)) {        /* the row numbers: select the row */
		int r, c;
		if (cell_at(s_(RHDR_W) + 1, y, &r, &c)) { anc_r = r; anc_c = 0; cur_r = r; cur_c = VS_COLS - 1; vwin_redraw(win); }
		return;
	}
	int r, c;
	if (!cell_at(x, y, &r, &c)) return;
	long long now = vwin_now_ms();
	if (now - last_click < 400 && r == last_click_r && c == last_click_c) { move_to(r, c, 0); edit_start(NULL); last_click = 0; return; }
	last_click = now; last_click_r = r; last_click_c = c;
	if (win->mods & VW_SHIFT) { cur_r = r; cur_c = c; vwin_redraw(win); }
	else move_to(r, c, 0);
	drag = 1;
}

static void on_scroll(struct vwin *w, int x, int y, int dy)
{
	(void)x; (void)y;
	if (da_modal() || popup != P_NONE) return;
	if (fx_open) {
		fx_wheel += dy;
		int n = fx_wheel / s_(12);
		fx_wheel -= n * s_(12);
		fx_top += n;
		fx_limit();
		vwin_redraw(win);
		return;
	}
	wheel_acc += dy;
	int step = s_(ROW_H) / 2;
	int n = wheel_acc / step;
	if (!n) return;
	wheel_acc -= n * step;
	if (w->mods & VW_SHIFT) {
		left_col += n > 0 ? 1 : -1;
		if (left_col < 0) left_col = 0;
		if (left_col > VS_COLS - 1) left_col = VS_COLS - 1;
	} else {
		for (int i = 0; i < abs(n); i++) top_row = step_row(top_row, n > 0 ? 1 : -1);
		if (top_row < 0) top_row = 0;
	}
	vwin_redraw(win);
}

static void key_nav(unsigned code, int shift, int ctrl)
{
	int r = cur_r, c = cur_c, page = visible_rows();
	switch (code) {
	case KEY_UP: r = ctrl ? 0 : step_row(r, -1); break;
	case KEY_DOWN: if (ctrl) { int rows, cols; vs_used(sh, &rows, &cols); r = rows ? rows - 1 : 0; } else r = step_row(r, 1); break;
	case KEY_LEFT: c = ctrl ? 0 : c - 1; break;
	case KEY_RIGHT: if (ctrl) { int rows, cols; vs_used(sh, &rows, &cols); c = cols ? cols - 1 : 0; } else c = c + 1; break;
	case KEY_PAGEUP: for (int i = 0; i < page; i++) r = step_row(r, -1); break;
	case KEY_PAGEDOWN: for (int i = 0; i < page; i++) r = step_row(r, 1); break;
	case KEY_HOME: c = 0; if (ctrl) r = 0; break;
	default: return;
	}
	move_to(r, c, shift);
}

static int on_close(struct vwin *w);

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w;
	int ctrl = mods & VW_CTRL, shift = mods & VW_SHIFT;
	if (da.dbg) fprintf(stderr, "key %u ch %u mods %d\n", code, ch, mods);
	if (da_key(code, ch, mods)) return;
	if (ctrl && code == KEY_W) { if (on_close(w)) vwin_quit(w); return; }
	if (fx_open) {
		if (code == KEY_ESC) { fx_close(); return; }
		if (code == KEY_TAB && fx_search_id >= 0) {
			int to_formula = ui.focus != fx_input_id;
			vui_focus(&ui, to_formula ? fx_input_id : fx_search_id);
			ui.cursor = ui.anchor = (int)strlen(to_formula ? fx_input : fx_search);
			return;
		}
		if (ui.focus == fx_search_id && fx_total > 0 && (code == KEY_UP || code == KEY_DOWN)) {
			fx_selected += code == KEY_UP ? -1 : 1;
			if (fx_selected < 0) fx_selected = 0;
			if (fx_selected >= fx_total) fx_selected = fx_total - 1;
			if (fx_selected < fx_top) fx_top = fx_selected;
			if (fx_selected >= fx_top + FX_ROWS) fx_top = fx_selected - FX_ROWS + 1;
		} else vui_key(&ui, code, ch, mods);
		vwin_redraw(win);
		return;
	}
	if (ctrl && code == KEY_F) { start_find(); return; }
	if (popup == P_FIND) {
		if (code == KEY_ESC) { popup = P_NONE; vui_focus(&ui,-1); }
		else if (code == KEY_ENTER || code == KEY_KPENTER) find_cell(shift);
		else vui_key(&ui,code,ch,mods);
		vwin_redraw(win);
		return;
	}
	if (shift && code == KEY_F3) { fx_start(); return; }
	if (popup == P_FILTER && ui.focus >= 0) { vui_key(&ui, code, ch, mods); vwin_redraw(win); return; }
	if (popup != P_NONE) { popup = P_NONE; vwin_redraw(win); if (code == KEY_ESC) return; }
	if ((ctrl && code == KEY_G) || code == KEY_F5) { go_to_start(); return; }
	if (ui.focus == -2 || (ui.focus >= 0 && ui.focus == name_fid)) {
		vui_key(&ui, code, ch, mods);
		vwin_redraw(win);
		return;
	}
	if ((mods & VW_ALT) && code == KEY_EQUAL) { cmd_autosum(); return; }
	if (ctrl) {
		switch (code) {
		case KEY_S: edit_commit(); if (shift || da.modified) da_cmd_save(shift); return;
		case KEY_O: edit_commit(); da_cmd_open(); return;
		case KEY_N: da_launch("spreadsheet", NULL); return;
		case KEY_Z: edit_cancel(); undo_redo(shift); return;
		case KEY_Y: edit_cancel(); undo_redo(1); return;
		case KEY_C: cmd_copy(0); return;
		case KEY_X: cmd_copy(1); return;
		case KEY_V: cmd_paste(); return;
		case KEY_D: cmd_fill(0); return;
		case KEY_R: cmd_fill(1); return;
		case KEY_B: edit_commit(); each_selected(f_flag, (cur_fmt()->flags & VS_BOLD) ? -VS_BOLD : VS_BOLD, 1); return;
		case KEY_I: edit_commit(); each_selected(f_flag, (cur_fmt()->flags & VS_ITALIC) ? -VS_ITALIC : VS_ITALIC, 1); return;
		case KEY_A: { edit_commit(); int rows, cols; vs_used(sh, &rows, &cols); anc_r = anc_c = 0; cur_r = rows ? rows - 1 : 0; cur_c = cols ? cols - 1 : 0; vwin_redraw(win); return; }
		}
		if (!editing) key_nav(code, shift, 1);
		return;
	}
	if (editing) {
		switch (code) {
		case KEY_ENTER: case KEY_KPENTER: { int tc = tab_col >= 0 ? tab_col : cur_c; edit_commit(); move_to(step_row(cur_r, shift ? -1 : 1), tc, 0); return; }
		case KEY_TAB: { int tc = tab_col >= 0 ? tab_col : cur_c; edit_commit(); move_to(cur_r, cur_c + (shift ? -1 : 1), 0); tab_col = tc; return; }
		case KEY_ESC: edit_cancel(); return;
		case KEY_UP: case KEY_DOWN: edit_commit(); key_nav(code, 0, 0); return;
		case KEY_LEFT: edit_cur = u8_prev(edit_buf, edit_cur); vwin_redraw(win); return;
		case KEY_RIGHT: edit_cur = u8_next(edit_buf, edit_cur); vwin_redraw(win); return;
		case KEY_HOME: edit_cur = 0; vwin_redraw(win); return;
		case KEY_END: edit_cur = (int)strlen(edit_buf); vwin_redraw(win); return;
		case KEY_BACKSPACE: if (edit_cur > 0) { int p = u8_prev(edit_buf, edit_cur); memmove(edit_buf + p, edit_buf + edit_cur, strlen(edit_buf + edit_cur) + 1); edit_cur = p; } vwin_redraw(win); return;
		case KEY_DELETE: { int n = u8_next(edit_buf, edit_cur); memmove(edit_buf + edit_cur, edit_buf + n, strlen(edit_buf + n) + 1); vwin_redraw(win); return; }
		}
		if (ch >= 32 && ch != 127) { char u[8]; int l = vk_utf8(ch, u, sizeof u); if (l > 0) { u[l] = 0; edit_insert(u); } vwin_redraw(win); }
		return;
	}
	switch (code) {
	case KEY_ENTER: case KEY_KPENTER: { int tc = tab_col >= 0 ? tab_col : cur_c; move_to(step_row(cur_r, shift ? -1 : 1), tc, 0); return; }
	case KEY_TAB: { int tc = tab_col >= 0 ? tab_col : cur_c; move_to(cur_r, cur_c + (shift ? -1 : 1), 0); tab_col = tc; return; }
	case KEY_F2: edit_start(NULL); return;
	case KEY_ESC: if (chart_sel >= 0) { chart_sel = -1; vwin_redraw(win); } return;
	case KEY_DELETE: case KEY_BACKSPACE:
		if (chart_sel >= 0) {
			checkpoint();
			memmove(&sh->chart[chart_sel], &sh->chart[chart_sel + 1], sizeof sh->chart[0] * (size_t)(sh->ncharts - chart_sel - 1));
			sh->ncharts--;
			chart_sel = -1;
			changed();
			return;
		}
		each_selected(f_clear, 0, 0);
		if (code == KEY_BACKSPACE) edit_start("");
		return;
	}
	if (ch >= 32 && ch != 127) {
		char u[8];
		int l = vk_utf8(ch, u, sizeof u);
		if (l > 0) { u[l] = 0; edit_start(u); }
		return;
	}
	key_nav(code, shift, 0);
}

static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { vwin_quit(win); return; }
	if (da.status_until && now >= da.status_until) { da.status[0] = 0; da.status_until = 0; vwin_redraw(win); }
	long long next = da.status_until;
	if (quit_at && (!next || quit_at < next)) next = quit_at;
	if (next) vwin_wake_at(win, next);
}

static void on_resized(struct vwin *w) { win = w; relayout(); show_cur(); }   /* (also called inside vwin_create) */
static void on_focus(struct vwin *w, int has) { (void)w; (void)has; vwin_redraw(win); }
static int on_close(struct vwin *w)
{
	(void)w;
	if (fx_open) fx_close();
	edit_commit();
	return da_close();
}

static const struct vwin_ops ops = { .drop = da_drop_file, .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .focus = on_focus, .close = on_close };

/* ---- the document's side of vdocapp -------------------------------------------------------------------------------------- */

static char *doc_save(size_t *n) { edit_commit(); return vs_save(sh, n); }
static char *doc_export(size_t *n, char *err, size_t el)
{
	edit_commit();
	char *x = vs_xlsx(sh, n);
	if (!x) snprintf(err, el, "Out of memory.");
	return x;
}
static int doc_load(const char *data, size_t n, char *err, size_t el)
{
	if (vs_load(sh, data, n, err, el)) return -1;
	cur_r = cur_c = anc_r = anc_c = top_row = left_col = 0;
	editing = 0;
	vui_buf_free(&edit_buf, &edit_cap);
	chart_sel = -1;
	for (int i = 0; i < nundo; i++) free(undo_s[i]);
	for (int i = 0; i < nredo; i++) free(redo_s[i]);
	nundo = nredo = 0;
	refresh();
	return 0;
}
static int doc_blank(void) { return !editing && !fx_open && popup == P_NONE && sh->n == 0 && sh->ncharts == 0; }

static const struct da_spec spec = {
	.app_id = "spreadsheet", .name = "Spreadsheet", .sock_dir = "vsheet", .ext = ".vxs", .export_ext = ".xlsx",
	.export_label = "Export to Excel (.xlsx)", .env_prefix = "VSHEET",
	.save = doc_save, .export_ = doc_export, .load = doc_load, .blank = doc_blank,
};

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	int secs = 0, lw = LOOK_WIDTH(768), lh = 768;
	const char *file = NULL;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--size") && i + 2 < argc) { lw = atoi(argv[++i]); lh = atoi(argv[++i]); }
		else if (argv[i][0] != '-') file = argv[i];
	}
	da_setup(&spec);
	sh = vs_new();
	if (!sh) return 1;
	refresh();
	win = vwin_create("Untitled - Spreadsheet", "spreadsheet", lw, lh, 640, 420, &ops, NULL);
	if (!win) return 1;
	vui_init(&ui, win);
	ui.rows_ok = 1;                    /* a hover or a caret blink redraws only its rows (review 2026-12-06) */
	ui.caret_still = 1;                /* the text fields' caret stays lit, as in the cells (maintainer, 2026-12-06) */
	da_start(win, &ui);
	if (file) da_open_path(file);
	if (secs) { quit_at = vwin_now_ms() + secs * 1000L; vwin_wake_at(win, quit_at); }
	vwin_redraw(win);
	vwin_run(win);
	da_finish();
	clip_free();
	vs_free(sh);
	return 0;
}
