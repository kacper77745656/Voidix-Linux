/* vwin: a window for our own apps (milestone 9b). One xdg-toplevel with a software-drawn picture (vkit), the mouse,
 * the keyboard (with key repeat, which the compositor leaves to the app), scrolling, the clipboard (text and PNG) and a
 * small event loop with one timer and a few extra file descriptors. Written on plain libwayland like any app.
 *
 * Everything the app sees is in PHYSICAL pixels (a window of 900 x 600 logical pixels on the 2x screen is 1800 x 1200 here);
 * `scale` says how many physical pixels one logical pixel is, so an app multiplies its layout numbers by it (vkit's rule).
 */
#ifndef VAPPS_VWIN_H
#define VAPPS_VWIN_H
#include <stdint.h>
#include "vk.h"

struct vwin;
struct wl_display;

enum { VW_PTR_MOVE, VW_PTR_DOWN, VW_PTR_UP, VW_PTR_LEAVE };
/* Modifier bits in the `mods` the key callback gets. */
enum { VW_SHIFT = 1, VW_CAPS = 2, VW_CTRL = 4, VW_ALT = 8, VW_ALTGR = 128 };

struct vwin_ops {
	void (*draw)(struct vwin *w, struct vk_canvas *c);                       /* paint the whole window */
	void (*pointer)(struct vwin *w, int what, int x, int y, int button);     /* button: BTN_LEFT, BTN_RIGHT ... */
	void (*scroll)(struct vwin *w, int x, int y, int dy);                    /* dy > 0: the content moves up (wheel down) */
	void (*scroll_x)(struct vwin *w, int x, int y, int dx);                  /* sideways, dx > 0: the content moves left */
	void (*pinch)(struct vwin *w, int x, int y, double factor);              /* two fingers on the touchpad; > 1: apart (closer), since the last call */
	void (*key)(struct vwin *w, unsigned code, uint32_t ch, int mods);       /* a key press or repeat; ch: what it types, or 0 */
	void (*timer)(struct vwin *w);                                           /* the time given to vwin_wake_at has come */
	void (*resized)(struct vwin *w);                                         /* w->w, w->h changed (a draw follows) */
	void (*focus)(struct vwin *w, int has);                                  /* keyboard focus came or went */
	int (*close)(struct vwin *w);                                            /* the window was asked to close: 1 = quit now */
	/* NULL asks whether this window can be reused. A path is a completed Files drop. */
	int (*drop)(struct vwin *w, const char *path);
/* How the name of a copy starts that Files put into Downloads for one opening only (`keeps-file = no` in the app's description).
   The app removes it once it has read it. Files removes those that nobody read. */
#define VWIN_HANDED ".opened-"
	void (*fallback)(const char *app, const char *path); /* Files launches a new window */
	int (*moving)(struct vwin *w, struct vk_canvas *c);  /* draws only what moves by itself (vwin_redraw_moving, below) */
};

struct vwin {
	void *user;
	const struct vwin_ops *ops;
	int w, h;                      /* picture size in physical pixels */
	int scale;                     /* 1 .. 4 */
	int mods;                      /* modifiers held now */
	int px, py;                    /* the pointer, physical pixels (valid while pointer_in) */
	int pointer_in;
	int active;                    /* the window is the active one */
	int kbd;                       /* the keys come to this window now (not while a menu of the shell has them) */
	int maximized;                 /* the compositor has it maximised */
	uint32_t ev_time;              /* the compositor's time stamp (ms) of the newest mouse or key event */
	int scroll_wheel;              /* the newest scrolling came from a mouse wheel (else a touchpad) */
	struct vk_font *font;          /* Inter */
	/* For apps that draw only what changed (2026-11-22, Terminal). Before each draw call vwin sets `fresh`: 1 when the
	   picture is new or its contents are not known (draw all of it), 0 when it still holds the last picture drawn. An app
	   that changed only some rows says which with vwin_touched (once or more per draw call; vwin then looks only there for
	   changes, or, with touched_sure set, does not look at all and sends those rows). */
	int fresh;
	int touched_sure;
	int look_gen;                  /* counts the look's changes (vwin_look): an app that draws only what changed draws all of
	                                  it again when this changes (a whole picture is asked for then anyway) */
	void *priv;
};

long long vwin_now_ms(void);
long long vwin_picture_ms(void);  /* the time of the picture being made, the same in all runs of ops->draw for it (else: now) */
/* Open the window and show it (returns NULL and prints why if the compositor cannot be reached). */
struct vwin *vwin_create(const char *title, const char *app_id, int logical_w, int logical_h, int min_w, int min_h,
                         const struct vwin_ops *ops, void *user);
/* Run until vwin_quit or a close that was agreed to. */
void vwin_run(struct vwin *w);
void vwin_drag_begin(struct vwin *w, const char *app, const char *alternate);
void vwin_drag_cancel(struct vwin *w);
/* NULL for a local drop, "" for an incompatible window. Valid during button-up. */
const char *vwin_drag_target(struct vwin *w, uint32_t *token);
void vwin_drag_deliver(struct vwin *w, uint32_t token, const char *app, const char *path);
void vwin_quit(struct vwin *w);
void vwin_next_frame(struct vwin *w);             /* one redraw at the compositor's pace, called inside draw */
void vwin_redraw(struct vwin *w);                  /* ask for a new picture (made soon, never more than one per loop turn) */
/* For an app whose draw call paints its whole picture with vkit's calls every time (2026-12-26): only what changed is drawn,
   checked and sent (vkit/vk_page.h). ops->draw is run more than once for a picture: first only to see what changed, again when
   it handled a click or a key and asked for a new picture, and then to draw. So it must draw the same when it is run again
   (what moves by itself goes by vwin_picture_ms), and pixels it writes itself must be noted (vk_note). Such an app does not use
   fresh, vwin_touched and vwin_moved. For tests: VWIN_CHECK=1 compares every picture with one drawn whole, 2 also says what was
   drawn; VWIN_WHOLE=1 draws whole pictures. */
void vwin_page(struct vwin *w);
/* Ask for a picture in which only rows y0 .. y1 - 1 (physical px) can look different (a hover, a caret blink): the draw
   call runs as always, but its canvas lets only those rows be drawn into (vk_canvas's clip; the rest still shows the last
   picture), and only they are looked at and sent. Several requests before the picture: the rows from the first to the last
   of them. A whole picture asked for too (vwin_redraw, any input) wins. Only for apps that draw their whole picture every
   time, starting with vk_fill or vk_clear, and do not use vwin_moved. */
void vwin_redraw_rows(struct vwin *w, int y0, int y1);
/* The same at a time (vwin_now_ms), without calling ops->timer; for the draw call only: each picture forgets the time, and
   a draw call that still wants it asks again. Several in one draw call: the earliest time, all of their rows. */
void vwin_redraw_rows_at(struct vwin *w, long long ms, int y0, int y1);
/* In the draw call (see `fresh` above): rows y0 .. y1 - 1 (physical px) may have changed; vwin_touched(w, 0, 0): nothing
   changed. Without a call, any row may have. */
void vwin_touched(struct vwin *w, int y0, int y1);
/* In the draw call: rows y .. y + h - 1 of the picture now show what rows y + dy .. of the last picture showed (the app
   moved them itself, e.g. with memmove); the |dy| rows that came in at one edge must be drawn and touched. The compositor
   moves its own copy (voidix_scroll_v1, scrolling on the GPU), so the moved rows need not be touched. One per picture. */
void vwin_moved(struct vwin *w, int y, int h, int dy);
/* Something that moves by itself (a turning record, a progress bar) in a window that otherwise stays as it is (2026-12-22:
   V-Music drew and checked all 5 million pixels for each step of its record). An app that sets ops->moving gets a call of
   it instead of ops->draw for a picture asked for only by vwin_next_frame or vwin_redraw_moving: it draws into the last
   picture and names every box it drew (vwin_touched_box, physical px); only those are sent, without looking for changes.
   When it returns 0, or anything else asked for a picture as well, a whole one is made. */
void vwin_redraw_moving(struct vwin *w);
void vwin_touched_box(struct vwin *w, int x, int y, int bw, int bh);
/* For something that moves over what draw() shows (a playhead). draw() does not draw it but calls vwin_on_top: ops->moving is
   called once that picture is finished, to put it on top. ops->moving calls vwin_cover for its box before drawing it: what is
   there now is kept, and is back before the next picture of any kind. The box counts as touched. Two at a time. */
void vwin_on_top(struct vwin *w);
void vwin_cover(struct vwin *w, int x, int y, int bw, int bh);
void vwin_wake_at(struct vwin *w, long long ms);   /* call ops->timer at this time (vwin_now_ms), 0 cancels */
void vwin_wake_sooner(struct vwin *w, long long ms);   /* the same, unless a time before `ms` is already set */
int vwin_watch_fd(struct vwin *w, int fd, void (*cb)(struct vwin *w, int fd, void *ud), void *ud);   /* readable */
void vwin_unwatch_fd(struct vwin *w, int fd);
void vwin_watch_out(struct vwin *w, int fd, int on);     /* a watched fd: call back also when it can be written to */
void vwin_set_title(struct vwin *w, const char *title);
/* The look Settings chose (vcomp/look.h): read when the window is made and again whenever Settings writes it (inotify on its
   folder, LOOK_DIR, or VWIN_LOOK_DIR for tests; a change counts up look_gen and asks for a whole picture). */
struct look;
const struct look *vwin_look(struct vwin *w);
/* The window buttons in the app's own top row.
   The dots are centred in the row whose top is row_y and height row_h (physical px), the first LOOK_DOT_X logical px from
   the window's left edge: the app leaves LOOK_DOTS_W free at the left of that row. hover, down: the dot under the pointer
   and the one held (LOOK_DOT_*), or -1. vwin_dot_at: the dot at x, y, or -1. vwin_dot_do: what a click on it does (close
   is the same as the compositor asking: ops->close decides). */
void vwin_dots_draw(struct vwin *w, struct vk_canvas *c, int row_y, int row_h, int hover, int down);
int vwin_dot_at(struct vwin *w, int row_y, int row_h, int x, int y);
void vwin_dot_do(struct vwin *w, int dot);
void vwin_close(struct vwin *w);
/* Apps that draw their own top row with the window buttons ("titlebar = app" in the .app file; all of ours): start a
   move or a resize (edges: xdg_toplevel's, top 1, bottom 2, left 4, right 8) while the left button is held, minimise,
   maximise or restore. */
void vwin_move(struct vwin *w);
void vwin_resize(struct vwin *w, unsigned edges);
void vwin_minimize(struct vwin *w);
void vwin_toggle_maximize(struct vwin *w);
/* Returns malloc'd bytes, or NULL on failure. An oversized offer sets *len to limit + 1. */
int vwin_clip_has_png(struct vwin *w);
unsigned char *vwin_clip_png(struct vwin *w, size_t limit, size_t *len);
void vwin_clip_set(struct vwin *w, const char *utf8);
char *vwin_clip_get(struct vwin *w);               /* the clipboard's text, malloc'd, or NULL */
void vwin_destroy(struct vwin *w);

/* For the Snipping app (milestone 9b). vwin_set_prepare: a function vwin_create calls once the compositor is reached and before
   the window is made; it may bind other globals (a registry of its own) and wait for their first events. If it returns non-zero the
   window starts fullscreen. vwin_set_fullscreen: ask for fullscreen (and back again, to the earlier size). vwin_display: the
   connection (for other protocols). */
void vwin_set_prepare(int (*cb)(struct wl_display *dpy, void *ud), void *ud);
void vwin_set_fullscreen(struct vwin *w, int on);
struct wl_display *vwin_display(struct vwin *w);

#endif
