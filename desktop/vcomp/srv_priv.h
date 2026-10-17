/* Private definitions shared by srv.c (core, surfaces, drawing), xdg.c
   (windows and popups) and seat.c (pointer, keyboard, clipboard). */
#ifndef VCOMP_SRV_PRIV_H
#define VCOMP_SRV_PRIV_H
#include "srv.h"
#include <wayland-server-core.h>
#include <wayland-server-protocol.h>
#include "xdg-shell-server-protocol.h"

#define SRV_MAX_DMG 16                      /* damage rectangles kept per commit; more: whole surface */
#define SRV_MAX_SIZE 16384                  /* largest buffer side */
#define SRV_MAX_PIXELS (32L * 1024 * 1024)  /* largest buffer (about 128 MB of pixels) */
#define SRV_MAX_MIMES 64                    /* clipboard formats one source may offer */
#define SRV_MAX_KEYS 32                     /* keys held down that are tracked */

enum role { ROLE_NONE, ROLE_TOPLEVEL, ROLE_POPUP };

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
	int min_w, min_h, max_w, max_h;
	int cfg_w, cfg_h;                       /* size in the last configure (0: the app chooses) */
	int restore_w, restore_h;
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

struct seat {
	struct wl_global *global;
	struct wl_list pointers, keyboards, data_devices;   /* the apps' resources */
	double px, py;                          /* pointer, logical */
	struct surface *ptr_focus;
	int buttons_down;
	int suppress_release;                   /* a click that only closed popups: the release is not sent */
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

/* xdg.c */
int xdg_init(struct srv *s);
int xdg_precommit(struct surface *sf);                  /* 1: the commit was refused (error sent) */
void xdg_postcommit(struct surface *sf, int has_content);
void xdg_surface_gone(struct surface *sf);
struct rect xdgs_geometry(const struct xdgs *xs);
void window_raise(struct window *w);
void window_configure(struct window *w, int width, int height);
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
void seat_set_kb_focus(struct srv *s, struct surface *sf);
void seat_focus_window(struct srv *s, struct window *w);
struct surface *seat_pick(struct srv *s, double lx, double ly, double *sx, double *sy);
uint32_t seat_now(void);

#endif
