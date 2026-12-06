/* Terminal emulation. See term.h. References: ECMA-48, the VT220
   programmer reference and xterm's ctlseqs document (behaviour of the
   subset we implement matches xterm). */
#include "term.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ST_GROUND, ST_ESC, ST_ESC_INTER, ST_CSI, ST_OSC, ST_OSC_ESC, ST_DCS, ST_DCS_ESC, ST_CHARSET };

static struct cell blank(const struct term *t)
{
	/* Erased cells take the current background colour (xterm "bce"). */
	struct cell c = { ' ', COL_DEFAULT, t->pen.bg, 0 };
	if (t->pen.attr & A_REVERSE) c.bg = t->pen.fg;
	return c;
}

static struct cell *at(struct term *t, int x, int y)
{
	return &t->grid[(size_t)y * t->cols + x];
}

static void mark(struct term *t, int y0, int y1)
{
	if (y0 < 0) y0 = 0;
	if (y1 >= t->rows) y1 = t->rows - 1;
	for (int y = y0; y <= y1; y++) t->dirty[y] = 1;
}

void term_mark_all(struct term *t)
{
	mark(t, 0, t->rows - 1);
}

static void clear_cells(struct term *t, int x0, int y, int x1)
{
	struct cell b = blank(t);
	if (x0 < 0) x0 = 0;
	if (x1 > t->cols) x1 = t->cols;
	for (int x = x0; x < x1; x++) *at(t, x, y) = b;
	mark(t, y, y);
}

static void reset_tabs(struct term *t)
{
	for (int x = 0; x < t->cols; x++) t->tabs[x] = x && x % 8 == 0;
}

static void reset(struct term *t)
{
	t->pen = (struct cell){ ' ', COL_DEFAULT, COL_DEFAULT, 0 };
	t->x = t->y = t->wrapnext = 0;
	t->top = 0;
	t->bot = t->rows - 1;
	t->origin = t->insert = t->app_cursor = t->app_keypad = t->bracketed_paste = 0;
	t->autowrap = t->cursor_visible = 1;
	t->g[0] = t->g[1] = t->gl = 0;
	t->grid = t->main;
	t->using_alt = 0;
	for (int y = 0; y < t->rows; y++) clear_cells(t, 0, y, t->cols);
	reset_tabs(t);
	memset(t->saved, 0, sizeof t->saved);
	t->saved[0].pen = t->saved[1].pen = t->pen;
	t->state = ST_GROUND;
}

int term_init(struct term *t, int cols, int rows, int scrollback)
{
	memset(t, 0, sizeof *t);
	t->cols = cols;
	t->rows = rows;
	t->main = calloc((size_t)cols * rows, sizeof(struct cell));
	t->alt = calloc((size_t)cols * rows, sizeof(struct cell));
	t->tabs = calloc(cols, 1);
	t->dirty = calloc(rows, 1);
	t->sb_max = scrollback;
	t->sb = scrollback ? calloc((size_t)scrollback, sizeof *t->sb) : NULL;
	t->sb_row = scrollback ? malloc((size_t)cols * sizeof(struct cell)) : NULL;
	if (!t->main || !t->alt || !t->tabs || !t->dirty || (scrollback && (!t->sb || !t->sb_row))) return -1;
	t->grid = t->alt;
	t->pen = (struct cell){ ' ', COL_DEFAULT, COL_DEFAULT, 0 };
	for (int y = 0; y < rows; y++) clear_cells(t, 0, y, cols);
	reset(t);
	return 0;
}

static void sb_clear(struct term *t)
{
	for (int i = 0; t->sb && i < t->sb_max; i++) { free(t->sb[i]); t->sb[i] = NULL; }
	t->sb_head = t->sb_count = 0;
}

void term_free(struct term *t)
{
	sb_clear(t);
	free(t->main); free(t->alt); free(t->tabs); free(t->dirty); free(t->sb); free(t->sb_row);
	memset(t, 0, sizeof *t);
}

/* ---- scrolling ---------------------------------------------------------- */

static int sb_blank(const struct cell *c) { return c->ch == ' ' && c->fg == COL_DEFAULT && c->bg == COL_DEFAULT && !c->attr; }

/* A row of `w` cells onto the scroll-back, its blank end left off (out of memory: kept as an empty line). */
static void sb_put(struct term *t, const struct cell *row, int w)
{
	while (w > 0 && sb_blank(&row[w - 1])) w--;
	struct sbline *l = w > 0 ? malloc(sizeof *l + (size_t)w * sizeof *row) : NULL;
	if (l) { l->n = w; memcpy(l->c, row, (size_t)w * sizeof *row); }
	free(t->sb[t->sb_head]);                         /* (the oldest line, when the ring is full) */
	t->sb[t->sb_head] = l;
	t->sb_head = (t->sb_head + 1) % t->sb_max;
	if (t->sb_count < t->sb_max) t->sb_count++;
}

static void push_scrollback(struct term *t, int y)
{
	if (!t->sb_max || t->using_alt) return;
	sb_put(t, at(t, 0, y), t->cols);
	if (t->view && t->view < t->sb_count) t->view++;     /* keep the view still */
}

static void scroll_up(struct term *t, int top, int bot, int n)
{
	if (n <= 0) return;
	if (n > bot - top + 1) n = bot - top + 1;
	if (top == 0 && bot == t->rows - 1)
		for (int i = 0; i < n; i++) push_scrollback(t, i);
	memmove(at(t, 0, top), at(t, 0, top + n), sizeof(struct cell) * t->cols * (bot - top + 1 - n));
	for (int y = bot - n + 1; y <= bot; y++) clear_cells(t, 0, y, t->cols);
	mark(t, top, bot);
}

static void scroll_down(struct term *t, int top, int bot, int n)
{
	if (n <= 0) return;
	if (n > bot - top + 1) n = bot - top + 1;
	memmove(at(t, 0, top + n), at(t, 0, top), sizeof(struct cell) * t->cols * (bot - top + 1 - n));
	for (int y = top; y < top + n; y++) clear_cells(t, 0, y, t->cols);
	mark(t, top, bot);
}

static void index_down(struct term *t)     /* LF / IND */
{
	if (t->y == t->bot) scroll_up(t, t->top, t->bot, 1);
	else if (t->y < t->rows - 1) t->y++;
}

static void reverse_index(struct term *t)
{
	if (t->y == t->top) scroll_down(t, t->top, t->bot, 1);
	else if (t->y > 0) t->y--;
}

/* ---- cursor ------------------------------------------------------------- */

static void move_to(struct term *t, int x, int y)
{
	int miny = t->origin ? t->top : 0, maxy = t->origin ? t->bot : t->rows - 1;
	if (x < 0) x = 0;
	if (x >= t->cols) x = t->cols - 1;
	if (y < miny) y = miny;
	if (y > maxy) y = maxy;
	mark(t, t->y, t->y);
	t->x = x;
	t->y = y;
	t->wrapnext = 0;
	mark(t, y, y);
}

static void save_cursor(struct term *t)
{
	struct saved_cursor *s = &t->saved[t->using_alt];
	s->x = t->x; s->y = t->y; s->pen = t->pen;
	s->g[0] = t->g[0]; s->g[1] = t->g[1]; s->gl = t->gl; s->origin = t->origin;
}

static void restore_cursor(struct term *t)
{
	struct saved_cursor *s = &t->saved[t->using_alt];
	t->pen = s->pen;
	t->g[0] = s->g[0]; t->g[1] = s->g[1]; t->gl = s->gl; t->origin = s->origin;
	move_to(t, s->x, s->y);
}

static void use_alt(struct term *t, int on, int clear)
{
	if (on == t->using_alt) { if (on && clear) for (int y = 0; y < t->rows; y++) clear_cells(t, 0, y, t->cols); return; }
	t->using_alt = on;
	t->grid = on ? t->alt : t->main;
	t->view = 0;
	if (on && clear) for (int y = 0; y < t->rows; y++) clear_cells(t, 0, y, t->cols);
	term_mark_all(t);
}

/* ---- printing ----------------------------------------------------------- */

/* DEC special graphics (line drawing) for ESC ( 0, as Unicode. */
static uint32_t dec_graphics(uint32_t c)
{
	static const uint32_t map[32] = {
		0x25c6, 0x2592, 0x2409, 0x240c, 0x240d, 0x240a, 0x00b0, 0x00b1, /* ` a b c d e f g */
		0x2424, 0x240b, 0x2518, 0x2510, 0x250c, 0x2514, 0x253c, 0x23ba, /* h i j k l m n o */
		0x23bb, 0x2500, 0x23bc, 0x23bd, 0x251c, 0x2524, 0x2534, 0x252c, /* p q r s t u v w */
		0x2502, 0x2264, 0x2265, 0x03c0, 0x2260, 0x00a3, 0x00b7, ' ',    /* x y z { | } ~ DEL */
	};
	return c >= 0x60 && c <= 0x7f ? map[c - 0x60] : c;
}

static int zero_width(uint32_t c)
{
	return (c >= 0x300 && c <= 0x36f) || (c >= 0x200b && c <= 0x200f) || c == 0xfeff ||
	       (c >= 0xfe00 && c <= 0xfe0f);
}

static void put(struct term *t, uint32_t c)
{
	if (t->g[t->gl] == 1) c = dec_graphics(c);
	if (zero_width(c)) return;
	if (t->wrapnext) {
		if (t->autowrap) {
			t->x = 0;
			index_down(t);
		}
		t->wrapnext = 0;
	}
	if (t->insert && t->x < t->cols - 1) {
		memmove(at(t, t->x + 1, t->y), at(t, t->x, t->y), sizeof(struct cell) * (t->cols - t->x - 1));
	}
	struct cell *ce = at(t, t->x, t->y);
	*ce = t->pen;
	ce->ch = c;
	mark(t, t->y, t->y);
	t->last_ch = c;
	if (t->x == t->cols - 1) t->wrapnext = 1;
	else t->x++;
}

/* ---- control sequences -------------------------------------------------- */

static int P(struct term *t, int i, int def)
{
	return i < t->nparam && t->param[i] > 0 ? t->param[i] : def;
}

static void reply(struct term *t, const char *s)
{
	size_t n = strlen(s);
	if (t->replylen + n < sizeof t->reply) { memcpy(t->reply + t->replylen, s, n); t->replylen += n; }
}

static uint32_t color256(const int *p, int n, int *used)
{
	/* p[0] is 5 (index) or 2 (r;g;b) */
	if (n >= 2 && p[0] == 5) { *used = 2; return (uint32_t)(p[1] & 255); }
	if (n >= 4 && p[0] == 2) { *used = 4; return COL_RGB | ((p[1] & 255) << 16) | ((p[2] & 255) << 8) | (p[3] & 255); }
	*used = n;
	return COL_DEFAULT;
}

static void sgr(struct term *t)
{
	if (!t->nparam) { t->pen.attr = 0; t->pen.fg = t->pen.bg = COL_DEFAULT; return; }
	for (int i = 0; i < t->nparam; i++) {
		int p = t->param[i], used;
		switch (p) {
		case 0: t->pen.attr = 0; t->pen.fg = t->pen.bg = COL_DEFAULT; break;
		case 1: t->pen.attr |= A_BOLD; break;
		case 2: t->pen.attr |= A_DIM; break;
		case 3: t->pen.attr |= A_ITALIC; break;
		case 4: t->pen.attr |= A_UNDERLINE; break;
		case 5: case 6: t->pen.attr |= A_BLINK; break;
		case 7: t->pen.attr |= A_REVERSE; break;
		case 8: t->pen.attr |= A_HIDDEN; break;
		case 9: t->pen.attr |= A_STRIKE; break;
		case 21: case 22: t->pen.attr &= ~(A_BOLD | A_DIM); break;
		case 23: t->pen.attr &= ~A_ITALIC; break;
		case 24: t->pen.attr &= ~A_UNDERLINE; break;
		case 25: t->pen.attr &= ~A_BLINK; break;
		case 27: t->pen.attr &= ~A_REVERSE; break;
		case 28: t->pen.attr &= ~A_HIDDEN; break;
		case 29: t->pen.attr &= ~A_STRIKE; break;
		case 38: t->pen.fg = color256(t->param + i + 1, t->nparam - i - 1, &used); i += used; break;
		case 39: t->pen.fg = COL_DEFAULT; break;
		case 48: t->pen.bg = color256(t->param + i + 1, t->nparam - i - 1, &used); i += used; break;
		case 49: t->pen.bg = COL_DEFAULT; break;
		default:
			if (p >= 30 && p <= 37) t->pen.fg = p - 30;
			else if (p >= 40 && p <= 47) t->pen.bg = p - 40;
			else if (p >= 90 && p <= 97) t->pen.fg = p - 90 + 8;
			else if (p >= 100 && p <= 107) t->pen.bg = p - 100 + 8;
		}
	}
}

static void set_mode(struct term *t, int on)
{
	for (int i = 0; i < t->nparam; i++) {
		int m = t->param[i];
		if (t->priv == '?') {
			switch (m) {
			case 1: t->app_cursor = on; break;
			case 6: t->origin = on; move_to(t, 0, on ? t->top : 0); break;
			case 7: t->autowrap = on; if (!on) t->wrapnext = 0; break;
			case 25: t->cursor_visible = on; mark(t, t->y, t->y); break;
			case 47: case 1047: use_alt(t, on, on && m == 1047); break;
			case 1048: if (on) save_cursor(t); else restore_cursor(t); break;
			case 1049:
				if (on) { save_cursor(t); use_alt(t, 1, 1); }
				else { use_alt(t, 0, 0); restore_cursor(t); }
				break;
			case 2004: t->bracketed_paste = on; break;
			}
		} else if (!t->priv && m == 4) t->insert = on;
	}
}

static void csi(struct term *t, char f)
{
	int n = P(t, 0, 1);
	if (t->inter == ' ' || t->inter == '!' || t->inter == '"' || t->inter == '$' || t->inter == '\'') {
		if (t->inter == '!' && f == 'p') {           /* DECSTR soft reset */
			t->insert = t->origin = t->app_cursor = 0;
			t->autowrap = t->cursor_visible = 1;
			t->top = 0; t->bot = t->rows - 1;
			t->pen = (struct cell){ ' ', COL_DEFAULT, COL_DEFAULT, 0 };
			t->g[0] = t->g[1] = t->gl = 0;
		}
		return;                                       /* cursor shape etc.: ignored */
	}
	if (t->priv == '>' || t->priv == '=') {
		if (f == 'c' && t->priv == '>') reply(t, "\033[>0;0;0c");   /* secondary attributes */
		return;
	}
	switch (f) {
	case '@': {                                       /* ICH: insert blanks */
		if (n > t->cols - t->x) n = t->cols - t->x;
		memmove(at(t, t->x + n, t->y), at(t, t->x, t->y), sizeof(struct cell) * (t->cols - t->x - n));
		clear_cells(t, t->x, t->y, t->x + n);
		t->wrapnext = 0;
		break;
	}
	case 'A': move_to(t, t->x, t->y - n < t->top && t->y >= t->top ? t->top : t->y - n); break;
	case 'B': case 'e': move_to(t, t->x, t->y + n > t->bot && t->y <= t->bot ? t->bot : t->y + n); break;
	case 'C': case 'a': move_to(t, t->x + n, t->y); break;
	case 'D': move_to(t, t->x - n, t->y); break;
	case 'E': move_to(t, 0, t->y + n > t->bot && t->y <= t->bot ? t->bot : t->y + n); break;
	case 'F': move_to(t, 0, t->y - n < t->top && t->y >= t->top ? t->top : t->y - n); break;
	case 'G': case '`': move_to(t, n - 1, t->y); break;
	case 'H': case 'f': move_to(t, P(t, 1, 1) - 1, P(t, 0, 1) - 1 + (t->origin ? t->top : 0)); break;
	case 'I': for (int i = 0; i < n; i++) { int x = t->x + 1; while (x < t->cols - 1 && !t->tabs[x]) x++; move_to(t, x, t->y); } break;
	case 'Z': for (int i = 0; i < n; i++) { int x = t->x - 1; while (x > 0 && !t->tabs[x]) x--; move_to(t, x, t->y); } break;
	case 'J': {
		int m = t->nparam ? t->param[0] : 0;
		if (m == 0) { clear_cells(t, t->x, t->y, t->cols); for (int y = t->y + 1; y < t->rows; y++) clear_cells(t, 0, y, t->cols); }
		else if (m == 1) { for (int y = 0; y < t->y; y++) clear_cells(t, 0, y, t->cols); clear_cells(t, 0, t->y, t->x + 1); }
		else if (m == 2) for (int y = 0; y < t->rows; y++) clear_cells(t, 0, y, t->cols);
		else if (m == 3 && !t->using_alt) { sb_clear(t); t->view = 0; }
		break;
	}
	case 'K': {
		int m = t->nparam ? t->param[0] : 0;
		if (m == 0) clear_cells(t, t->x, t->y, t->cols);
		else if (m == 1) clear_cells(t, 0, t->y, t->x + 1);
		else clear_cells(t, 0, t->y, t->cols);
		break;
	}
	case 'L': if (t->y >= t->top && t->y <= t->bot) { scroll_down(t, t->y, t->bot, n); t->x = 0; t->wrapnext = 0; } break;
	case 'M': if (t->y >= t->top && t->y <= t->bot) { scroll_up(t, t->y, t->bot, n); t->x = 0; t->wrapnext = 0; } break;
	case 'P': {
		if (n > t->cols - t->x) n = t->cols - t->x;
		memmove(at(t, t->x, t->y), at(t, t->x + n, t->y), sizeof(struct cell) * (t->cols - t->x - n));
		clear_cells(t, t->cols - n, t->y, t->cols);
		t->wrapnext = 0;
		break;
	}
	case 'S': scroll_up(t, t->top, t->bot, n); break;
	case 'T': if (t->nparam <= 1) scroll_down(t, t->top, t->bot, n); break;
	case 'X': clear_cells(t, t->x, t->y, t->x + n); t->wrapnext = 0; break;
	case 'b': for (int i = 0; i < n && i < 65535 && t->last_ch; i++) put(t, t->last_ch); break;
	case 'c': if (!t->priv) reply(t, "\033[?62;22c"); break;      /* VT220 with ANSI colour */
	case 'd': move_to(t, t->x, n - 1 + (t->origin ? t->top : 0)); break;
	case 'g': if (!t->nparam || t->param[0] == 0) t->tabs[t->x] = 0; else if (t->param[0] == 3) memset(t->tabs, 0, t->cols); break;
	case 'h': set_mode(t, 1); break;
	case 'l': set_mode(t, 0); break;
	case 'm': if (!t->priv) sgr(t); break;
	case 'n':
		if (t->nparam && t->param[0] == 5) reply(t, "\033[0n");
		else if (t->nparam && t->param[0] == 6) {
			char b[32];
			int y = t->y + 1 - (t->origin ? t->top : 0);
			snprintf(b, sizeof b, "\033[%s%d;%dR", t->priv == '?' ? "?" : "", y, t->x + 1);
			reply(t, b);
		}
		break;
	case 'r': {
		if (t->priv) break;
		int top = P(t, 0, 1) - 1, bot = P(t, 1, t->rows) - 1;
		if (bot >= t->rows) bot = t->rows - 1;
		if (top < bot) { t->top = top; t->bot = bot; move_to(t, 0, t->origin ? top : 0); }
		break;
	}
	case 's': if (!t->priv) save_cursor(t); break;
	case 'u': if (!t->priv) restore_cursor(t); break;
	}
}

static void esc(struct term *t, char c)
{
	switch (c) {
	case 'D': index_down(t); t->wrapnext = 0; break;
	case 'E': t->x = 0; index_down(t); t->wrapnext = 0; break;
	case 'M': reverse_index(t); t->wrapnext = 0; break;
	case 'H': t->tabs[t->x] = 1; break;
	case '7': save_cursor(t); break;
	case '8': restore_cursor(t); break;
	case '=': t->app_keypad = 1; break;
	case '>': t->app_keypad = 0; break;
	case 'c': reset(t); sb_clear(t); t->view = 0; break;      /* (the view too: it was left past the end of an empty scroll-back) */
	}
}

static void control(struct term *t, uint32_t c)
{
	switch (c) {
	case 7: break;                                            /* bell: silent */
	case 8: if (t->x > 0) { t->x--; } t->wrapnext = 0; mark(t, t->y, t->y); break;
	case 9: { int x = t->x + 1; while (x < t->cols - 1 && !t->tabs[x]) x++; move_to(t, x, t->y); break; }
	case 10: case 11: case 12: index_down(t); t->wrapnext = 0; mark(t, t->y, t->y); break;
	case 13: t->x = 0; t->wrapnext = 0; mark(t, t->y, t->y); break;
	case 14: t->gl = 1; break;                               /* SO: use G1 */
	case 15: t->gl = 0; break;                               /* SI: use G0 */
	}
}

static void byte(struct term *t, uint32_t c)
{
	/* C0 controls act in most states (VT behaviour). */
	if (c < 0x20 && c != 0x1b && t->state != ST_OSC && t->state != ST_DCS) {
		if (c == 0x18 || c == 0x1a) { t->state = ST_GROUND; return; }  /* CAN / SUB */
		control(t, c);
		return;
	}
	switch (t->state) {
	case ST_GROUND:
		if (c == 0x1b) t->state = ST_ESC;
		else if (c == 0x7f) {}
		else put(t, c);
		break;
	case ST_ESC:
		t->inter = 0;
		if (c == '[') { t->state = ST_CSI; t->nparam = 0; t->have_param = 0; t->priv = 0; memset(t->param, 0, sizeof t->param); }
		else if (c == ']') t->state = ST_OSC;
		else if (c == 'P' || c == '_' || c == '^' || c == 'X') t->state = ST_DCS;
		else if (c == '(' || c == ')') { t->inter = c; t->state = ST_CHARSET; }
		else if (c >= 0x20 && c <= 0x2f) { t->inter = c; t->state = ST_ESC_INTER; }
		else { esc(t, c); t->state = ST_GROUND; }
		break;
	case ST_ESC_INTER:                                       /* e.g. ESC # 8, ESC % G: ignored */
		if (c >= 0x30) t->state = ST_GROUND;
		break;
	case ST_CHARSET:
		t->g[t->inter == ')'] = c == '0';
		t->state = ST_GROUND;
		break;
	case ST_CSI:
		if (c >= '0' && c <= '9') {
			if (!t->have_param) { t->have_param = 1; if (t->nparam < 16) t->nparam++; }
			if (t->nparam <= 16) { int *p = &t->param[t->nparam - 1]; if (*p < 100000) *p = *p * 10 + (c - '0'); }
		} else if (c == ';' || c == ':') {
			if (!t->have_param && t->nparam < 16) t->nparam++;
			t->have_param = 0;
		} else if (c >= '<' && c <= '?') t->priv = c;
		else if (c >= 0x20 && c <= 0x2f) t->inter = c;
		else if (c >= 0x40 && c <= 0x7e) {
			if (!t->have_param && t->nparam && t->nparam < 16) t->nparam++;   /* trailing ';' = empty param */
			csi(t, (char)c);
			t->state = ST_GROUND;
		} else t->state = ST_GROUND;
		break;
	case ST_OSC:                                             /* titles etc.: ignored */
		if (c == 7) t->state = ST_GROUND;
		else if (c == 0x1b) t->state = ST_OSC_ESC;
		break;
	case ST_OSC_ESC: t->state = c == '\\' ? ST_GROUND : ST_OSC; break;
	case ST_DCS:
		if (c == 0x1b) t->state = ST_DCS_ESC;
		break;
	case ST_DCS_ESC: t->state = c == '\\' ? ST_GROUND : ST_DCS; break;
	}
}

void term_write(struct term *t, const char *buf, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char b = buf[i];
		if (t->uneed) {
			if ((b & 0xc0) == 0x80) {
				t->ucp = (t->ucp << 6) | (b & 0x3f);
				if (--t->uneed == 0) byte(t, t->ucp);
				continue;
			}
			t->uneed = 0;
			byte(t, 0xfffd);
		}
		if (b < 0x80) byte(t, b);
		else if ((b & 0xe0) == 0xc0) { t->ucp = b & 0x1f; t->uneed = 1; }
		else if ((b & 0xf0) == 0xe0) { t->ucp = b & 0x0f; t->uneed = 2; }
		else if ((b & 0xf8) == 0xf0) { t->ucp = b & 0x07; t->uneed = 3; }
		else byte(t, 0xfffd);
	}
}

const struct cell *term_row(const struct term *t, int y)
{
	if (t->view && !t->using_alt) {
		int back = t->view - y;                 /* lines above the live screen */
		if (back > 0) {
			const struct sbline *l = t->sb[(t->sb_head - back + t->sb_max) % t->sb_max];
			int n = l ? (l->n < t->cols ? l->n : t->cols) : 0;
			if (n) memcpy(t->sb_row, l->c, (size_t)n * sizeof *t->sb_row);
			for (int x = n; x < t->cols; x++) t->sb_row[x] = (struct cell){ ' ', COL_DEFAULT, COL_DEFAULT, 0 };
			return t->sb_row;
		}
		y -= t->view;
	}
	return &t->grid[(size_t)y * t->cols];
}

/* A new size (the terminal app's window was resized, 2026-11-14). The text stays at the top left; when the screen gets lower
   than the cursor, the lines above it move up (on the main screen into the scroll-back), so the cursor's line stays in
   view, as in xterm. The scroll-back keeps its lines as they are (shown cut or padded to the width). -1 (and nothing
   changed) when out of memory. */
int term_resize(struct term *t, int cols, int rows)
{
	if (cols < 1 || rows < 1) return -1;
	if (cols == t->cols && rows == t->rows) return 0;
	struct cell b = { ' ', COL_DEFAULT, COL_DEFAULT, 0 };
	struct cell *nm = malloc((size_t)cols * rows * sizeof *nm), *na = malloc((size_t)cols * rows * sizeof *na);
	uint8_t *ntabs = calloc((size_t)cols, 1), *ndirty = calloc((size_t)rows, 1);
	struct cell *nrow = t->sb_max ? malloc((size_t)cols * sizeof *nrow) : NULL;
	if (!nm || !na || !ntabs || !ndirty || (t->sb_max && !nrow)) { free(nm); free(na); free(ntabs); free(ndirty); free(nrow); return -1; }
	for (size_t i = 0; i < (size_t)cols * rows; i++) nm[i] = na[i] = b;
	int w = cols < t->cols ? cols : t->cols;
	/* lines that leave the top of the main screen: those above the cursor's line when it would fall off (only on the main
	   screen does the cursor count: on the other one the program redraws anyway) */
	int cy_main = t->using_alt ? t->saved[0].y : t->y;
	int shift = cy_main - (rows - 1);
	if (shift < 0) shift = 0;
	if (shift > t->rows) shift = t->rows;
	/* the lines that move up go onto the scroll-back */
	for (int y = 0; y < shift && t->sb_max; y++) sb_put(t, &t->main[(size_t)y * t->cols], t->cols);
	for (int y = 0; y < rows; y++) {
		int sy = y + shift;
		if (sy < t->rows) for (int x = 0; x < w; x++) nm[(size_t)y * cols + x] = t->main[(size_t)sy * t->cols + x];
		if (y < t->rows) for (int x = 0; x < w; x++) na[(size_t)y * cols + x] = t->alt[(size_t)y * t->cols + x];
	}
	free(t->main); free(t->alt); free(t->tabs); free(t->dirty); free(t->sb_row);
	t->main = nm; t->alt = na; t->tabs = ntabs; t->dirty = ndirty; t->sb_row = nrow;
	t->grid = t->using_alt ? t->alt : t->main;
	t->cols = cols; t->rows = rows;
	if (!t->using_alt) t->y -= shift; else t->saved[0].y -= shift;
	t->top = 0; t->bot = rows - 1;
	if (t->x >= cols) t->x = cols - 1;
	if (t->y >= rows) t->y = rows - 1;
	if (t->y < 0) t->y = 0;
	t->wrapnext = 0;
	for (int i = 0; i < 2; i++) {
		if (t->saved[i].x >= cols) t->saved[i].x = cols - 1;
		if (t->saved[i].y >= rows) t->saved[i].y = rows - 1;
		if (t->saved[i].y < 0) t->saved[i].y = 0;
	}
	reset_tabs(t);
	t->view = 0;
	term_mark_all(t);
	return 0;
}

void term_scroll_view(struct term *t, int lines)
{
	if (t->using_alt) return;
	t->view += lines;
	if (t->view > t->sb_count) t->view = t->sb_count;
	if (t->view < 0) t->view = 0;
	term_mark_all(t);
}
