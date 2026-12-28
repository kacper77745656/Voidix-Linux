/* Private definitions shared by srv.c (core, surfaces, drawing), xdg.c
   (windows and popups) and seat.c (pointer, keyboard, clipboard). */
#ifndef VCOMP_SRV_PRIV_H
#define VCOMP_SRV_PRIV_H
#include "srv.h"
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include "xdg-shell-server-protocol.h"
#include "xdg-decoration-server-protocol.h"
#include "voidix-capture-v1-server-protocol.h"
#include "text.h"
#include "gpu.h"
#include "look.h"

#define SRV_MAX_DMG 16                      /* damage rectangles kept per commit; more: whole surface */
#define SRV_MAX_SIZE 16384                  /* largest buffer side */
#define SRV_MAX_PIXELS (32L * 1024 * 1024)  /* largest buffer (about 128 MB of pixels) */
#define SRV_MAX_MIMES 64                    /* clipboard formats one source may offer */
#define SRV_MAX_KEYS 32                     /* keys held down that are tracked */

enum role { ROLE_NONE, ROLE_TOPLEVEL, ROLE_POPUP, ROLE_PANEL };

/* Windows: no title strip and no border; corners rounded by the look
   (look_corner_radius), the window buttons plain round dots on the left (look.h LOOK_DOT_*), drawn by the app in its own top
   row, or by us over the top-left corner of an app that has none. In logical pixels. */
#define FR_RESIZE_MARGIN 6                  /* grab area for resizing, outside the window's edge */
#define FR_RESIZE_CORNER 14                 /* how far along an edge a corner grab reaches */
#define FR_MIN_W 200                        /* smallest window content when the app asks for nothing */
#define FR_MIN_H 120
#define COL_BORDER LOOK_LINE                  /* the Alt+Tab list's edge (windows have none) */
#define COL_TEXT LOOK_TEXT
#define COL_TEXT_IDLE LOOK_MUTED
#define COL_SELECT LOOK_SELECTED
#define COL_TILE LOOK_TILE
#define COL_BODY LOOK_BG                    /* behind an app's picture, where it does not cover the window */

enum snap { SNAP_NONE, SNAP_LEFT, SNAP_RIGHT };

/* Animations (step 6, anim.c): about 0.2 s, one style, a fade plus a small movement. */
#define ANIM_DEFAULT_MS 200
#define ANIM_RISE 12                        /* logical pixels a window moves while it fades in or out */
#define ANIM_GHOSTS 8                       /* pictures of windows that are going away, shown at the same time */
struct anim {
	int active;
	uint32_t t0;                            /* when it began (milliseconds, seat_now) */
	int dur;                                /* how long it takes (milliseconds) */
	int a0, a1;                             /* opacity at the start and the end: 0 to 256 */
	int dx0, dx1, dy0, dy1;                 /* offset from the real place at the start and the end (logical pixels) */
	int ease_in;                            /* 0: fast at first, slow at the end (things appearing); 1: the other way round */
	/* The kinds of the look's styles (2026-12-15). ANIM_SHIFT (0, the Fade style and the panels): moved by the offset.
	   ANIM_MORPH: the picture is drawn into a rectangle that goes from `from` to `to` (physical; `to` empty: the window's
	   place now, or with `cfg` the place and size it was last asked to take). ANIM_GENIE (Flow's minimise): the picture
	   pours into the rectangle `to` (its app's button), its bottom first; `rev`: it pours out of it. */
	int kind;
	struct rect from, to;
	int cfg, rev;
};
enum { ANIM_SHIFT, ANIM_MORPH, ANIM_GENIE };
/* A snapshot of a window that has gone (closed, minimised, or about to change shape), fading out. */
struct ghost {
	int active;
	struct rect r;                          /* where it was (physical) */
	unsigned tex;                           /* its picture in GPU memory, r.w x r.h, drawn by the GPU (premultiplied) */
	struct anim an;
	struct rect shown;                      /* where it was drawn last */
	float shadow;                           /* its shadow's strength (0: none) */
	int radius;                             /* its corners (physical) */
};

struct frame_cb { struct wl_resource *res; struct wl_list link; };

/* A set of rectangles an app made with wl_region (add and subtract, in the order it asked). */
#define RGN_MAX_OPS 256
struct rgn { int n, cap; struct { int add; struct rect r; } op[]; };   /* cap: room for this many (RGN_MAX_OPS at most) */
struct rgn *rgn_new(void);
struct rgn *rgn_copy(const struct rgn *r);
int rgn_contains(const struct rgn *r, int x, int y);                   /* r == NULL: everything */
int rgn_covers(const struct rgn *r, struct rect b);                     /* every point of b inside r (r == NULL: none) */

/* Cropping and scaling set through wp_viewport (viewport.c): the part of the picture to show (in surface units, so after the
   buffer scale) and the size it gets on the screen. Both unset: the whole picture at its own size. */
struct vport {
	int has_src; double sx, sy, sw, sh;
	int has_dst; int dw, dh;
};

/* The state a surface collects between commits. A synchronized subsurface keeps a second copy (`cache`) until its parent commits. */
struct pstate {
	int has_buffer;                         /* attach was called */
	struct wl_resource *buffer;             /* NULL: detach */
	struct wl_listener buffer_destroy;
	int listening;
	int scale;
	struct vport vp;
	struct { struct rect r; int in_buffer; } dmg[SRV_MAX_DMG];   /* damage, in surface or buffer pixels */
	int ndmg, dmg_full;
	struct wl_list frames;
	int has_input;                          /* set_input_region was called */
	struct rgn *input;                      /* NULL with has_input: the whole surface */
	int has_opaque;                         /* set_opaque_region was called */
	struct rgn *opaque;                     /* NULL with has_opaque: nothing is opaque */
	int mv_set, mv_y, mv_h, mv_dy;          /* voidix_scroll_v1.moved (scroll.c): rows moved since the last picture */
};

/* A subsurface (wl_subsurface): a surface drawn at a place inside another surface. Every surface has one of these for itself
   in `stack` too (res == NULL), so "above" and "below" the parent can be told. */
struct subsurf {
	struct surface *surf;
	struct surface *parent;                 /* NULL for a surface's own entry */
	struct wl_resource *res;                /* wl_subsurface */
	struct wl_list link;                    /* in parent->stack, bottom first */
	int x, y;                               /* where its top-left corner is inside the parent (logical pixels, the parent's own coordinates) */
	int pend_x, pend_y, pend_set;           /* set_position: applied when the parent commits */
	int sync;                               /* synchronized mode (the default) */
};

/* A picture an app made in GPU memory (linux-dmabuf): imported once as an OpenGL texture. */
struct dbuf {
	struct srv *srv;
	struct wl_resource *res;                /* the wl_buffer; NULL once the app destroyed it */
	int refs;
	int w, h;
	uint32_t fourcc;
	uint64_t modifier;
	int has_alpha;
	unsigned tex;
	void *image;                            /* EGLImage behind the texture */
};

struct surface {
	struct srv *srv;
	struct wl_resource *res;                /* the wl_surface */
	struct wl_client *client;
	struct wl_list link;                    /* srv->surfaces */

	struct pstate p;                        /* pending state: applied at the next commit */
	struct pstate cache;                    /* a synchronized subsurface: what its last commit changed, until the parent commits */
	int has_cache;
	struct rgn *input;                      /* where the surface takes pointer input; NULL: everywhere */
	struct rgn *opaque;                     /* where the app says its picture is solid (set_opaque_region); NULL: nowhere */

	struct subsurf *sub;                    /* set when this surface is a subsurface */
	struct subsurf self;                    /* this surface's own place in `stack` */
	struct wl_list stack;                   /* subsurf entries, bottom first: the subsurfaces below it, itself, those above it */

	int shm;                                /* the surface shows a shared-memory picture: in `tex` (with a GPU) or in `pix` */
	uint32_t *pix;                          /* our copy of it, 0xAARRGGBB: only without a GPU (the headless tests). With a GPU
	                                           the app's picture goes straight into `tex` at the commit and no copy is kept
	                                           */
	uint8_t *amask;                         /* a shell panel's picture with alpha, with a GPU: one bit per pixel, 1 = not
	                                           see-through (for clicks through its clear parts), rows of (bw+7)/8 bytes */
	struct dbuf *dbuf;                      /* or the last committed picture in GPU memory (then shm is 0) */
	int bw, bh;                             /* its size in buffer pixels */
	unsigned tex;                           /* the same picture in GPU memory (made when it is first drawn), tex_w x tex_h */
	int tex_w, tex_h;
	int dirty_y0, dirty_y1;                 /* rows of `pix` the GPU copy lacks (none when y1 <= y0; only with `pix`) */
	int ring_y, ring_h, ring_off;           /* scrolling on the GPU (scroll.c): buffer rows ring_y .. ring_y + ring_h - 1 lie in
	                                           the texture turned round by ring_off rows (ring_h 0: in order) */
	int scale;                              /* buffer scale */
	struct vport vp;                        /* cropping and scaling that is in force */
	struct wl_resource *viewport;           /* its wp_viewport, if any (viewport.c) */
	int has_alpha;
	struct wl_list frames;                  /* frame callbacks to answer after the next picture */
	uint32_t frames_since;                  /* when the oldest of them was asked for (seat_now; the frame watch, srv.c) */
	int frames_warned;                      /* the frame watch has written about this wait already */

	enum role role;
	struct xdgs *xs;
	struct window *win;
	struct popup *pop;
	struct panel *panel;                    /* a surface of the desktop shell (panel.c) */
	int entered;                            /* wl_surface.enter was sent */
	long pix_bytes;                         /* the size of the shared-memory picture vcomp keeps (`pix`, or `tex` with a GPU),
	                                           as counted against the app's allowance (srv.c) */
	/* X11 (xwayland.c): a surface of Xwayland. Its coordinates are the X server's, which are physical pixels: `units` of them
	   make one logical pixel (the screen scale; 1 for every other surface), and its pictures always have the screen's scale. */
	int units;
	struct xwin *xw;                        /* the X11 window it shows */
	uint64_t x11_serial, x11_serial_pending;   /* xwayland_surface_v1.set_serial (applied at commit) */
	int x11_serial_set;
};

/* Surface coordinates of a surface's client per logical pixel (2 for Xwayland's on a 2x screen, see `units`). */
static inline int surface_units(const struct surface *sf) { return sf->units > 0 ? sf->units : 1; }

static inline int surface_has_picture(const struct surface *sf) { return sf->shm || sf->dbuf; }

/* 1 if the surface's picture is see-through (alpha 0) at buffer pixel bx, by (srv.c). */
int surface_clear_at(const struct surface *sf, long bx, long by);

/* The size the surface has on the screen, in surface units (not pixels): the viewport's size if it has one, else the picture's. */
static inline void surface_logical_size(const struct surface *sf, int *w, int *h)
{
	if (sf->vp.has_dst) { *w = sf->vp.dw; *h = sf->vp.dh; }
	else if (sf->vp.has_src) { *w = (int)sf->vp.sw; *h = (int)sf->vp.sh; }
	else { *w = (int)(((long)sf->bw + sf->scale - 1) / sf->scale); *h = (int)(((long)sf->bh + sf->scale - 1) / sf->scale); }
}

/* xdg_surface: the shared part of windows and popups */
struct xdgs {
	struct srv *srv;
	struct surface *surf;
	struct wl_resource *res;
	struct wl_resource *wm_base;
	struct window *win;
	struct popup *pop;
	int sent_first_configure;
	int acked;                              /* an ack_configure arrived after the first configure */
	uint32_t serials[8];                    /* configure serials not acknowledged yet (newest last) */
	int nserials;
	struct rect geom_pending; int geom_pending_set;
	struct rect geom; int geom_set;         /* window geometry; default: the whole surface */
	struct wl_list link;                    /* srv->xdgss: every xdg_surface there is */
};

struct positioner {
	struct wl_resource *res;
	int w, h;
	struct rect anchor_rect;
	uint32_t anchor, gravity, adjust;
	int off_x, off_y;
};

struct window {
	struct srv *srv;
	struct xdgs *xs;
	struct surface *surf;
	struct wl_resource *res;                /* xdg_toplevel */
	uint32_t close_at;                      /* asked to close: if its app has not answered by then, the app is ended (0: no) */
	struct wl_list link;                    /* srv->windows, topmost first */
	int linked;
	int mapped;
	int x, y;                               /* where the geometry's top-left corner is (logical) */
	char title[256], app_id[128];           /* from the app: untrusted text */
	double scroll_touchpad;                 /* the app's share of two-finger touchpad scrolling (its .app file: scroll = F), 1 = all */
	int dot_x, dot_y;                      /* optional first button centre in logical window coordinates */
	int own_top;                            /* the app draws its own top row with the window buttons (its .app file says
	                                           titlebar = app): no title strip, border or corners from us */
	int maximized, fullscreen;
	int game;                               /* a game's window (Steam marks them): it gets the whole screen instead of being maximised */
	int snap;                               /* enum snap: filling the left or right half */
	int minimized;
	int resizing;                           /* being resized with the pointer (a state in configure) */
	int min_w, min_h, max_w, max_h;
	int cfg_w, cfg_h;                       /* size in the last configure (0: the app chooses) */
	int restore_w, restore_h;               /* content size and top-left corner before maximise, snap or full screen */
	int rx, ry, restore_set;
	struct rect shown;                      /* the frame as last drawn (physical), so a move or resize repaints the old place too */
	int shown_shadow;                       /* it had a shadow there */
	struct wl_resource *deco;               /* zxdg_toplevel_decoration_v1, if the app asked for one */
	int deco_csd;                           /* it asked to draw its own frame (client side); granted only with own_top */
	struct window *parent;
	int has_parent;                         /* xdg_toplevel.set_parent: a dialog of another window (never opened maximised) */
	int place_pending;                      /* opened maximised, now put back: centre it once the app has picked its size */
	uint32_t id;                            /* the number the shell knows it by (never used twice) */
	uint32_t sent_flags; int sent_valid;    /* what the shell was last told about it */
	char sent_title[256], sent_app_id[128];
	struct anim an;                         /* appearing, restoring or changing shape */
	struct rect an_shown;                   /* the frame as last drawn while animating (physical) */
	struct rect icon;                       /* its app's button in the pill or bar (logical, from the shell; w 0: not known) */
	struct xwin *xw;                        /* an X11 app's window (xwayland.c); then `res` is NULL */
	int x11_or;                             /* an X11 menu, tip or drop-down ("override-redirect"): no frame, never the
	                                           active window, not in the shell's list or Alt+Tab, always on top */
	unsigned thumb; int thumb_w, thumb_h;   /* minimised (one of our own apps): a small copy of its picture for the shell's
	                                           previews, while the full one is let go (wm_wake_tick, wm.c) */
	int covered;                            /* other windows hide all of it (srv_covered_tick, srv.c) */
	uint32_t covered_at;                    /* since when (seat_now) */
	int cover_suspended;                    /* hidden COVER_SUSPEND_MS or longer: told so ("suspended" in its configure) */
	uint32_t cover_serial;                  /* the serial of that configure */
	int cover_quiet;                        /* and the app has taken it in: no frame callbacks until a part of it shows */
	uint32_t uncovered_at;                  /* when they started again (seat_now; the frame watch counts from it) */
	uint32_t wake_at;                       /* being brought back after its picture was let go: shown when the app's new
	                                           picture has come, or at this time (0: not) */
};

/* A surface of the desktop shell: a pill, a menu, the level bar or a card (panel.c). */
struct panel {
	struct srv *srv;
	struct wl_resource *res;                /* voidix_panel */
	struct surface *surf;
	struct wl_list link;                    /* srv->shell.panels, bottom first */
	int layer;                              /* 0 bar, 1 menu, 2 toast */
	int x, y;                               /* top-left corner of the surface (logical) */
	int pend_set, pend_x, pend_y, pend_animate;   /* set_position, applied at the next commit */
	int shown;                              /* asked to be on the screen */
	int visible;                            /* drawn: shown, or still fading out */
	int hiding;                             /* the animation is a hide: at its end the panel is gone */
	struct anim an;
	struct rect an_shown;                   /* where it was drawn last while animating (physical) */
	struct { uint32_t id; int x, y, w, h; } win_slot[8];   /* show_window: live window pictures inside the panel (w 0: empty) */
};

struct shell {
	struct wl_global *global;
	struct wl_resource *res;                /* the shell's voidix_shell object, NULL if none runs */
	struct wl_client *client;
	uint32_t next_window_id;
	struct wl_list panels;
	struct panel *grab;                     /* the panel that has the keyboard and is told about clicks elsewhere */
	int super_clean;                        /* the Windows key is down and nothing else was pressed meanwhile */
	int fs_sent;                            /* the last "fullscreen" value the shell was told */
	struct rect reveal;                     /* set_reveal: where the hidden pill or bar comes back (logical; w 0: none) */
	int reveal_in;                          /* the pointer is in it (what the shell was last told) */
};

struct popup {
	struct srv *srv;
	struct xdgs *xs;
	struct surface *surf;
	struct wl_resource *res;                /* xdg_popup */
	struct xdgs *parent;                    /* NULL: none (the app set the parent another way) */
	struct positioner rules;
	int x, y;                               /* geometry's top-left, relative to the parent's geometry top-left */
	int mapped, grab;
	struct wl_list link;                    /* srv->popups, topmost first */
	int linked;
	struct wl_list all;                     /* srv->all_popups: every popup there is, on the screen or not */
};

/* A picture held by the compositor itself (the Snipping app's screenshot): copies for readers are written from it. */
struct blob {
	unsigned char *p;
	size_t n;
	int ref;
};

struct data_source {
	struct srv *srv;
	struct wl_resource *res;                /* NULL for a source of the compositor's own (blob, or `send`) */
	struct blob *blob;                      /* the compositor's own source: what it offers (image/png) */
	/* Or a source the compositor holds for an X11 app (xwayland.c): `send` writes the data in that format to fd (it takes its
	   own copy of fd), `gone` is called when the source stops being the clipboard. */
	void (*send)(struct data_source *src, const char *mime, int fd);
	void (*gone)(struct data_source *src);
	void *ctx;
	struct wl_client *client;
	char *mime[SRV_MAX_MIMES];
	int nmime;
	struct wl_list offers;                  /* data_offer.link */
};

struct data_offer {
	struct data_source *src;                /* NULL once the source is gone */
	struct wl_resource *res;
	struct wl_list link;
};

/* Where the pointer is, in terms of window frames. */
enum zone { Z_NONE, Z_CONTENT, Z_TITLE, Z_BTN_MIN, Z_BTN_MAX, Z_BTN_CLOSE, Z_RESIZE, Z_DIVIDER /* the seam of two snapped windows */ };
struct hit {
	enum zone zone;
	struct window *win;
	struct surface *surf;                   /* Z_CONTENT: the surface under the pointer (a window's or a popup's) */
	double sx, sy;                          /* the point in that surface */
	uint32_t edges;                         /* Z_RESIZE: xdg_toplevel resize edges (top 1, bottom 2, left 4, right 8) */
};

/* Window management: what the pointer and keys are doing to windows right now. */
enum wm_mode { WM_IDLE, WM_PRESS_TITLE, WM_MOVE, WM_RESIZE, WM_PRESS_BTN, WM_DIVIDER };
struct wm {
	enum wm_mode mode;
	struct window *grab;
	double gx, gy;                          /* the pointer when the grab began */
	int ox, oy, ow, oh;                     /* the window's content corner and size then */
	uint32_t edges;
	int want_w, want_h;                     /* the size the resize wants (logical content size) */
	int moved;
	int btn_down;                           /* enum zone, Z_NONE if none */
	int btn_hover;
	struct window *hover_win;
	int snap_cand;                          /* where a dragged window would snap: 0 none, 1 left, 2 right, 3 whole screen */
	int split;                              /* width of the left snapped window (logical px) after its seam was dragged; 0: half */
	int split0;                             /* the left width when a seam drag began */
	uint32_t last_click_ms;
	struct window *last_click_win;
	double last_click_x, last_click_y;
	int cursor;                             /* CUR_*: the shape the pointer has now */
	int alt_active, alt_sel;                /* the Alt+Tab list is shown; the selected entry */
	struct window *alt_list[64];
	int alt_n;
	unsigned consumed[8];                   /* keys we took (their release is ours too) */
	int nconsumed;
	struct text *text;
};

int drop_init(struct srv *s);
void drop_pick(struct srv *s, int release);
void drop_cancel(struct srv *s);

struct seat {
	struct wl_list drop_peers;
	struct drop_peer *drop_from, *drop_hover;
	char drop_app[64], drop_alt[64];
	uint32_t left_serial;
	struct wl_global *global;
	struct wl_list pointers, keyboards, data_devices;   /* the apps' resources */
	double px, py;                          /* pointer, logical */
	struct surface *ptr_focus;
	struct wl_list pinches;                 /* the apps' pinch objects (gesture.c) */
	struct surface *pinch;                  /* where the pinch going on began, NULL: none */
	struct wl_list relatives, holds;        /* the apps' relative pointers, and their locks and confinements (hold.c) */
	struct hold *hold;                      /* the one in force, NULL: none */
	struct { int on; double dx, dy, ux, uy; uint64_t us; } delta;   /* the mouse movement being handled */
	int warped;                             /* a lock ended and the pointer goes on from somewhere else: vcomp moves it */
	int cursor_off;                         /* the app under the pointer asked for no pointer (games draw their own) */
	int buttons_down;
	int suppress_release;                   /* a click that only closed popups: the release is not sent */
	unsigned wm_grab;                       /* the compositor has the pointer: the button that began it (moving, resizing, a title-bar button) */
	unsigned last_button;                   /* the button pressed last (a move or resize an app asks for uses it) */
	double press_x, press_y;                /* where the pointer was then (a move an app asks for after a drag starts there) */
	struct surface *kb_focus;
	uint32_t keys[SRV_MAX_KEYS]; int nkeys; /* keys held down */
	uint32_t mods_depressed, mods_locked;
	int keymap_fd[2];                       /* files holding the keyboard maps, UK (keymap_gb.c) and US (keymap_us.c): a keyboard gets the one that is set */
	uint32_t keymap_size[2];
	struct data_source *selection;
};

/* One xdg_wm_base binding (one per app, mostly): is the app still answering? A ping goes out when the user does something
   with the app; an app that has not answered within a while is marked "not responding", and an app that does not answer
   within 5 s of being asked to close a window is ended (see window_close). */
struct wmbase {
	struct wl_list link;
	struct srv *srv;
	struct wl_resource *res;
	uint32_t serial;                        /* the ping that is out */
	int pinging;
	uint32_t sent_ms;                       /* when it went out */
	uint32_t next_ms;                       /* when the next one may go */
	int stuck;                              /* did not answer in time: the title bars say so */
};

/* The screen-picture protocol for the Snipping app (capture.c) and the flash that shows a picture was taken. */
#define CAP_FROZEN_MS 10000                 /* how long the picture taken by the key combination waits for the app */
#define CAP_MAX_LAUNCH 4
#define REC_MAX_BUF 8
struct rec_buf {
	void *h;                                /* the GPU side's handle (srv_recorder.import) */
	int state;                              /* REC_FREE, REC_DRAWING (the GPU draws it), REC_APP (the app has it) */
	int fence;                              /* while drawing: becomes readable when the GPU is done (-1: none) */
	struct wl_event_source *src;
	uint64_t t_us;                          /* when the picture in it was taken */
};
enum { REC_FREE, REC_DRAWING, REC_APP };
struct recording {
	struct wl_resource *res;
	struct srv *s;
	int w, h, refresh_mhz;
	int pointer;                            /* the pointer is drawn into the pictures */
	int nbuf;
	int dirty;                              /* the screen changed since the last picture */
	int stopped;
	uint64_t last_us;                       /* when the last picture was taken (0: none yet) */
	unsigned long frames;
	struct rec_buf b[REC_MAX_BUF];
};
struct capture {
	struct wl_global *global;
	struct srv_recorder rec_ops;            /* the GPU side of recordings (main.c); rec_set 0: none */
	void *rec_ctx;
	int rec_set;
	struct recording *rec;                  /* the recording going on, NULL if none */
	struct wl_resource *res;                /* the Snipping app's voidix_capture object, NULL if none */
	struct wl_client *client;
	int (*allow)(struct wl_client *c);      /* who may bind it (NULL: the Snipping app, run by root) */
	srv_grab_fn grab;                       /* takes the pictures (main.c); NULL: no pictures */
	void *grab_ctx;
	char launch_path[108];                  /* vinit's socket; empty: do not start the app */
	uint32_t pending_until;                 /* the key started the app: until then its bind says "area" */
	int pending;
	uint32_t launched_at;
	int launched;
	int frozen_fd;                          /* the picture taken when the key was pressed, -1 if none */
	unsigned fw, fh;
	uint32_t frozen_until;
	struct launch_job *jobs[CAP_MAX_LAUNCH];
};
struct flash {
	int active;
	struct rect r;                          /* physical */
	struct anim an;
	struct rect shown;
};

/* Drawing a window scaled down into a panel (the pill's previews, panel.c): while `on`, srv_render_surface maps every
   physical point p to t + (p - o) * f and cuts to `clip` with round corners `rad`; surface_visible counts minimised
   windows as shown. */
struct xform { int on; float f; int ox, oy, tx, ty, rad; struct rect clip; };

struct srv {
	struct srv_output out;
	struct srv_hooks hooks;
	struct wl_display *display;
	struct wl_event_loop *loop;
	int in_wl;                              /* inside libwayland (dispatching, ending a client, flushing): srv_flush only notes it */
	int flush_later;                        /* and the outer call flushes when it returns */
	char socket[64];
	struct wl_list outputs;                 /* wl_output resources */
	struct wl_list surfaces;                /* struct surface */
	struct wl_list windows;                 /* topmost first */
	struct wl_list popups;                  /* topmost first */
	struct wl_list wmbases;                 /* struct wmbase */
	struct wl_list xdgss;                   /* struct xdgs: every xdg_surface (so nothing keeps pointing at one that is gone) */
	struct wl_list all_popups;              /* struct popup.all: every popup */
	uint32_t ping_every_ms, ping_stuck_ms;  /* how often apps are pinged, and how long without an answer is "not responding" */
	uint32_t ping_serial;
	int shell_uid;                          /* only this user may bind the shell protocol (-1: anyone) */
	struct window *active;                  /* the window that has the keyboard focus */
	int screen_away;                        /* the lock screen or the rescue terminal has the screen */
	struct seat seat;
	struct wm wm;
	struct rect work;                       /* where maximised windows go (logical); the whole screen until the pill exists */
	struct look look;                       /* the look file (look.h): buttons, corners, animations; srv_set_look */
	int cascade;
	struct gpu *gpu;                        /* what everything is drawn with */
	struct wl_global *subcomp_global, *dmabuf_global;
	struct gpu_dmabuf_fmt *dfmt;            /* the pictures-in-GPU-memory formats (and layouts) apps may use */
	int ndfmt;
	int ncallbacks;
	int anim_ms;                            /* length of every animation; 0: all changes are instant */
	int anim_fixed;                         /* anim_ms was set by --anim-ms (or a test): the look's speed does not change it */
	uint32_t anim_now;                      /* the time the picture being drawn belongs to */
	struct shell shell;
	struct xform xf;
	struct ghost ghosts[ANIM_GHOSTS];
	struct capture cap;
	struct flash flash;
	struct wl_list blob_jobs;               /* clipboard writes going on (seat.c) */
	struct xwl *xwl;                        /* X11 apps through Xwayland (xwayland.c); NULL: off */
};

/* srv.c */
uint32_t srv_next_serial(struct srv *s);
struct rect surface_phys_rect(const struct srv *s, const struct surface *sf);
void srv_damage_phys(struct srv *s, struct rect r);
struct rect shadow_rect(const struct srv *s, struct rect r);      /* r (physical) with the shadow round it */
void srv_damage_surface_all(struct srv *s, const struct surface *sf);
void surface_origin(const struct srv *s, const struct surface *sf, int *ox, int *oy);
int surface_visible(const struct surface *sf);
void surface_send_enter(struct srv *s, struct surface *sf);
void srv_changed(struct srv *s);

/* sub.c: subsurfaces, regions */
int sub_init(struct srv *s);
void sub_surface_init(struct surface *sf);
void sub_surface_gone(struct surface *sf);
int sub_effectively_sync(const struct surface *sf);
void sub_after_commit(struct surface *sf);                                            /* a surface committed: positions and the cached state of its subsurfaces */
void sub_render(struct srv *s, struct surface *root, struct rect only, int corner, float alpha);   /* the surface and its subsurfaces, bottom first */
struct surface *sub_pick(struct srv *s, struct surface *root, double lx, double ly, double *sx, double *sy);   /* topmost surface of the tree at a logical point */
struct rgn *region_of(struct wl_resource *res);                                       /* the rectangles of a wl_region (NULL if it is not one) */

/* dmabuf.c: linux-dmabuf */
int dmabuf_init(struct srv *s);
int viewport_init(struct srv *s);
/* capture.c, seat.c, anim.c: screen pictures for the Snipping app */
int capture_init(struct srv *s);
int scroll_init(struct srv *s);                                                       /* scroll.c */
int gesture_init(struct srv *s);                                                      /* gesture.c */
/* hold.c: games that take the mouse */
int hold_init(struct srv *s);
void hold_check(struct srv *s);                                                       /* the focus changed: who holds the pointer now? */
int hold_locked(const struct srv *s);
int hold_send_delta(struct srv *s, struct surface *sf);
void hold_commit(struct surface *sf);
void hold_surface_gone(struct srv *s, struct surface *sf);
int surface_tex_row(const struct surface *s, int y);
int surface_tex_runs(const struct surface *s, int y0, int y1, int out[][3]);
void capture_finish(struct srv *s);
void capture_hotkey(struct srv *s);                                                     /* Windows + Shift + S */
void capture_tick(struct srv *s, uint32_t now);
long capture_next_ms(const struct srv *s, uint32_t now);                                /* -1: nothing to wait for */
int seat_set_png(struct srv *s, const unsigned char *png, size_t n);                    /* the compositor's own clipboard content */
void seat_set_source(struct srv *s, struct data_source *src);                           /* a source of the compositor's (X11 apps) becomes the clipboard; NULL empties it */
void seat_write_data(struct srv *s, const unsigned char *p, size_t n, int fd);          /* write bytes to a reader's pipe without waiting */
void xwl_selection_changed(struct srv *s);                                              /* xwayland.c: the clipboard has a new owner */
void flash_start(struct srv *s, struct rect logical);
void flash_tick(struct srv *s, uint32_t now);
void flash_render(struct srv *s);
int apps_client_id(struct wl_client *wc, char *out, size_t n);                          /* apps.c: the app a client belongs to ("" if none) */
void apps_keep_awake(struct wl_client *wc);                                             /* thaw it for a few seconds */
void apps_closing_id(const char *id);                                                   /* the same as apps_closing, for an X11 app */
int apps_process_id(int pid, char *out, size_t n);                                      /* the app a process belongs to (0 and the id, or -1) */
void apps_end_id(const char *id);                                                       /* end every process of the app (cgroup.kill) */
uint32_t seat_now(void);
void apps_tick(struct srv *s);                                                          /* apps.c: freezing and ending apps */
int apps_client_frozen(struct wl_client *c);
uint32_t apps_client_thawed_at(struct wl_client *c);  /* 0 if never frozen */
int srv_launch_app(struct srv *s, const char *id);   /* "launch ID" on vinit's socket (capture.c) */   /* the app id of a connection, or "" */
long apps_next_ms(void);                                                                /* -1: no timer needed */
void dbg_init(struct srv *s);                                                           /* dbg.c: /run/vcomp-debug.log */
void dbg_tick(void);
long dbg_next_ms(void);                 /* -1: nothing to watch */
void dbg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int log_allowed(void);                  /* a log line an app can cause at will: at most 10 a minute get through */
int dbg_on(void);                       /* the debug log is switched on (/etc/voidix/vcomp-debug, or srv_set_debug) */
/* viewport.c: wp_viewporter */
void viewport_surface_gone(struct surface *sf);                                        /* the surface is destroyed: its viewport goes dead */
struct dbuf *dbuf_of(struct wl_resource *buffer);                                      /* NULL if the wl_buffer is not a dmabuf one */
void dbuf_ref(struct dbuf *d);
void dbuf_unref(struct dbuf *d);

/* srv.c: committing */
void surface_cache_commit(struct surface *s);                                          /* a synchronized subsurface's commit: keep it for later */
void surface_apply_cache(struct surface *s);                                           /* the cached state of a synchronized subsurface goes live */
unsigned surface_texture(struct srv *s, struct surface *sf);
void surface_let_go_texture(struct surface *sf);             /* the GPU's copy freed (taken whole again at the next commit) */
void srv_client_set_ours(struct wl_client *c);               /* one of our own apps (it uses voidix_scroll_v1: vwin.c) */
int srv_client_ours(struct wl_client *c);
void srv_covered_tick(struct srv *s);   /* which windows other windows hide (srv.c; once a round, from srv_tick) */
long srv_covered_next_ms(struct srv *s, uint32_t now);
int surface_covered(const struct surface *sf);
void surface_release_picture(struct surface *sf);
void surface_drop_cache(struct surface *s);                                            /* forget what a synchronized subsurface kept */
struct surface *surface_root(struct surface *sf);                                      /* the window's (or popup's, panel's) own surface above a subsurface */

/* Drawing on the GPU (srv.c). */
void srv_render_window_plain(struct srv *s, struct window *w);   /* frame and picture, no animation */
/* A surface's picture, only inside `only` (physical pixels): a window's picture is cut to its geometry. `corner` (physical
   pixels, 0: none) rounds the bottom corners of `only`. `alpha` (0 to 1) fades it. */
void srv_render_surface(struct srv *s, struct surface *sf, struct rect only, int corner, float alpha);

/* panel.c: the desktop shell (voidix_shell, voidix_panel) */
int panel_init(struct srv *s);
void panel_finish(struct srv *s);
void panel_window_changed(struct srv *s, struct surface *sf);   /* a surface committed: redraw the previews that show its window */
void panel_render(struct srv *s);                                                     /* all visible panels, bottom first */
void panel_thumb_make(struct srv *s, struct window *w);       /* w->thumb: the window's picture at the size of a preview card */
int panel_hit(struct srv *s, double lx, double ly, struct hit *h);                    /* 1: a panel's visible pixel is under the point */
void panel_damage(struct panel *p, struct rect r);          /* repaint r (physical) and the panel's shadow round it */
void panel_postcommit(struct surface *sf);                                            /* a panel surface was committed: apply set_position */
void panel_surface_gone(struct surface *sf);
void panel_animate(struct srv *s, uint32_t now);
int panel_animating(const struct srv *s);
int panel_click_outside(struct srv *s, const struct surface *target);                 /* 1: a grabbed panel was told, the click ends here */
void panel_dismiss(struct srv *s);                                                    /* tell the grabbed panel (focus moved elsewhere) */
void shell_sync(struct srv *s);                                                       /* tell the shell about changed windows and full screen */
void shell_window_gone(struct srv *s, struct window *w);
void shell_super_key(struct srv *s);
void wm_work_changed(struct srv *s);                                                  /* the free area changed: move maximised and snapped windows */

/* anim.c */
int anim_eval(const struct anim *a, uint32_t now, int *alpha, int *dx, int *dy);    /* 1: finished */
void anim_init(struct srv *s);
void anim_finish(struct srv *s);
void anim_window_in(struct window *w);       /* it has just appeared or come back: fade in and rise */
void anim_window_out(struct window *w);      /* call BEFORE it disappears (closed): fade out and sink */
void shell_pointer_at(struct srv *s, double lx, double ly);   /* the pointer moved: "reveal" for the hidden pill or bar */
void anim_window_minimise(struct window *w); /* call BEFORE it is minimised: into its app's button (Flow, Scale), or fade */
void anim_window_restore(struct window *w);  /* it has just come back from minimised: out of its app's button, or fade in */
void anim_window_change(struct window *w);   /* call BEFORE its shape changes (maximise, snap, restore, full screen) */
/* A window that is animating, drawn as one picture off-screen and then faded and moved as a whole. */
void anim_render_window(struct srv *s, struct window *w);
void anim_render_ghosts(struct srv *s);

/* wm.c: window frames and window management */
void wm_init(struct srv *s, const char *font_dir);
void wm_finish(struct srv *s);
int window_radius(const struct window *w);                  /* logical corner radius in its state (look); 0: square */
struct rect window_frame_rect(const struct window *w);      /* logical: the whole window (no frame since 2026-12-15: its content) */
struct rect window_content_rect(const struct window *w);    /* logical: the app's window geometry */
struct rect window_frame_phys(const struct srv *s, const struct window *w);
void srv_damage_window(struct srv *s, struct window *w);    /* repaint the frame where it was and where it is now */
int window_corner_phys(const struct srv *s, const struct window *w);   /* radius (physical px) of the picture's four corners; 0: square */
void wm_commit(struct window *w);                           /* the app committed a picture: keep the frame in step */
void window_dismiss_popups(struct window *w);
void window_place_new(struct window *w);                    /* first position (when it appears) */
void window_open_maximised(struct window *w);               /* before the first configure: maximised (Settings' openmax) */
void window_layout(struct window *w, int send_configure);   /* position and size for its state (maximised, snapped, ...) */
void window_set_maximized(struct window *w, int on);
void window_set_fullscreen(struct window *w, int on);
void window_game_check(struct window *w);   /* a game's window as big as the free area: the whole screen */
void window_snap(struct window *w, int side);
void window_restore(struct window *w);                      /* back from maximised, snapped or full screen */
void window_minimize(struct window *w);
void window_activate(struct window *w);                     /* un-minimise, raise, give the keyboard */
void window_thumb_free(struct window *w);
void wm_wake_tick(struct srv *s, uint32_t now);              /* minimised windows' pictures let go, and brought back */
long wm_wake_next_ms(struct srv *s, uint32_t now);           /* when wm_wake_tick must run again (-1: never) */
void window_close(struct window *w);
void window_title_changed(struct window *w);
void window_focus_changed(struct window *w);
void wm_after_ack(struct window *w);
void wm_window_mapped(struct window *w);
void wm_window_gone(struct srv *s, struct window *w);
struct hit wm_hit(struct srv *s, double lx, double ly);
int wm_pointer_motion(struct srv *s, double lx, double ly);          /* 1: the compositor has the pointer */
int wm_pointer_press(struct srv *s, const struct hit *h, unsigned code);   /* 1: taken */
void wm_pointer_release(struct srv *s);
void wm_hover(struct srv *s, const struct hit *h);
void wm_start_move(struct srv *s, struct window *w);
void wm_start_resize(struct srv *s, struct window *w, uint32_t edges);
int wm_key(struct srv *s, unsigned code, int pressed);
void wm_render_window(struct srv *s, struct window *w);    /* the body behind the picture */
float window_shadow(const struct window *w);                /* how deep its shadow is: 0 for one that does not stand free */
/* The shadow of a window that is drawn at f (physical) with opacity alpha; drawn before the window itself. */
void wm_render_shadow(struct srv *s, const struct window *w, struct rect f, float alpha);
void wm_render_dots(struct srv *s, struct window *w);
int wm_super_drag(struct srv *s, struct hit *h);            /* Windows key held over a window: the press moves it */      /* the window buttons over its top-left corner, after the picture */
void wm_render_overlays(struct srv *s);

/* xwayland.c: X11 apps. Xwayland is started by vinit on the first X11 connection and recognised here by
   the user it runs as; vcomp is its window manager. */
int xwl_init(struct srv *s);
void xwl_finish(struct srv *s);
int xwl_is_client(const struct srv *s, const struct wl_client *c);   /* the connection is Xwayland's */
void xwl_surface_new(struct surface *sf);                    /* a surface was made: Xwayland's get their units */
void xwl_surface_postcommit(struct surface *sf);             /* a surface was committed: its X11 window may be known now */
void xwl_surface_gone(struct surface *sf);
void xwl_map(struct window *w);                              /* an X11 window's surface has its first picture */
void xwl_configure(struct window *w, int width, int height); /* size (logical, 0: keep) and place, like an xdg configure */
void xwl_close(struct window *w);                            /* ask the X11 app to close the window */
void xwl_end_app(struct window *w);                          /* end the app that did not answer */
void xwl_focus(struct srv *s, struct window *w);             /* the active window changed (any window, or NULL) */
void xwl_window_changed(struct window *w);                   /* moved, resized, minimised or raised: tell the X server */
void xwl_restack(struct srv *s);                             /* keep X11 menus above everything after a raise */
void app_file_settings(const char *id, int *own_top, double *scroll, int *dot_x, int *dot_y);   /* xdg.c: what its ID.app says about windows */
int xwl_app_id(const struct window *w, char *out, size_t n);  /* the app an X11 window belongs to (0 and the id, or -1) */
int xwl_ping_unanswered(const struct window *w);             /* asked to close: did the app fail to answer the X11 ping? */

/* xdg.c */
int xdg_init(struct srv *s);
void xdg_ping_tick(struct srv *s, uint32_t now);
void window_end_app(struct window *w);                      /* wm.c: end the app of a window that did not close */
void xdg_ping_client(struct srv *s, struct wl_client *c, int force);   /* the user did something with this app: is it answering? */
long xdg_next_ms(struct srv *s, uint32_t now);              /* when xdg_ping_tick must run again (-1: never) */
void apps_closing(struct wl_client *c);                     /* apps.c: one of its windows is being closed: keep it awake */            /* send pings, mark apps that do not answer */
int window_unresponsive(const struct window *w);
int xdg_precommit(struct surface *sf);                  /* 1: the commit was refused (error sent) */
void xdg_postcommit(struct surface *sf, int has_content);
void xdg_surface_gone(struct surface *sf);
struct rect xdgs_geometry(const struct xdgs *xs);
void window_raise(struct window *w);
void window_configure(struct window *w, int width, int height);
void window_send_close(struct window *w);
void window_unmap(struct window *w);
void window_map_toplevel(struct window *w);
void popup_dismiss_grabs(struct srv *s);
int popup_grab_active(const struct srv *s);
struct window *surface_window(const struct surface *sf);   /* the window a surface belongs to (popups: their parent's) */
void popup_global_origin(const struct popup *p, int *gx, int *gy);

/* seat.c */
int seat_init(struct srv *s);
void seat_finish(struct srv *s);
void seat_surface_gone(struct srv *s, struct surface *sf);
void seat_repick(struct srv *s, uint32_t time_ms);
void seat_pointer_leave(struct srv *s);                    /* nothing is under the pointer (the compositor has it) */
void seat_set_kb_focus(struct srv *s, struct surface *sf);
void seat_focus_window(struct srv *s, struct window *w);
struct surface *seat_pick(struct srv *s, double lx, double ly, double *sx, double *sy);
uint32_t seat_now(void);

/* End a client from vcomp's side (an app that did not close, Xwayland without its window manager), as srv_flush needs it. */
void srv_client_destroy(struct srv *s, struct wl_client *c);

#endif
