/* Private definitions shared by srv.c (core, surfaces, drawing), xdg.c
   (windows and popups) and seat.c (pointer, keyboard, clipboard). */
#ifndef VCOMP_SRV_PRIV_H
#define VCOMP_SRV_PRIV_H
#include "srv.h"
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include "xdg-shell-server-protocol.h"
#include "xdg-decoration-server-protocol.h"
#include "text.h"

#define SRV_MAX_DMG 16                      /* damage rectangles kept per commit; more: whole surface */
#define SRV_MAX_SIZE 16384                  /* largest buffer side */
#define SRV_MAX_PIXELS (32L * 1024 * 1024)  /* largest buffer (about 128 MB of pixels) */
#define SRV_MAX_MIMES 64                    /* clipboard formats one source may offer */
#define SRV_MAX_KEYS 32                     /* keys held down that are tracked */

enum role { ROLE_NONE, ROLE_TOPLEVEL, ROLE_POPUP };

/* Window frames (step 5), in logical pixels; the colours are the mock-up's. */
#define FR_TITLE_H 32                       /* title bar height */
#define FR_BORDER 1                         /* border of a floating or snapped window */
#define FR_RADIUS 10                        /* corner radius of a floating window */
#define FR_BTN_W 40                         /* width of each title-bar button */
#define FR_RESIZE_MARGIN 6                  /* grab area for resizing, outside the border */
#define FR_RESIZE_CORNER 14                 /* how far along an edge a corner grab reaches */
#define FR_MIN_W 200                        /* smallest window content when the app asks for nothing */
#define FR_MIN_H 120
#define COL_BORDER 0x323642
#define COL_TITLE_FOCUS 0x151e30
#define COL_TITLE_IDLE 0x12161f
#define COL_TEXT 0xe8eaf0
#define COL_TEXT_IDLE 0x8c93a3
#define COL_SELECT 0x1f3a5f
#define COL_ACCENT 0x4a7ac4
#define COL_PANEL 0x12141a
#define COL_TILE 0x22252d
#define COL_BODY 0x1c1e24                    /* behind an app's picture, where it does not cover the window */

enum snap { SNAP_NONE, SNAP_LEFT, SNAP_RIGHT };

struct frame_cb { struct wl_resource *res; struct wl_list link; };

struct surface {
	struct srv *srv;
	struct wl_resource *res;                /* the wl_surface */
	struct wl_client *client;
	struct wl_list link;                    /* srv->surfaces */

	struct {                                /* pending state: applied at the next commit */
		int has_buffer;                     /* attach was called */
		struct wl_resource *buffer;         /* NULL: detach */
		struct wl_listener buffer_destroy;
		int listening;
		int scale;
		struct { struct rect r; int in_buffer; } dmg[SRV_MAX_DMG];   /* damage, in surface or buffer pixels */
		int ndmg, dmg_full;
		struct wl_list frames;
	} p;

	uint32_t *pix;                          /* our copy of the last committed picture, 0xAARRGGBB */
	int bw, bh;                             /* its size in buffer pixels */
	int scale;                              /* buffer scale */
	int has_alpha;
	struct wl_list frames;                  /* frame callbacks to answer after the next picture */

	enum role role;
	struct xdgs *xs;
	struct window *win;
	struct popup *pop;
	int entered;                            /* wl_surface.enter was sent */
};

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
	struct wl_list link;                    /* srv->windows, topmost first */
	int linked;
	int mapped;
	int x, y;                               /* where the geometry's top-left corner is (logical) */
	char title[256], app_id[128];           /* from the app: untrusted text */
	int maximized, fullscreen;
	int snap;                               /* enum snap: filling the left or right half */
	int minimized;
	int resizing;                           /* being resized with the pointer (a state in configure) */
	int min_w, min_h, max_w, max_h;
	int cfg_w, cfg_h;                       /* size in the last configure (0: the app chooses) */
	int restore_w, restore_h;               /* content size and top-left corner before maximise, snap or full screen */
	int rx, ry, restore_set;
	struct rect shown;                      /* the frame as last drawn (physical), so a move or resize repaints the old place too */
	struct wl_resource *deco;               /* zxdg_toplevel_decoration_v1, if the app asked for one */
	struct window *parent;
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
};

struct data_source {
	struct srv *srv;
	struct wl_resource *res;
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
enum zone { Z_NONE, Z_CONTENT, Z_TITLE, Z_BTN_MIN, Z_BTN_MAX, Z_BTN_CLOSE, Z_RESIZE };
struct hit {
	enum zone zone;
	struct window *win;
	struct surface *surf;                   /* Z_CONTENT: the surface under the pointer (a window's or a popup's) */
	double sx, sy;                          /* the point in that surface */
	uint32_t edges;                         /* Z_RESIZE: xdg_toplevel resize edges (top 1, bottom 2, left 4, right 8) */
};

/* Window management: what the pointer and keys are doing to windows right now. */
enum wm_mode { WM_IDLE, WM_PRESS_TITLE, WM_MOVE, WM_RESIZE, WM_PRESS_BTN };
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

struct seat {
	struct wl_global *global;
	struct wl_list pointers, keyboards, data_devices;   /* the apps' resources */
	double px, py;                          /* pointer, logical */
	struct surface *ptr_focus;
	int buttons_down;
	int suppress_release;                   /* a click that only closed popups: the release is not sent */
	unsigned wm_grab;                       /* the compositor has the pointer: the button that began it (moving, resizing, a title-bar button) */
	unsigned last_button;                   /* the button pressed last (a move or resize an app asks for uses it) */
	struct surface *kb_focus;
	uint32_t keys[SRV_MAX_KEYS]; int nkeys; /* keys held down */
	uint32_t mods_depressed, mods_locked;
	int keymap_fd;                          /* a one-byte file: we send "no keymap" (raw key codes) */
	struct data_source *selection;
};

struct srv {
	struct srv_output out;
	struct srv_hooks hooks;
	struct wl_display *display;
	struct wl_event_loop *loop;
	char socket[64];
	struct wl_list outputs;                 /* wl_output resources */
	struct wl_list surfaces;                /* struct surface */
	struct wl_list windows;                 /* topmost first */
	struct wl_list popups;                  /* topmost first */
	struct window *active;                  /* the window that has the keyboard focus */
	struct seat seat;
	struct wm wm;
	struct rect work;                       /* where maximised windows go (logical); the whole screen until the pill exists */
	int cascade;
	int *xmap; size_t xmap_cap;
	int ncallbacks;
};

/* srv.c */
uint32_t srv_next_serial(struct srv *s);
struct rect surface_phys_rect(const struct srv *s, const struct surface *sf);
void srv_damage_phys(struct srv *s, struct rect r);
void srv_damage_surface_all(struct srv *s, const struct surface *sf);
void surface_origin(const struct srv *s, const struct surface *sf, int *ox, int *oy);
int surface_visible(const struct surface *sf);
void surface_send_enter(struct srv *s, struct surface *sf);
void srv_changed(struct srv *s);

/* wm.c: window frames and window management */
void wm_init(struct srv *s, const char *font_dir);
void wm_finish(struct srv *s);
void window_metrics(const struct window *w, int *border, int *title, int *radius);
struct rect window_frame_rect(const struct window *w);      /* logical: the whole window with title bar and border */
struct rect window_content_rect(const struct window *w);    /* logical: the app's window geometry */
struct rect window_frame_phys(const struct srv *s, const struct window *w);
void srv_damage_window(struct srv *s, struct window *w);    /* repaint the frame where it was and where it is now */
int window_corner_phys(const struct srv *s, const struct window *w);   /* radius (physical px) of the picture's bottom corners; 0: square */
void wm_commit(struct window *w);                           /* the app committed a picture: keep the frame in step */
void window_dismiss_popups(struct window *w);
void window_place_new(struct window *w);                    /* first position (when it appears) */
void window_layout(struct window *w, int send_configure);   /* position and size for its state (maximised, snapped, ...) */
void window_set_maximized(struct window *w, int on);
void window_set_fullscreen(struct window *w, int on);
void window_snap(struct window *w, int side);
void window_restore(struct window *w);                      /* back from maximised, snapped or full screen */
void window_minimize(struct window *w);
void window_activate(struct window *w);                     /* un-minimise, raise, give the keyboard */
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
void wm_paint_window(struct srv *s, struct canvas *cv, const struct window *w, struct rect r);
void wm_paint_overlays(struct srv *s, struct canvas *cv, struct rect r);

/* xdg.c */
int xdg_init(struct srv *s);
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

#endif
