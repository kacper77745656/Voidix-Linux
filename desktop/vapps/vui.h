/* vui: widgets for our own apps, on top of vwin and vkit (milestone 9b). "Immediate mode": the app's draw function runs
 * the widget calls from top to bottom every time the picture is made; a button call draws the button and returns 1 if it
 * was clicked since the last picture. There is no widget tree to keep in step with the app's own data.
 *
 * All sizes are physical pixels. `ui->s` is the scale: write `S(ui, 12)` for "12 logical pixels".
 * The colours are the desktop shell's, with the backgrounds a little darker (2026-12-07).
 */
#ifndef VAPPS_VUI_H
#define VAPPS_VUI_H
#include "vwin.h"
#include "look.h"                    /* LOOK_DOTS_W: the room vui_top_row's window buttons take */

/* The colours live in a table, so that a palette can be changed in one place. */
extern uint32_t vui_theme[13];
#define C_BG        vui_theme[0]
#define C_PANEL     vui_theme[1]
#define C_LINE      vui_theme[2]
#define C_BORDER    vui_theme[3]
#define C_HOVER     vui_theme[4]
#define C_ACCENT    vui_theme[5]
#define C_LIGHT     vui_theme[6]
#define C_TEXT      vui_theme[7]
#define C_TEXT2     vui_theme[8]
#define C_OFF       vui_theme[9]
#define C_TILE      vui_theme[10]
#define C_FIELD     vui_theme[11]
#define C_DANGER    vui_theme[12]

struct vui_rect { int x, y, w, h; };

struct vui {
	struct vwin *win;
	struct vk_canvas *cv;                 /* where widgets draw now (the window, or a scroll area's own picture) */
	int ox, oy;                           /* where cv's top left is in the window */
	int s;                                /* scale */
	struct vk_font *font;
	int mx, my;                           /* pointer in window coordinates; -1 when outside */
	int down;                             /* left button held */
	int click, rclick;                    /* a left / right click completed since the last picture */
	int click_x, click_y;                 /* where the left button went down */
	int press;                            /* the left button went down since the last picture */
	struct look_recoil recoil;
	int scroll;                           /* wheel movement since the last picture (physical px) */
	struct vui_slide { struct vui_rect r; int off, max; } slides[6];   /* the last picture's scroll areas in the window */
	int nslides;                          /* (more than there is room for: vui_scroll does not go by them) */
	int had_input;                        /* this picture follows a click, a press or a key */
	int nid, active, focus;               /* widget numbers in call order; the one being held; the text field with the keys */
	int hover_id;                         /* the hit under the pointer in the last picture (for deciding redraws) */
	int rows_ok;                          /* set by the app: a hover or a caret blink redraws only its own rows
	                                         (vwin_redraw_rows; the app clears its picture with vk_fill or vk_clear) */
	int caret_y0, caret_y1;               /* the window's rows of the text field with the focus in this picture (none: equal) */
	int caret_still;                      /* set by the app: the text fields' caret stays lit and does not blink */
	struct vui_hit { struct vui_rect r; int id, nodrag; } *hits;   /* where each widget of the last picture can be clicked (grows as needed: */
	int nhits, hits_cap;                                    /* before 2026-12-06 a fixed 256, and widgets after those could not be hit) */
	struct vui_key { unsigned code; uint32_t ch; int mods, after_press; } *keys;   /* typed since the last picture */
	int nkeys, keys_cap;                                    /* (before, a fixed 16: more between two pictures were lost) */
	int cursor, anchor;                   /* text field editing (byte offsets) */
	long long blink0;
	struct vui_rect clip;                 /* widgets outside it cannot be hit (a scroll area's window) */
	int clip_on;
	int shx, shy;                         /* what is added to a widget's x, y to get the window position (a scrolled area: -offset) */
	struct vk_canvas *saved_ptr;          /* the window's picture while a scroll area is drawn */
	int saved_ox, saved_oy, saved_shy;
	struct vk_canvas area;                /* the scroll area: the part of the window's picture it covers (not a copy) */
	int top_id;                           /* vui_top_row's free part in this picture, -1 none */
	long long top_click;                  /* when it was last pressed (a double click maximises) */
};
#define S(ui, n) ((n) * (ui)->s)
/* Where a point given to a widget call lands in the current picture (use it when drawing by hand onto ui->cv). */
#define VX(ui, x) ((x) + (ui)->shx - (ui)->ox)
#define VY(ui, y) ((y) + (ui)->shy - (ui)->oy)

void vui_init(struct vui *ui, struct vwin *w);
/* Call these from the window's callbacks. */
void vui_pointer(struct vui *ui, int what, int x, int y, int button);
/* No picture is asked for when all scroll areas under the pointer are at that end already (or fit). An app that uses
   ui->scroll itself over a scroll area adds to it and calls vwin_redraw instead. */
void vui_scroll(struct vui *ui, int dy);
void vui_key(struct vui *ui, unsigned code, uint32_t ch, int mods);
/* Around one picture. */
void vui_begin(struct vui *ui, struct vk_canvas *c);
void vui_end(struct vui *ui);

/* Is the pointer inside this rectangle (and inside the current clip)? */
int vui_over(struct vui *ui, struct vui_rect r);

int vui_text(struct vui *ui, int x, int y, int h, const char *text, int px, uint32_t col, int weight, int maxw); /* width */
/* A pushed button: text centred. kind 0 normal, 1 accent (main action), 2 danger. Returns 1 when clicked. */
int vui_button(struct vui *ui, struct vui_rect r, const char *text, int kind, int enabled);
/* A pill of n parts (labels), part `sel` lit (-1: none). Returns the part clicked, or -1. */
int vui_choice(struct vui *ui, struct vui_rect r, const char *const *labels, int n, int sel, int enabled, uint32_t track);
/* An on/off switch at (x, y), 44 x 24 logical. Returns 1 when clicked (the caller changes its value). */
int vui_toggle(struct vui *ui, int x, int y, int on, int enabled);
/* Outlined action tile. The caller draws the icon and labels. */
int vui_tile(struct vui *ui, struct vui_rect r, int radius);
/* A button that is only an icon (VK_ICON_*), 20 px, on nothing until the pointer is over it. */
int vui_icon(struct vui *ui, struct vui_rect r, int icon, int enabled);
/* A row that can be clicked (selection lists): hover fill, `selected` fill. Returns 1 when clicked. */
int vui_row(struct vui *ui, struct vui_rect r, int selected, float radius);
/* The app menu button: three dots in a column, always at the top right of the top bar. `open` draws it pressed while its popup is shown. Returns 1 when clicked. */
int vui_kebab(struct vui *ui, struct vui_rect r, int open);
/* A slider, value 0..max. Returns 1 while it is being changed (value updated). */
int vui_slider(struct vui *ui, struct vui_rect r, int *value, int max);
/* A text field. Returns 1 when Enter was pressed in it, -1 when Escape was. `password` shows dots.
   The field takes the keys while it has the focus (click it to give it the focus; vui_focus sets it from code). */
int vui_field(struct vui *ui, struct vui_rect r, char *buf, size_t cap, int password, const char *hint);
/* A search field, the same in every app: a magnifier, `hint`, and while it is empty the shortcut at the right (`keys`, NULL:
   none); with text a cross that clears it. Esc clears it and gives the keys back. Returns as vui_field; the app compares the
   text to see what changed. */
int vui_search(struct vui *ui, struct vui_rect r, char *buf, size_t cap, const char *hint, const char *keys);
/* The same for text on the heap, of the size it needs: *buf (malloc'd, or vk_nothing with *cap 0) grows as it is typed into,
   up to max bytes with its 0. vui_buf_set puts a text in (at most max - 1 bytes of it; max 0: all), vui_buf_free gives the
   room back (*buf becomes vk_nothing). (2026-12-06) */
int vui_field_grow(struct vui *ui, struct vui_rect r, char **buf, size_t *cap, size_t max, int password, const char *hint);
void vui_buf_set(char **buf, size_t *cap, size_t max, const char *s);
void vui_buf_free(char **buf, size_t *cap);
void vui_focus(struct vui *ui, int id);
void vui_focus_next(struct vui *ui);       /* the next text field drawn gets the focus (when a form appears) */
/* The caret of a text field blinks for ten seconds after the last key or click and then stays lit, and it is only there while
   the window has the keyboard: a window that is only looked at, or not looked at, does not wake up twice a second for ever
   (review 2026-11). `since` is the time of that last key or click. vui_caret_on: is the caret to be drawn now; vui_caret_next:
   when it changes next (0: not any more). vui_caret_due: the same for this vui's own text field (0 if none has the focus). */
int vui_caret_on(long long since);
long long vui_caret_next(long long since);
long long vui_caret_due(struct vui *ui);
/* Scrolling: draw everything of the area between begin and end; `*offset` is how far it is scrolled (physical px). The
   widgets inside use window coordinates as if the area was not scrolled and started at r.x, r.y. */
void vui_scroll_begin(struct vui *ui, struct vui_rect r, int content_h, int *offset);
void vui_scroll_end(struct vui *ui);
/* An area the app scrolls itself (vui_scroll_begin does this for its own): r is at `off` of `max`, for vui_scroll. */
void vui_slide(struct vui *ui, struct vui_rect r, int off, int max);
/* Only rows y0 .. y1 - 1 (of the picture) of a scroll area r are drawn: the widgets are placed as between vui_scroll_begin
   and vui_scroll_end with this offset, but only that part of the picture is drawn into (the rest is left as it is). The
   offset is not changed (the app applied the scrolling itself). Ends with vui_scroll_end. */
void vui_scroll_part(struct vui *ui, struct vui_rect r, int y0, int y1, int offset);
void vui_divider(struct vui *ui, int x, int y, int w);
/* The app's own top row (the look redesign, 2026-12-15: no title strip on any window). Call it first in the picture, before
   the widgets in the row: it draws the window buttons at the row's left (vwin_dots_draw: leave LOOK_DOTS_W free there),
   and a press on a part of r no widget drawn after it takes moves the window; a double click there maximises or restores.
   A press on a widget in r that is then dragged (more than 6 px) moves the window too, except in a text field; a press let go where it was still clicks it.
   vui_top_area: the same, with the buttons centred in the top dots_h of r (r can be taller: the whole head of the app). */
void vui_top_row(struct vui *ui, struct vui_rect r);
void vui_top_area(struct vui *ui, struct vui_rect r, int dots_h);

/* The frame of an app (2026-12-22; before, every app drew its own, all a little different): a strip of C_PANEL across the
   top, LOOK_TOP high, with the window buttons and the app's name, and where it has places or pages a column of C_PANEL at the
   left, LOOK_SIDEBAR wide, down to `bottom`. vui_header is called where vui_top_row would be; a press on nothing moves the
   window as far down as `head` (px; 0: the strip). */
void vui_header(struct vui *ui, const char *name, int head);
void vui_title(struct vui *ui, const char *name, int head);       /* the same on what is drawn already, without the strip */
/* The tools under the strip, a row 36 high: an icon and a word, with its left at *x, which moves on to the next one's place.
   compact: the words alone, a little smaller. vui_tool_gap: a thin line between two groups of them. */
int vui_tool(struct vui *ui, int *x, int y, int icon, const char *label, int enabled, int compact);
void vui_tool_gap(struct vui *ui, int *x, int y);
/* The box of a menu or a list of choices that opens over the window, and a row in it (VUI_MENU_ROW high; mark: a dot before
   the choice that is set, and room for it before the others; -1: no choices). 1: clicked. */
#define VUI_MENU_ROW 34
void vui_popup(struct vui *ui, struct vui_rect r);
int vui_popup_row(struct vui *ui, struct vui_rect r, int icon, const char *label, int mark, int enabled);
void vui_side(struct vui *ui, int bottom);
/* A row of the column at y: icon (VK_ICON_NONE: none), name, and at the right a small note (NULL: none). Rows are
   VUI_SIDE_ROW high, one every VUI_SIDE_STEP; the first at VUI_SIDE_TOP is level with a bar of buttons beside it. 1: clicked.
   vui_side_rect: its place. vui_side_title: the name of a group of rows, VUI_SIDE_TITLE high. */
#define VUI_SIDE_TOP 51
#define VUI_SIDE_ROW 38
#define VUI_SIDE_STEP 40
#define VUI_SIDE_TITLE 30
struct vui_rect vui_side_rect(struct vui *ui, int y);
int vui_side_row(struct vui *ui, int y, int icon, const char *name, const char *note, int selected);
void vui_side_label(struct vui *ui, int y, int icon, const char *name, const char *note, int selected);      /* only its icon and words, over a mark of your own */
void vui_side_title(struct vui *ui, int y, const char *name);
/* The name over a group of settings, 28 high, and the card they lie on. */
#define VUI_SECTION 28
void vui_section(struct vui *ui, int x, int y, int w, const char *name);
void vui_card(struct vui *ui, struct vui_rect r);
/* How a slider looks: a line from x, w long, filled up to `at`, with a knob. */
void vui_track(struct vui *ui, int x, int cy, int w, int at, int held);

#endif
