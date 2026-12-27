/* vsheet: the Spreadsheet's document, without any window.
 *
 * One sheet of up to VS_ROWS x VS_COLS cells (A1 .. ZZ10000). A cell holds what was typed (`src`): a number ("12", "-3.5",
 * "12%", "£4.20"), text, or a formula starting with "=". Formulas support numbers, quoted text, cell references
 * (A1, $A$1), ranges in function arguments, arithmetic, comparisons, text concatenation and parentheses.
 * vsformula.def lists the functions shared by the evaluator and the Insert Function picker.
 * A formula that cannot be read shows #ERROR!, and a formula that needs its own result shows #CYCLE!.
 * Every formula is worked out again after every change (vs_recalc): small sheets, no dependency graph needed.
 *
 * Also kept per sheet: column widths, a filter per column (rows below row 1 whose cell does not contain the filter text are
 * hidden; row 1 is the header) and charts (bar, line, pie) drawn from a range and placed over the grid.
 */
#ifndef VAPPS_VSHEET_H
#define VAPPS_VSHEET_H
#include <stddef.h>
#include <stdint.h>

#define VS_ROWS 10000
#define VS_COLS 702                     /* A .. ZZ */
#define VS_COLW 100                     /* default column width, logical px */
#define VS_NCOLOURS 8
#define VS_MAX_CHARTS 16
#define VS_MAX_SRC 4096
#define VS_MAX_FILL 100000

enum { VS_BOLD = 1, VS_ITALIC = 2 };
enum { VA_AUTO, VA_LEFT, VA_CENTRE, VA_RIGHT };
enum { VN_GENERAL, VN_NUMBER, VN_PERCENT, VN_POUNDS };
struct vs_fmt {
	uint8_t flags;                      /* VS_BOLD | VS_ITALIC */
	uint8_t align;                      /* VA_* (auto: numbers right, text left) */
	uint8_t num;                        /* VN_* */
	uint8_t dec;                        /* decimals for NUMBER, PERCENT, POUNDS (0..8) */
	uint8_t col;                        /* text colour: index in the palette (0 = normal) */
	uint8_t fill;                       /* background: 0 none, else 1 + index in the palette of fills */
};

enum { VC_EMPTY, VC_NUM, VC_TEXT, VC_ERR };
struct vs_cell {
	int r, c;                           /* 0-based */
	char *src;                          /* NULL or "" = empty; vs_src_changed(cell) after changing it */
	struct vs_fmt f;
	/* worked out by vs_recalc */
	int fixed;                          /* not a formula, and worked out: it stays as it is until src changes */
	int kind;
	int isbool;                         /* VC_NUM that is TRUE (1) or FALSE (0), from a comparison */
	double num;
	char *str;                          /* VC_TEXT: the text; VC_ERR: the error's name */
	unsigned gen;
	int busy;
};

enum { CH_BAR, CH_LINE, CH_PIE };
struct vs_chart { int kind, r0, c0, r1, c1, x, y, w, h; char title[96]; };   /* x, y, w, h: logical px over the grid */

struct vsheet {
	struct vs_cell **cells;             /* every cell that has a src or a format */
	int n, cap;
	int *hash;                          /* open addressing: index into cells or -1 */
	int hcap;
	uint16_t colw[VS_COLS];             /* logical px */
	char *filter[VS_COLS];              /* NULL = none */
	int nfilters;
	struct vs_chart chart[VS_MAX_CHARTS];
	int ncharts;
	unsigned gen;
};

extern const uint32_t vs_palette[VS_NCOLOURS];      /* text colours */
extern const uint32_t vs_fills[VS_NCOLOURS];        /* background colours */

struct vsheet *vs_new(void);
void vs_free(struct vsheet *s);
void vs_clear(struct vsheet *s);

struct vs_cell *vs_get(const struct vsheet *s, int r, int c);              /* NULL if nothing there */
struct vs_cell *vs_cell(struct vsheet *s, int r, int c);                   /* made if needed; NULL: out of memory */
int vs_set_src(struct vsheet *s, int r, int c, const char *src);           /* "" empties it; 0 or -1 */
static inline void vs_src_changed(struct vs_cell *cl) { cl->fixed = 0; }
void vs_recalc(struct vsheet *s);
void vs_used(const struct vsheet *s, int *rows, int *cols);                /* rows/cols in use (from A1), 0 if none */

/* What a cell shows: its value written out with its number format (empty string for an empty cell). */
/* Find the next visible matching value or formula in reading order, wrapping once. */
const struct vs_cell *vs_find(const struct vsheet *s, const char *text, int r, int c, int backward, const char *hidden);
void vs_display(const struct vs_cell *cl, char *out, size_t n);
/* "A", "B", ... "ZZ"; "A1". */
void vs_colname(int c, char *out);
void vs_refname(int r, int c, char *out);
struct vs_range { int r0, c0, r1, c1; };
int vs_parse_range(const char *text, struct vs_range *range);           /* normalises first/last corners; 0 on failure */
int vs_sum_range(const struct vsheet *s, int r, int c, struct vs_range *range); /* nearest run above or left */

/* A formula moved by dr rows and dc columns (copying, sorting): its references that are not fixed with $ move too, as in
   Excel. A reference that would leave the sheet becomes #REF!. Not a formula: a copy. malloc'd. */
char *vs_shift(const char *src, int dr, int dc);
/* Fill from the top or left edge, copying formats and shifting relative references.
   skip_rows optionally points to VS_ROWS flags for filtered-out rows. Returns changes, or -1 with no edits. */
int vs_fill(struct vsheet *s, struct vs_range range, int right, const char *skip_rows);

/* Sort the block of rows r0..r1, columns c0..c1, by column `key` (numbers before text, empty last), up or down; the cells
   of a row move together, formulas with them; cells outside the block stay. */
void vs_sort(struct vsheet *s, int r0, int r1, int c0, int c1, int key, int down);
int vs_row_hidden(const struct vsheet *s, int r);                          /* hidden by a filter */
void vs_set_filter(struct vsheet *s, int c, const char *text);             /* NULL or "": none */

/* Files. vs_save: our own text format (malloc'd). vs_load: replaces the sheet; 0 or -1 with err (the sheet untouched). */
char *vs_save(const struct vsheet *s, size_t *n);
int vs_load(struct vsheet *s, const char *data, size_t n, char *err, size_t el);
/* The sheet as an Excel file (.xlsx): values, formulas (with their results), formats, column widths. Charts are not part of it. */
char *vs_xlsx(const struct vsheet *s, size_t *n);

#endif
