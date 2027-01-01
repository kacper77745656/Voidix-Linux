/* The text of Workshop's chats: a text broken into lines of a width, plain or with the marks Claude uses (Markdown: headings,
 * lists, code, tables, bold, links), where parts can be marked and copied; and a box to write in that has several lines.
 *
 * All numbers are physical pixels. A place in a text is a byte in wtext.s, the text as it is shown (without the marks).
 */
#ifndef WORKSHOP_TEXT_H
#define WORKSHOP_TEXT_H
#include <stddef.h>
#include <stdint.h>
#include "vk.h"

struct wt_run { int off, len, x, w, style; };
struct wt_line { int y, h, base, px, off, end, run, nruns, x0, x1, look, depth; };
struct wtext {
	char *s;
	int n, cap;
	struct wt_run *run;
	int nrun, run_cap;
	struct wt_line *line;
	int nline, line_cap;
	int w, scale, h, used;         /* laid out for this width and scale; its height; how wide the widest line is */
};
/* marks 0: as it is, every byte of it in s. 1: with Claude's marks. 2: all of it is code. Below 0: as 0, and its first -marks bytes are
   a command, in another colour. px: the size of the letters. */
void wt_lay(struct wtext *t, struct vk_font *f, const char *text, int marks, int px, int w, int scale);
void wt_free(struct wtext *t);
/* With its top left at x, y of c. a .. b: the part that is marked. */
void wt_draw(const struct wtext *t, struct vk_canvas *c, struct vk_font *f, int x, int y, uint32_t col, int a, int b);
int wt_at(const struct wtext *t, struct vk_font *f, int x, int y);                   /* the place nearest to x, y */
void wt_where(const struct wtext *t, struct vk_font *f, int at, int *x, int *y, int *h);   /* (plain texts) */
void wt_word(const struct wtext *t, int at, int *a, int *b);
/* One line in the letters of the Terminal, at most maxw wide. */
int wt_mono(struct vk_canvas *c, int x, int y, const char *s, int n, int scale, uint32_t col, int maxw);

/* The box to write in. */
struct wedit {
	char *s;
	int n, cap, at, from;          /* the caret; where the marked part begins (from == at: none) */
	int want_x;                    /* going up and down keeps to this column, -1: none */
	struct wtext t;
	struct wundo { char *s; int at; } *undo;
	int nundo, undo_cap, undo_at, typing;
	long long touched;             /* vwin_now_ms of the last key: the caret */
	int changed, laid, marks, px;  /* changed counts up with the text; t is that of `laid` */
};
/* e->t is laid out if the text or one of these is another than last time. Up, down, home and end do it themselves. */
void we_lay(struct wedit *e, struct vk_font *f, int marks, int px, int w, int scale);
void we_set(struct wedit *e, const char *s);
void we_free(struct wedit *e);
void we_put(struct wedit *e, const char *s);           /* in place of what is marked */
/* A key; 1 if it was one for the box. copied: what it put on the clipboard (free it), or NULL. Pasting is the window's. */
int we_key(struct wedit *e, struct vk_font *f, unsigned code, uint32_t ch, int mods, char **copied);
#endif
