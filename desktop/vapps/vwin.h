/* vwin: a window for our own apps (milestone 9b). One xdg-toplevel with a software-drawn picture (vkit), the mouse,
 * the keyboard (with key repeat, which the compositor leaves to the app), scrolling, the clipboard (plain text) and a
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
	void (*key)(struct vwin *w, unsigned code, uint32_t ch, int mods);       /* a key press or repeat; ch: what it types, or 0 */
	void (*timer)(struct vwin *w);                                           /* the time given to vwin_wake_at has come */
	void (*resized)(struct vwin *w);                                         /* w->w, w->h changed (a draw follows) */
	void (*focus)(struct vwin *w, int has);                                  /* keyboard focus came or went */
	int (*close)(struct vwin *w);                                            /* the window was asked to close: 1 = quit now */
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
	int only_top;                  /* >0: the app changes only the rows above this (physical px) once its first picture is out;
	                                  the rest is under something else (Mistral: the page). Saves looking at every row. */
	struct vk_font *font;          /* Inter */
	/* For apps that draw only what changed (2026-11-22, Terminal). Before each draw call vwin sets `fresh`: 1 when the
	   picture is new or its contents are not known (draw all of it), 0 when it still holds the last picture drawn. An app
	   that changed only some rows says which with vwin_touched (once or more per draw call; vwin then looks only there for
	   changes, or, with touched_sure set, does not look at all and sends those rows). */
	int fresh;
	int touched_sure;
	void *priv;
};

long long vwin_now_ms(void);
/* Open the window and show it (returns NULL and prints why if the compositor cannot be reached). */
struct vwin *vwin_create(const char *title, const char *app_id, int logical_w, int logical_h, int min_w, int min_h,
                         const struct vwin_ops *ops, void *user);
/* Run until vwin_quit or a close that was agreed to. */
void vwin_run(struct vwin *w);
void vwin_quit(struct vwin *w);
void vwin_redraw(struct vwin *w);                  /* ask for a new picture (made soon, never more than one per loop turn) */
/* In the draw call (see `fresh` above): rows y0 .. y1 - 1 (physical px) may have changed; vwin_touched(w, 0, 0): nothing
   changed. Without a call, any row may have. */
void vwin_touched(struct vwin *w, int y0, int y1);
/* In the draw call: rows y .. y + h - 1 of the picture now show what rows y + dy .. of the last picture showed (the app
   moved them itself, e.g. with memmove); the |dy| rows that came in at one edge must be drawn and touched. The compositor
   moves its own copy (voidix_scroll_v1, scrolling on the GPU), so the moved rows need not be touched. One per picture. */
void vwin_moved(struct vwin *w, int y, int h, int dy);
void vwin_wake_at(struct vwin *w, long long ms);   /* call ops->timer at this time (vwin_now_ms), 0 cancels */
void vwin_wake_sooner(struct vwin *w, long long ms);   /* the same, unless a time before `ms` is already set */
int vwin_watch_fd(struct vwin *w, int fd, void (*cb)(struct vwin *w, int fd, void *ud), void *ud);   /* readable */
void vwin_unwatch_fd(struct vwin *w, int fd);
void vwin_set_title(struct vwin *w, const char *title);
/* Apps that draw their own top row with the window buttons ("titlebar = app" in the .app file; the Terminal app): start a
   move or a resize (edges: xdg_toplevel's, top 1, bottom 2, left 4, right 8) while the left button is held, minimise,
   maximise or restore. */
void vwin_move(struct vwin *w);
void vwin_resize(struct vwin *w, unsigned edges);
void vwin_minimize(struct vwin *w);
void vwin_toggle_maximize(struct vwin *w);
void vwin_clip_set(struct vwin *w, const char *utf8);
char *vwin_clip_get(struct vwin *w);               /* the clipboard's text, malloc'd, or NULL */
void vwin_destroy(struct vwin *w);

/* For the Snipping app (milestone 9b). vwin_set_prepare: a function vwin_create calls once the compositor is reached and before
   the window is made; it may bind other globals (a registry of its own) and wait for their first events. If it returns non-zero the
   window starts fullscreen. vwin_set_fullscreen: ask for fullscreen (and back again, to the earlier size). vwin_display: the
   connection (for other protocols). vwin_clip_get_png: the clipboard's PNG picture (malloc'd, *n bytes), or NULL. */
void vwin_set_prepare(int (*cb)(struct wl_display *dpy, void *ud), void *ud);
void vwin_set_fullscreen(struct vwin *w, int on);
struct wl_display *vwin_display(struct vwin *w);
unsigned char *vwin_clip_get_png(struct vwin *w, size_t *n);

/* For Mistral, the browser (2026-11-15): WebKit draws the page into a part of our window (a subsurface) and needs things the
   other apps do not: a main loop of its own (GLib's), the keyboard as it arrives (the key map, every key down and up, the
   modifier state) and the clipboard's changes.
   vwin_set_raw is called before vwin_create (the key map arrives while the window is being made). vwin_fd and
   vwin_loop_...: the loop in pieces, see vwin.c. vwin_surface: the window's surface (the parent of the page's).
   vwin_clip_owned: the clipboard's text is ours (set with vwin_clip_set). */
struct wl_surface;
struct vwin_raw {
	void (*keymap)(struct vwin *w, int fd, uint32_t size);                   /* the XKB key map; the callee closes fd */
	void (*key)(struct vwin *w, unsigned code, int pressed);                 /* every key, also the modifier keys, no repeats */
	void (*mods)(struct vwin *w, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group);
	void (*scroll_x)(struct vwin *w, int x, int y, int dx);                  /* sideways scrolling */
	void (*selection)(struct vwin *w, int has_text, int ours);               /* the clipboard has other content now */
};
void vwin_set_raw(const struct vwin_raw *raw);
int vwin_fd(struct vwin *w);
int vwin_loop_prepare(struct vwin *w, int *timeout);
void vwin_loop_read(struct vwin *w, int readable);
int vwin_loop_due(struct vwin *w);
int vwin_loop_dispatch(struct vwin *w);
struct wl_surface *vwin_surface(struct vwin *w);
int vwin_clip_owned(struct vwin *w);

#endif
