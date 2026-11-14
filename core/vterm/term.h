/* Terminal emulation (the screen model behind vterm): a subset of the
   xterm/VT220 control sequences, enough for bash, nano, top and other
   text programs. Described for programs by the terminfo entry "voidix"
   (vterm/voidix.ti). Independent of the display, so it can be tested. */
#ifndef VOIDIX_TERM_H
#define VOIDIX_TERM_H
#include <stdint.h>
#include <stddef.h>

/* Colours: 0-255 = palette index; COL_RGB | 0xRRGGBB = true colour. */
#define COL_DEFAULT 0x02000000u
#define COL_RGB     0x01000000u

enum { A_BOLD = 1, A_DIM = 2, A_ITALIC = 4, A_UNDERLINE = 8, A_BLINK = 16, A_REVERSE = 32,
       A_HIDDEN = 64, A_STRIKE = 128 };

struct cell {
	uint32_t ch;
	uint32_t fg, bg;
	uint16_t attr;
};

struct saved_cursor {
	int x, y;
	struct cell pen;
	int g[2], gl, origin;
};

struct term {
	int cols, rows;
	struct cell *main, *alt, *grid;  /* grid = the screen in use */
	int using_alt;
	int x, y, wrapnext;
	struct cell pen;
	int top, bot;                    /* scroll region, inclusive */
	int origin, autowrap, insert, cursor_visible, app_cursor, app_keypad, bracketed_paste;
	int g[2], gl;                    /* charsets: 0 = ASCII, 1 = DEC line drawing */
	struct saved_cursor saved[2];    /* per screen */
	uint8_t *tabs;
	uint8_t *dirty;                  /* per row: needs redrawing */
	uint32_t last_ch;

	/* scroll-back (main screen only) */
	struct cell *sb;
	int sb_max, sb_head, sb_count;
	int view;                        /* lines scrolled back (0 = live) */

	/* parser */
	int state;
	int param[16], nparam, have_param;
	char priv, inter;
	uint32_t ucp;
	int uneed;

	/* answers to queries (cursor position, device attributes) */
	char reply[256];
	size_t replylen;
};

int term_init(struct term *t, int cols, int rows, int scrollback);
void term_free(struct term *t);
void term_write(struct term *t, const char *buf, size_t n);
/* Row y of what should be shown (taking scroll-back view into account). */
const struct cell *term_row(const struct term *t, int y);
void term_scroll_view(struct term *t, int lines);    /* + = back in history */
void term_mark_all(struct term *t);
int term_resize(struct term *t, int cols, int rows);   /* the terminal app's window changed size; 0, or -1: out of memory */

#endif
