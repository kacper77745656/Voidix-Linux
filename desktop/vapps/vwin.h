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
	struct vk_font *font;          /* Inter */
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
void vwin_wake_at(struct vwin *w, long long ms);   /* call ops->timer at this time (vwin_now_ms), 0 cancels */
int vwin_watch_fd(struct vwin *w, int fd, void (*cb)(struct vwin *w, int fd, void *ud), void *ud);   /* readable */
void vwin_unwatch_fd(struct vwin *w, int fd);
void vwin_set_title(struct vwin *w, const char *title);
void vwin_clip_set(struct vwin *w, const char *utf8);
char *vwin_clip_get(struct vwin *w);               /* the clipboard's text, malloc'd, or NULL */
void vwin_destroy(struct vwin *w);

#endif
