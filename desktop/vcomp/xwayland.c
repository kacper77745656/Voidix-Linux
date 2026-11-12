/* xwayland.c: X11 apps (maintainer, 2026-11-12: XWayland started on demand, one shared X server, only for apps whose .app file
   says "x11 = yes", X11 apps drawn sharp at the screen's real resolution).

   How it fits together:
     - vinit listens on /run/xwayland/X0 and starts Xwayland (service "xwayland", its own user, no capabilities) when the
       first X11 app connects; Xwayland ends by itself 10 s after the last X11 app has gone (-terminate 10). vcomp never
       starts or ends it and keeps no capabilities for it.
     - Xwayland connects to vcomp like any app. It is recognised by the user it runs as (vxwayland; the kernel reports the
       user of a connection, which cannot be faked). Only that connection sees and may use xwayland_shell_v1, the protocol
       that says which Wayland surface shows which X11 window.
     - vcomp is the X window manager: it connects to the X server (on a short-lived thread, because the connection waits
       for Xwayland to finish starting), takes SubstructureRedirect on the root window, and marks its own connection with
       XFixes as one that does not keep the server alive.
     - Every X11 window that is shown becomes one of vcomp's windows (struct window with `xw` set and no xdg_toplevel): title
       bar, moving, resizing, maximise, full screen, minimise, Alt+Tab and the shell's pill work as for Wayland apps. Menus,
       tips and drop-downs (override-redirect windows) are shown where the app put them, without a frame, always on top.
     - Sharp: the X server sees the screen at its real size in pixels (vcomp offers no xdg-output, so Xwayland takes the
       mode). X coordinates are physical pixels: a logical pixel of vcomp is `scale` X pixels (surface_units), Xwayland's
       pictures are taken at the screen's scale, and pointer positions sent to Xwayland are multiplied by it.
     - Which app an X11 window belongs to (pills, freezing, ending): the process of the X client that made the window, as
       the X server reports it (X-Resource extension), then its user or control group as for any app (apps.c).
   Not here yet (later steps): the clipboard between X11 and Wayland apps, drag and drop, X11 apps changing the pointer's
   shape. For tests: VCOMP_XWAYLAND_UID (the user Xwayland runs as) and VCOMP_XWAYLAND_DISPLAY (its socket). */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "xwayland-shell-v1-server-protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <xcb/xcb.h>
#include <xcb/composite.h>
#include <xcb/res.h>
#include <xcb/xfixes.h>

#define XWL_USER "vxwayland"
#define XWL_DISPLAY "/run/xwayland/X0"

enum {
	A_WM_PROTOCOLS, A_WM_DELETE_WINDOW, A_WM_TAKE_FOCUS, A_WM_STATE, A_WM_CHANGE_STATE, A_WL_SURFACE_SERIAL, A_WM_S0,
	A_UTF8_STRING, A_NET_WM_NAME, A_NET_SUPPORTED, A_NET_SUPPORTING_WM_CHECK, A_NET_ACTIVE_WINDOW, A_NET_WM_STATE,
	A_NET_WM_STATE_FULLSCREEN, A_NET_WM_STATE_MAXIMIZED_VERT, A_NET_WM_STATE_MAXIMIZED_HORZ, A_NET_WM_STATE_HIDDEN,
	A_NET_WM_STATE_FOCUSED, A_NET_WM_WINDOW_TYPE, A_NET_WM_WINDOW_TYPE_NORMAL, A_NET_WM_WINDOW_TYPE_DIALOG,
	A_NET_WM_WINDOW_TYPE_UTILITY, A_NET_WM_WINDOW_TYPE_SPLASH, A_NET_WM_WINDOW_TYPE_MENU, A_NET_WM_WINDOW_TYPE_DROPDOWN_MENU,
	A_NET_WM_WINDOW_TYPE_POPUP_MENU, A_NET_WM_WINDOW_TYPE_TOOLTIP, A_NET_WM_WINDOW_TYPE_NOTIFICATION, A_NET_WM_WINDOW_TYPE_COMBO,
	A_NET_WM_WINDOW_TYPE_DND, A_NET_WM_MOVERESIZE, A_MOTIF_WM_HINTS, A_NET_WM_PING, A_NET_WM_CM_S0, A_COUNT
};
static const char *const atom_names[A_COUNT] = {
	"WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_TAKE_FOCUS", "WM_STATE", "WM_CHANGE_STATE", "WL_SURFACE_SERIAL", "WM_S0",
	"UTF8_STRING", "_NET_WM_NAME", "_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK", "_NET_ACTIVE_WINDOW", "_NET_WM_STATE",
	"_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_HIDDEN",
	"_NET_WM_STATE_FOCUSED", "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_NORMAL", "_NET_WM_WINDOW_TYPE_DIALOG",
	"_NET_WM_WINDOW_TYPE_UTILITY", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_MENU", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU",
	"_NET_WM_WINDOW_TYPE_POPUP_MENU", "_NET_WM_WINDOW_TYPE_TOOLTIP", "_NET_WM_WINDOW_TYPE_NOTIFICATION", "_NET_WM_WINDOW_TYPE_COMBO",
	"_NET_WM_WINDOW_TYPE_DND", "_NET_WM_MOVERESIZE", "_MOTIF_WM_HINTS", "_NET_WM_PING", "_NET_WM_CM_S0",
};

#define MAX_XWINS 4096                 /* X windows tracked at once (an app with more is its own problem: the rest go unmanaged) */

/* One X11 window the X server told us about (every top-level window, shown or not). */
struct xwin {
	struct wl_list link;
	struct xwl *x;
	xcb_window_t id;
	int x0, y0, w, h;                  /* X geometry, physical pixels */
	int override_redirect;             /* a menu, tip or drop-down: placed by the app, never managed */
	int x_mapped;                      /* mapped on the X side */
	int managed;                       /* a normal window we mapped after its MapRequest */
	uint64_t serial;                   /* WL_SURFACE_SERIAL (0: not yet) */
	struct surface *surf;              /* its Wayland surface, once both sides agree */
	struct xdgs xs;                    /* the xdg_surface our window code expects (no Wayland object behind it) */
	struct window *win;                /* our window for it while it is shown */
	char title[256];
	char app[64];                      /* the app it belongs to ("" if not an app) */
	int app_known;
	int del, take_focus, ping;         /* WM_PROTOCOLS it understands */
	int input;                         /* WM_HINTS input: it takes the focus when told */
	int no_decor;                      /* _MOTIF_WM_HINTS: no decorations (the app draws its own) */
	int min_w, min_h, max_w, max_h;    /* WM_NORMAL_HINTS (physical pixels, 0: none) */
	xcb_window_t transient_for;
	int want_fullscreen;               /* _NET_WM_STATE at map time */
	int iconic;                        /* told the X server it is minimised */
	int sent_x, sent_y, sent_w, sent_h, sent_valid;   /* the geometry we last configured */
	uint32_t ping_ts;                  /* a _NET_WM_PING is out (its timestamp), 0: none */
};

/* xwayland_surface_v1 objects: they point at their surface until it is gone. */
struct xsurf { struct wl_list link; struct wl_resource *res; struct surface *sf; };

struct xwl {
	struct srv *srv;
	int uid;                           /* the user Xwayland runs as */
	char display[108];                 /* its socket */
	struct wl_global *global;          /* xwayland_shell_v1 */
	struct wl_client *client;          /* Xwayland's connection (NULL: not running) */
	struct wl_listener client_gone;
	struct wl_list xsurfs;
	/* the window manager's X connection */
	xcb_connection_t *conn;
	struct wl_event_source *xsrc, *idle;
	xcb_window_t root, check;
	xcb_atom_t atom[A_COUNT];
	struct wl_list xwins;
	int nxwins;
	xcb_window_t focused;              /* the X window we gave the focus to (XCB_NONE: none) */
	/* connecting (thread) */
	pthread_t th;
	int connecting, cancelled;
	int efd;
	struct wl_event_source *esrc;
	xcb_connection_t *pending;
};

static struct xwl *X(const struct srv *s) { return s->xwl; }
static int scale_of(const struct xwl *x) { return x->srv->out.scale > 0 ? x->srv->out.scale : 1; }

static void clean_title(char *dst, size_t n, const char *src, size_t len)
{
	size_t i = 0;
	for (; i < len && i + 1 < n && src[i]; i++) dst[i] = src[i];
	dst[i] = 0;
}

/* ---- the X connection ------------------------------------------------------------------------------------------------- */

static void wm_stop(struct xwl *x);
static void handle_events(struct xwl *x);

static void drain_idle(void *data)
{
	struct xwl *x = data;
	x->idle = NULL;
	if (x->conn) handle_events(x);
}

/* Requests were sent: flush them, and look at events that arrived while waiting for a reply (they wait in xcb's queue, where
   the event loop cannot see them). */
static void xflush(struct xwl *x)
{
	if (!x->conn) return;
	xcb_flush(x->conn);
	if (!x->idle) x->idle = wl_event_loop_add_idle(x->srv->loop, drain_idle, x);
}

static xcb_get_property_reply_t *get_prop(struct xwl *x, xcb_window_t w, xcb_atom_t prop, xcb_atom_t type, uint32_t len)
{
	xcb_get_property_cookie_t ck = xcb_get_property(x->conn, 0, w, prop, type, 0, len);
	return xcb_get_property_reply(x->conn, ck, NULL);
}

static struct xwin *xwin_find(struct xwl *x, xcb_window_t id)
{
	struct xwin *w;
	wl_list_for_each(w, &x->xwins, link) if (w->id == id) return w;
	return NULL;
}

/* ---- reading a window's properties -------------------------------------------------------------------------------------- */

static void read_title(struct xwl *x, struct xwin *xw)
{
	xcb_get_property_reply_t *r = get_prop(x, xw->id, x->atom[A_NET_WM_NAME], x->atom[A_UTF8_STRING], 256);
	if (!r || xcb_get_property_value_length(r) <= 0) {
		free(r);
		r = get_prop(x, xw->id, XCB_ATOM_WM_NAME, XCB_ATOM_ANY, 256);
	}
	char t[256] = "";
	if (r && xcb_get_property_value_length(r) > 0) clean_title(t, sizeof t, xcb_get_property_value(r), (size_t)xcb_get_property_value_length(r));
	free(r);
	if (strcmp(t, xw->title)) {
		snprintf(xw->title, sizeof xw->title, "%s", t);
		if (xw->win) { snprintf(xw->win->title, sizeof xw->win->title, "%s", t); window_title_changed(xw->win); }
	}
}

static void read_protocols(struct xwl *x, struct xwin *xw)
{
	xw->del = xw->take_focus = xw->ping = 0;
	xcb_get_property_reply_t *r = get_prop(x, xw->id, x->atom[A_WM_PROTOCOLS], XCB_ATOM_ATOM, 32);
	if (r && r->format == 32) {
		xcb_atom_t *a = xcb_get_property_value(r);
		int n = xcb_get_property_value_length(r) / 4;
		for (int i = 0; i < n; i++) {
			if (a[i] == x->atom[A_WM_DELETE_WINDOW]) xw->del = 1;
			if (a[i] == x->atom[A_WM_TAKE_FOCUS]) xw->take_focus = 1;
			if (a[i] == x->atom[A_NET_WM_PING]) xw->ping = 1;
		}
	}
	free(r);
}

static void read_hints(struct xwl *x, struct xwin *xw)
{
	xw->input = 1;                                         /* ICCCM: no WM_HINTS means "give it the focus" */
	xcb_get_property_reply_t *r = get_prop(x, xw->id, XCB_ATOM_WM_HINTS, XCB_ATOM_WM_HINTS, 9);
	if (r && r->format == 32 && xcb_get_property_value_length(r) >= 8) {
		uint32_t *v = xcb_get_property_value(r);
		if (v[0] & 1) xw->input = v[1] != 0;               /* InputHint */
	}
	free(r);
	xw->min_w = xw->min_h = xw->max_w = xw->max_h = 0;
	r = get_prop(x, xw->id, XCB_ATOM_WM_NORMAL_HINTS, XCB_ATOM_WM_SIZE_HINTS, 18);
	if (r && r->format == 32 && xcb_get_property_value_length(r) >= 9 * 4) {
		int32_t *v = xcb_get_property_value(r);
		if (v[0] & 16) { xw->min_w = v[5] > 0 ? v[5] : 0; xw->min_h = v[6] > 0 ? v[6] : 0; }   /* PMinSize */
		if (v[0] & 32) { xw->max_w = v[7] > 0 ? v[7] : 0; xw->max_h = v[8] > 0 ? v[8] : 0; }   /* PMaxSize */
	}
	free(r);
	xw->no_decor = 0;
	r = get_prop(x, xw->id, x->atom[A_MOTIF_WM_HINTS], XCB_ATOM_ANY, 5);
	if (r && r->format == 32 && xcb_get_property_value_length(r) >= 3 * 4) {
		uint32_t *v = xcb_get_property_value(r);
		if ((v[0] & 2) && v[2] == 0) xw->no_decor = 1;     /* MWM_HINTS_DECORATIONS, none: the app draws its own frame */
	}
	free(r);
	xw->transient_for = XCB_NONE;
	r = get_prop(x, xw->id, XCB_ATOM_WM_TRANSIENT_FOR, XCB_ATOM_WINDOW, 1);
	if (r && r->format == 32 && xcb_get_property_value_length(r) >= 4) xw->transient_for = *(xcb_window_t *)xcb_get_property_value(r);
	free(r);
	xw->want_fullscreen = 0;
	r = get_prop(x, xw->id, x->atom[A_NET_WM_STATE], XCB_ATOM_ATOM, 32);
	if (r && r->format == 32) {
		xcb_atom_t *a = xcb_get_property_value(r);
		int n = xcb_get_property_value_length(r) / 4;
		for (int i = 0; i < n; i++) if (a[i] == x->atom[A_NET_WM_STATE_FULLSCREEN]) xw->want_fullscreen = 1;
	}
	free(r);
}

/* The app of the window: the process of its X client (the X server knows it from the connection), then apps.c's rules. */
static void read_app(struct xwl *x, struct xwin *xw)
{
	if (xw->app_known) return;
	xw->app_known = 1;
	xcb_res_client_id_spec_t spec = { .client = xw->id, .mask = XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID };
	xcb_res_query_client_ids_reply_t *r = xcb_res_query_client_ids_reply(x->conn, xcb_res_query_client_ids(x->conn, 1, &spec), NULL);
	int pid = 0;
	if (r) {
		xcb_res_client_id_value_iterator_t it = xcb_res_query_client_ids_ids_iterator(r);
		for (; it.rem; xcb_res_client_id_value_next(&it))
			if ((it.data->spec.mask & XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID) && xcb_res_client_id_value_value_length(it.data) >= 1)
				pid = (int)*xcb_res_client_id_value_value(it.data);
		free(r);
	}
	if (pid <= 0 || apps_process_id(pid, xw->app, sizeof xw->app) != 0) xw->app[0] = 0;
	dbg("x11 window 0x%x: process %d, app \"%s\"", xw->id, pid, xw->app);
}

/* ---- telling the X server ------------------------------------------------------------------------------------------- */

static void set_wm_state(struct xwl *x, struct xwin *xw, uint32_t state)   /* 0 withdrawn, 1 normal, 3 iconic */
{
	uint32_t v[2] = { state, XCB_NONE };
	xcb_change_property(x->conn, XCB_PROP_MODE_REPLACE, xw->id, x->atom[A_WM_STATE], x->atom[A_WM_STATE], 32, 2, v);
}

static void set_net_state(struct xwl *x, struct xwin *xw)
{
	xcb_atom_t v[6];
	int n = 0;
	struct window *w = xw->win;
	if (w && w->fullscreen) v[n++] = x->atom[A_NET_WM_STATE_FULLSCREEN];
	if (w && w->maximized) { v[n++] = x->atom[A_NET_WM_STATE_MAXIMIZED_VERT]; v[n++] = x->atom[A_NET_WM_STATE_MAXIMIZED_HORZ]; }
	if (w && w->minimized) v[n++] = x->atom[A_NET_WM_STATE_HIDDEN];
	if (w && w->srv->active == w) v[n++] = x->atom[A_NET_WM_STATE_FOCUSED];
	xcb_change_property(x->conn, XCB_PROP_MODE_REPLACE, xw->id, x->atom[A_NET_WM_STATE], XCB_ATOM_ATOM, 32, (uint32_t)n, v);
}

static void send_client_message(struct xwl *x, xcb_window_t to, xcb_atom_t type, uint32_t d0, uint32_t d1, uint32_t d2)
{
	xcb_client_message_event_t ev = { 0 };
	ev.response_type = XCB_CLIENT_MESSAGE;
	ev.format = 32;
	ev.window = to;
	ev.type = type;
	ev.data.data32[0] = d0;
	ev.data.data32[1] = d1;
	ev.data.data32[2] = d2;
	xcb_send_event(x->conn, 0, to, XCB_EVENT_MASK_NO_EVENT, (const char *)&ev);
}

/* Put the X window where our window shows it (managed windows; menus place themselves). */
static void sync_geometry(struct xwl *x, struct xwin *xw, int w_px, int h_px)
{
	struct window *w = xw->win;
	if (!w || xw->override_redirect) return;
	int k = scale_of(x);
	int nx = w->x * k, ny = w->y * k;
	if (w_px <= 0) w_px = xw->w;
	if (h_px <= 0) h_px = xw->h;
	if (xw->sent_valid && nx == xw->sent_x && ny == xw->sent_y && w_px == xw->sent_w && h_px == xw->sent_h) return;
	uint32_t v[5] = { (uint32_t)nx, (uint32_t)ny, (uint32_t)w_px, (uint32_t)h_px, 0 };
	xcb_configure_window(x->conn, xw->id, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH |
	                     XCB_CONFIG_WINDOW_HEIGHT | XCB_CONFIG_WINDOW_BORDER_WIDTH, v);
	xw->sent_x = nx; xw->sent_y = ny; xw->sent_w = w_px; xw->sent_h = h_px; xw->sent_valid = 1;
	xw->x0 = nx; xw->y0 = ny; xw->w = w_px; xw->h = h_px;
}

/* ---- our windows for X windows --------------------------------------------------------------------------------------- */

static void window_drop(struct xwl *x, struct xwin *xw)
{
	struct window *w = xw->win;
	if (!w) return;
	struct srv *s = x->srv;
	window_unmap(w);
	if (w->linked) { wl_list_remove(&w->link); w->linked = 0; }
	struct window *o;                                      /* dialogs of it lose their parent */
	wl_list_for_each(o, &s->windows, link) if (o->parent == w) o->parent = NULL;
	struct xwin *ox;
	wl_list_for_each(ox, &x->xwins, link) if (ox->win && ox->win->parent == w) ox->win->parent = NULL;
	if (w->surf) {
		if (w->surf->win == w) w->surf->win = NULL;
		if (w->surf->xs == &xw->xs) { w->surf->xs = NULL; w->surf->role = ROLE_NONE; }
	}
	if (x->focused == xw->id) x->focused = XCB_NONE;
	xw->win = NULL;
	xw->xs.win = NULL;
	xw->sent_valid = 0;
	free(w);
	srv_changed(s);
}

/* Both sides agree (the X window is mapped, its surface is known): make our window. It appears with its first picture. */
static void try_show(struct xwl *x, struct xwin *xw)
{
	if (xw->win || !xw->surf || !xw->x_mapped) return;
	if (!xw->override_redirect && !xw->managed) return;
	struct surface *sf = xw->surf;
	if (sf->role != ROLE_NONE || sf->xs || sf->panel || sf->sub) return;    /* (Xwayland gives a surface one role only) */
	struct window *w = calloc(1, sizeof *w);
	if (!w) return;
	struct srv *s = x->srv;
	w->srv = s;
	w->xw = xw;
	w->surf = sf;
	w->x11_or = xw->override_redirect;
	w->own_top = xw->override_redirect || xw->no_decor;
	snprintf(w->title, sizeof w->title, "%s", xw->title);
	read_app(x, xw);
	snprintf(w->app_id, sizeof w->app_id, "%s", xw->app);
	int k = scale_of(x);
	w->min_w = (xw->min_w + k - 1) / k; w->min_h = (xw->min_h + k - 1) / k;
	w->max_w = xw->max_w / k; w->max_h = xw->max_h / k;
	if (xw->transient_for) {
		struct xwin *p = xwin_find(x, xw->transient_for);
		if (p && p->win) w->parent = p->win;
	}
	memset(&xw->xs, 0, sizeof xw->xs);
	xw->xs.srv = s;
	xw->xs.surf = sf;
	xw->xs.win = w;
	xw->xs.sent_first_configure = 1;
	xw->xs.acked = 1;
	wl_list_init(&xw->xs.link);
	w->xs = &xw->xs;
	xw->win = w;
	sf->xs = &xw->xs;
	sf->win = w;
	sf->role = ROLE_TOPLEVEL;
	if (surface_has_picture(sf)) xwl_map(w);
}

/* A window's surface has its first picture: show it. */
void xwl_map(struct window *w)
{
	struct xwin *xw = w->xw;
	if (!xw || w->mapped) return;
	struct xwl *x = xw->x;
	struct srv *s = w->srv;
	if (w->x11_or) {                                       /* a menu or tip: where the app put it, on top, no focus */
		int k = scale_of(x);
		w->x = xw->x0 / k;
		w->y = xw->y0 / k;
		w->mapped = 1;
		wl_list_insert(&s->windows, &w->link);
		w->linked = 1;
		srv_damage_window(s, w);
		seat_repick(s, seat_now());
		srv_changed(s);
		return;
	}
	window_map_toplevel(w);                                /* placed by vcomp, focused, announced to the shell */
	if (xw->want_fullscreen) window_set_fullscreen(w, 1);
	sync_geometry(x, xw, 0, 0);
	set_wm_state(x, xw, 1);
	set_net_state(x, xw);
	xwl_restack(s);
	xflush(x);
}

/* ---- the window manager's events ---------------------------------------------------------------------------------- */

static struct xwin *xwin_new(struct xwl *x, xcb_window_t id, int x0, int y0, int w, int h, int or)
{
	if (x->nxwins >= MAX_XWINS) return NULL;
	struct xwin *xw = calloc(1, sizeof *xw);
	if (!xw) return NULL;
	xw->x = x;
	xw->id = id;
	xw->x0 = x0; xw->y0 = y0; xw->w = w; xw->h = h;
	xw->override_redirect = or;
	xw->input = 1;
	wl_list_insert(&x->xwins, &xw->link);
	x->nxwins++;
	uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE | XCB_EVENT_MASK_FOCUS_CHANGE;
	xcb_change_window_attributes(x->conn, id, XCB_CW_EVENT_MASK, &mask);
	return xw;
}

static void xwin_free(struct xwl *x, struct xwin *xw)
{
	window_drop(x, xw);
	if (xw->surf && xw->surf->xw == xw) xw->surf->xw = NULL;
	wl_list_remove(&xw->link);
	x->nxwins--;
	free(xw);
}

/* Find the surface that carries this window's serial (the two halves can arrive in either order). */
static void match_serial(struct xwl *x, struct xwin *xw)
{
	if (!xw->serial || xw->surf) return;
	struct surface *sf;
	wl_list_for_each(sf, &x->srv->surfaces, link)
		if (sf->client == x->client && sf->x11_serial == xw->serial && !sf->xw) {
			xw->surf = sf;
			sf->xw = xw;
			try_show(x, xw);
			return;
		}
}

static void on_map_request(struct xwl *x, xcb_map_request_event_t *e)
{
	struct xwin *xw = xwin_find(x, e->window);
	if (!xw) return;
	read_title(x, xw);
	read_protocols(x, xw);
	read_hints(x, xw);
	xw->managed = 1;
	set_wm_state(x, xw, 1);
	uint32_t bw = 0;
	xcb_configure_window(x->conn, xw->id, XCB_CONFIG_WINDOW_BORDER_WIDTH, &bw);
	xcb_map_window(x->conn, xw->id);
}

static void on_configure_request(struct xwl *x, xcb_configure_request_event_t *e)
{
	struct xwin *xw = xwin_find(x, e->window);
	if (!xw) return;
	struct window *w = xw->win;
	int k = scale_of(x);
	if (!w || !w->mapped) {                                 /* not shown yet: as asked */
		uint32_t v[5];
		uint16_t mask = 0;
		int n = 0;
		if (e->value_mask & XCB_CONFIG_WINDOW_X) { v[n++] = (uint32_t)e->x; mask |= XCB_CONFIG_WINDOW_X; xw->x0 = e->x; }
		if (e->value_mask & XCB_CONFIG_WINDOW_Y) { v[n++] = (uint32_t)e->y; mask |= XCB_CONFIG_WINDOW_Y; xw->y0 = e->y; }
		if (e->value_mask & XCB_CONFIG_WINDOW_WIDTH) { v[n++] = e->width; mask |= XCB_CONFIG_WINDOW_WIDTH; xw->w = e->width; }
		if (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT) { v[n++] = e->height; mask |= XCB_CONFIG_WINDOW_HEIGHT; xw->h = e->height; }
		v[n++] = 0; mask |= XCB_CONFIG_WINDOW_BORDER_WIDTH;
		xcb_configure_window(x->conn, xw->id, mask, v);
		return;
	}
	/* Shown: the app may change its size while it floats; where it is stays ours. Otherwise it is told where it is. */
	int floating = !w->maximized && !w->fullscreen && !w->snap;
	int nw = (e->value_mask & XCB_CONFIG_WINDOW_WIDTH) ? e->width : xw->w;
	int nh = (e->value_mask & XCB_CONFIG_WINDOW_HEIGHT) ? e->height : xw->h;
	if (floating && (nw != xw->w || nh != xw->h)) {
		xw->sent_valid = 0;
		sync_geometry(x, xw, nw, nh);
		return;
	}
	xcb_configure_notify_event_t ce = { 0 };                /* nothing changes: say so (ICCCM 4.1.5) */
	ce.response_type = XCB_CONFIGURE_NOTIFY;
	ce.event = ce.window = xw->id;
	ce.x = (int16_t)(w->x * k); ce.y = (int16_t)(w->y * k);
	ce.width = (uint16_t)xw->w; ce.height = (uint16_t)xw->h;
	xcb_send_event(x->conn, 0, xw->id, XCB_EVENT_MASK_STRUCTURE_NOTIFY, (const char *)&ce);
}

static void on_client_message(struct xwl *x, xcb_client_message_event_t *e)
{
	if (e->type == x->atom[A_WM_PROTOCOLS] && e->data.data32[0] == x->atom[A_NET_WM_PING] && e->window == x->root) {
		struct xwin *xw = xwin_find(x, e->data.data32[2]);
		if (xw) xw->ping_ts = 0;                            /* pong */
		return;
	}
	struct xwin *xw = xwin_find(x, e->window);
	if (!xw) return;
	if (e->type == x->atom[A_WL_SURFACE_SERIAL]) {
		xw->serial = (uint64_t)e->data.data32[1] << 32 | e->data.data32[0];
		match_serial(x, xw);
		return;
	}
	struct window *w = xw->win;
	if (e->type == x->atom[A_NET_WM_STATE]) {
		uint32_t action = e->data.data32[0];            /* 0 remove, 1 add, 2 toggle */
		for (int i = 1; i <= 2; i++) {
			xcb_atom_t a = e->data.data32[i];
			if (a == x->atom[A_NET_WM_STATE_FULLSCREEN]) {
				int on = action == 2 ? !(w && w->fullscreen) : (int)action;
				if (w && w->mapped) window_set_fullscreen(w, on);
				else xw->want_fullscreen = on;
			} else if (a == x->atom[A_NET_WM_STATE_MAXIMIZED_VERT] || a == x->atom[A_NET_WM_STATE_MAXIMIZED_HORZ]) {
				if (i == 2 && e->data.data32[1] == e->data.data32[2]) continue;
				if (i == 2 && (e->data.data32[1] == x->atom[A_NET_WM_STATE_MAXIMIZED_VERT] || e->data.data32[1] == x->atom[A_NET_WM_STATE_MAXIMIZED_HORZ])) continue;
				int on = action == 2 ? !(w && w->maximized) : (int)action;
				if (w && w->mapped) window_set_maximized(w, on);
			}
		}
		if (w) { set_net_state(x, xw); xflush(x); }
	} else if (e->type == x->atom[A_NET_WM_MOVERESIZE] && w && w->mapped) {
		/* The app asks to be moved or resized (its own title bar): only while a button is held down over it. */
		const struct seat *st = &w->srv->seat;
		if (!(st->buttons_down > 0 && st->ptr_focus && surface_window(st->ptr_focus) == w && !st->wm_grab)) return;
		static const uint32_t edges[8] = { 5, 1, 9, 8, 10, 2, 6, 4 };   /* top-left, top, top-right, right, ... as xdg edges */
		uint32_t dir = e->data.data32[2];
		if (dir == 8) wm_start_move(w->srv, w);
		else if (dir < 8) wm_start_resize(w->srv, w, edges[dir]);
	} else if (e->type == x->atom[A_WM_CHANGE_STATE] && w && w->mapped && e->data.data32[0] == 3) {
		window_minimize(w);                                 /* IconicState */
	}
	/* _NET_ACTIVE_WINDOW from an app is not followed: apps do not take the focus by themselves (as on Wayland). */
}

static void on_property(struct xwl *x, xcb_property_notify_event_t *e)
{
	struct xwin *xw = xwin_find(x, e->window);
	if (!xw) return;
	if (e->atom == XCB_ATOM_WM_NAME || e->atom == x->atom[A_NET_WM_NAME]) read_title(x, xw);
	else if (e->atom == x->atom[A_WM_PROTOCOLS]) read_protocols(x, xw);
	else if (e->atom == XCB_ATOM_WM_NORMAL_HINTS || e->atom == XCB_ATOM_WM_HINTS || e->atom == x->atom[A_MOTIF_WM_HINTS] ||
	         e->atom == XCB_ATOM_WM_TRANSIENT_FOR) {
		int had = xw->no_decor;
		read_hints(x, xw);
		struct window *w = xw->win;
		if (w) {
			int k = scale_of(x);
			w->min_w = (xw->min_w + k - 1) / k; w->min_h = (xw->min_h + k - 1) / k;
			w->max_w = xw->max_w / k; w->max_h = xw->max_h / k;
			if (had != xw->no_decor && !w->x11_or) {
				srv_damage_window(w->srv, w);
				w->own_top = xw->no_decor;
				if (w->mapped) { window_layout(w, 1); srv_damage_window(w->srv, w); }
			}
		}
	}
}

static void handle_event(struct xwl *x, xcb_generic_event_t *ev)
{
	uint8_t type = ev->response_type & 0x7f;
	switch (type) {
	case XCB_CREATE_NOTIFY: {
		xcb_create_notify_event_t *e = (void *)ev;
		if (e->parent == x->root && e->window != x->check && !xwin_find(x, e->window))
			xwin_new(x, e->window, e->x, e->y, e->width, e->height, e->override_redirect);
		break;
	}
	case XCB_DESTROY_NOTIFY: {
		xcb_destroy_notify_event_t *e = (void *)ev;
		struct xwin *xw = xwin_find(x, e->window);
		if (xw) xwin_free(x, xw);
		break;
	}
	case XCB_MAP_REQUEST: on_map_request(x, (void *)ev); break;
	case XCB_MAP_NOTIFY: {
		xcb_map_notify_event_t *e = (void *)ev;
		struct xwin *xw = xwin_find(x, e->window);
		if (!xw) break;
		xw->x_mapped = 1;
		xw->override_redirect = e->override_redirect;
		if (xw->override_redirect) read_title(x, xw);
		try_show(x, xw);
		break;
	}
	case XCB_UNMAP_NOTIFY: {
		xcb_unmap_notify_event_t *e = (void *)ev;
		struct xwin *xw = xwin_find(x, e->window);
		if (!xw) break;
		xw->x_mapped = 0;
		if (xw->managed) { set_wm_state(x, xw, 0); xw->managed = 0; }
		window_drop(x, xw);
		break;
	}
	case XCB_CONFIGURE_REQUEST: on_configure_request(x, (void *)ev); break;
	case XCB_CONFIGURE_NOTIFY: {
		xcb_configure_notify_event_t *e = (void *)ev;
		struct xwin *xw = xwin_find(x, e->window);
		if (!xw) break;
		xw->x0 = e->x; xw->y0 = e->y; xw->w = e->width; xw->h = e->height;
		if (xw->override_redirect && xw->win && xw->win->mapped) {   /* a menu moved itself */
			int k = scale_of(x);
			struct window *w = xw->win;
			srv_damage_window(w->srv, w);
			w->x = xw->x0 / k; w->y = xw->y0 / k;
			srv_damage_window(w->srv, w);
		}
		break;
	}
	case XCB_PROPERTY_NOTIFY: on_property(x, (void *)ev); break;
	case XCB_CLIENT_MESSAGE: on_client_message(x, (void *)ev); break;
	case XCB_FOCUS_IN: {
		/* Only we give the focus: an app that took it (XSetInputFocus) gets it taken back. */
		xcb_focus_in_event_t *e = (void *)ev;
		if (e->mode == XCB_NOTIFY_MODE_GRAB || e->mode == XCB_NOTIFY_MODE_UNGRAB) break;
		if (x->focused != XCB_NONE && e->event != x->focused) {
			struct xwin *xw = xwin_find(x, e->event);
			struct xwin *fw = xwin_find(x, x->focused);
			if (xw && fw && strcmp(xw->app, fw->app)) xcb_set_input_focus(x->conn, XCB_INPUT_FOCUS_POINTER_ROOT, x->focused, XCB_CURRENT_TIME);
		}
		break;
	}
	default: break;
	}
}

static void handle_events(struct xwl *x)
{
	xcb_generic_event_t *ev;
	while (x->conn && (ev = xcb_poll_for_event(x->conn))) {
		if ((ev->response_type & 0x7f) == 0) {             /* an error: a window that went away meanwhile, mostly */
			xcb_generic_error_t *er = (void *)ev;
			dbg("x11 error %d (request %d) on 0x%x", er->error_code, er->major_code, er->resource_id);
		} else {
			handle_event(x, ev);
		}
		free(ev);
	}
	if (!x->conn) return;
	if (xcb_connection_has_error(x->conn)) {
		fprintf(stderr, "vcomp: the X server connection broke\n");
		wm_stop(x);
		if (x->client) wl_client_destroy(x->client);     /* Xwayland without its window manager is no use: it ends */
		return;
	}
	xcb_flush(x->conn);
	srv_flush(x->srv);
}

static int xcb_readable(int fd, uint32_t mask, void *data)
{
	(void)fd; (void)mask;
	handle_events(data);
	return 0;
}

/* ---- starting and stopping the window manager ---------------------------------------------------------------------- */

static void wm_start(struct xwl *x, xcb_connection_t *c)
{
	x->conn = c;
	const xcb_setup_t *setup = xcb_get_setup(c);
	xcb_screen_t *scr = xcb_setup_roots_iterator(setup).data;
	x->root = scr->root;
	xcb_intern_atom_cookie_t ck[A_COUNT];
	for (int i = 0; i < A_COUNT; i++) ck[i] = xcb_intern_atom(c, 0, (uint16_t)strlen(atom_names[i]), atom_names[i]);
	for (int i = 0; i < A_COUNT; i++) {
		xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(c, ck[i], NULL);
		x->atom[i] = r ? r->atom : XCB_NONE;
		free(r);
	}
	/* Be the window manager. */
	uint32_t mask = XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY | XCB_EVENT_MASK_PROPERTY_CHANGE;
	xcb_void_cookie_t vk = xcb_change_window_attributes_checked(c, x->root, XCB_CW_EVENT_MASK, &mask);
	xcb_generic_error_t *err = xcb_request_check(c, vk);
	if (err) {
		fprintf(stderr, "vcomp: another window manager runs on the X server\n");
		free(err);
		wm_stop(x);
		return;
	}
	x->check = xcb_generate_id(c);
	xcb_create_window(c, XCB_COPY_FROM_PARENT, x->check, x->root, 0, 0, 10, 10, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
	                  XCB_COPY_FROM_PARENT, 0, NULL);
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->root, x->atom[A_NET_SUPPORTING_WM_CHECK], XCB_ATOM_WINDOW, 32, 1, &x->check);
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->check, x->atom[A_NET_SUPPORTING_WM_CHECK], XCB_ATOM_WINDOW, 32, 1, &x->check);
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->check, x->atom[A_NET_WM_NAME], x->atom[A_UTF8_STRING], 8, 5, "vcomp");
	xcb_atom_t sup[] = { x->atom[A_NET_SUPPORTING_WM_CHECK], x->atom[A_NET_WM_NAME], x->atom[A_NET_WM_STATE],
	                     x->atom[A_NET_WM_STATE_FULLSCREEN], x->atom[A_NET_WM_STATE_MAXIMIZED_VERT], x->atom[A_NET_WM_STATE_MAXIMIZED_HORZ],
	                     x->atom[A_NET_WM_STATE_HIDDEN], x->atom[A_NET_WM_STATE_FOCUSED], x->atom[A_NET_ACTIVE_WINDOW],
	                     x->atom[A_NET_WM_MOVERESIZE], x->atom[A_NET_WM_WINDOW_TYPE], x->atom[A_NET_WM_PING] };
	xcb_change_property(c, XCB_PROP_MODE_REPLACE, x->root, x->atom[A_NET_SUPPORTED], XCB_ATOM_ATOM, 32, sizeof sup / sizeof sup[0], sup);
	xcb_set_selection_owner(c, x->check, x->atom[A_WM_S0], XCB_CURRENT_TIME);
	xcb_set_selection_owner(c, x->check, x->atom[A_NET_WM_CM_S0], XCB_CURRENT_TIME);   /* windows may be see-through */
	/* Every top-level window draws off-screen: Xwayland shows them through Wayland (rootless). */
	xcb_composite_redirect_subwindows(c, x->root, XCB_COMPOSITE_REDIRECT_MANUAL);
	/* Our connection does not keep the X server running: it ends 10 s after the last app (-terminate 10). */
	xcb_xfixes_query_version_reply_t *fv = xcb_xfixes_query_version_reply(c, xcb_xfixes_query_version(c, 6, 0), NULL);
	if (fv && fv->major_version >= 6) xcb_xfixes_set_client_disconnect_mode(c, XCB_XFIXES_CLIENT_DISCONNECT_FLAGS_TERMINATE);
	else fprintf(stderr, "vcomp: the X server has no XFixes 6: it will not end by itself while vcomp is connected\n");
	free(fv);
	xcb_res_query_version_reply_t *rv = xcb_res_query_version_reply(c, xcb_res_query_version(c, 1, 2), NULL);
	free(rv);
	/* Windows that were there before we came (an app was quicker): take them on. */
	xcb_query_tree_reply_t *t = xcb_query_tree_reply(c, xcb_query_tree(c, x->root), NULL);
	if (t) {
		xcb_window_t *kids = xcb_query_tree_children(t);
		int n = xcb_query_tree_children_length(t);
		for (int i = 0; i < n; i++) {
			if (kids[i] == x->check) continue;
			xcb_get_window_attributes_reply_t *a = xcb_get_window_attributes_reply(c, xcb_get_window_attributes(c, kids[i]), NULL);
			xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(c, xcb_get_geometry(c, kids[i]), NULL);
			if (a && g) {
				struct xwin *xw = xwin_new(x, kids[i], g->x, g->y, g->width, g->height, a->override_redirect);
				if (xw && a->map_state != XCB_MAP_STATE_UNMAPPED) {
					xw->x_mapped = 1;
					if (!xw->override_redirect) { read_title(x, xw); read_protocols(x, xw); read_hints(x, xw); xw->managed = 1; set_wm_state(x, xw, 1); }
				}
			}
			free(a);
			free(g);
		}
		free(t);
	}
	x->xsrc = wl_event_loop_add_fd(x->srv->loop, xcb_get_file_descriptor(c), WL_EVENT_READABLE, xcb_readable, x);
	fprintf(stderr, "vcomp: X11 window manager running (Xwayland)\n");
	/* Surfaces whose serial arrived before we knew the windows. */
	struct xwin *xw;
	wl_list_for_each(xw, &x->xwins, link) match_serial(x, xw);
	xcb_flush(c);
	handle_events(x);
}

static void wm_stop(struct xwl *x)
{
	struct xwin *xw, *tmp;
	wl_list_for_each_safe(xw, tmp, &x->xwins, link) xwin_free(x, xw);
	if (x->xsrc) { wl_event_source_remove(x->xsrc); x->xsrc = NULL; }
	if (x->idle) { wl_event_source_remove(x->idle); x->idle = NULL; }
	if (x->conn) { xcb_disconnect(x->conn); x->conn = NULL; }
	x->focused = XCB_NONE;
}

/* The connection to the X server is made on a thread: it waits until Xwayland has finished starting, which the compositor
   must not do (everything on the screen would stand still meanwhile). */
static void *connect_thread(void *arg)
{
	struct xwl *x = arg;
	xcb_connection_t *c = NULL;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0) {
		struct sockaddr_un a = { .sun_family = AF_UNIX };
		snprintf(a.sun_path, sizeof a.sun_path, "%s", x->display);
		if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) {
			c = xcb_connect_to_fd(fd, NULL);                /* (owns fd from here, also when it fails) */
			fd = -1;
		}
		if (fd >= 0) close(fd);
	}
	x->pending = c;
	uint64_t one = 1;
	(void)!write(x->efd, &one, sizeof one);
	return NULL;
}

static int connected(int fd, uint32_t mask, void *data)
{
	(void)mask;
	struct xwl *x = data;
	uint64_t v;
	(void)!read(fd, &v, sizeof v);
	if (!x->connecting) return 0;
	pthread_join(x->th, NULL);
	x->connecting = 0;
	xcb_connection_t *c = x->pending;
	x->pending = NULL;
	if (x->cancelled || !x->client) {
		x->cancelled = 0;
		if (c) xcb_disconnect(c);
		return 0;
	}
	if (!c || xcb_connection_has_error(c)) {
		fprintf(stderr, "vcomp: cannot connect to the X server at %s\n", x->display);
		if (c) xcb_disconnect(c);
		return 0;
	}
	wm_start(x, c);
	return 0;
}

static void start_connecting(struct xwl *x)
{
	if (x->connecting || x->conn) return;
	x->cancelled = 0;
	if (pthread_create(&x->th, NULL, connect_thread, x)) { fprintf(stderr, "vcomp: cannot start the X11 connection\n"); return; }
	x->connecting = 1;
}

/* ---- Xwayland's Wayland side ------------------------------------------------------------------------------------- */

static void xsurf_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void xsurf_set_serial(struct wl_client *c, struct wl_resource *r, uint32_t lo, uint32_t hi)
{
	(void)c;
	struct xsurf *xs = wl_resource_get_user_data(r);
	if (!xs->sf) return;
	uint64_t serial = (uint64_t)hi << 32 | lo;
	if (!serial) { wl_resource_post_error(r, XWAYLAND_SURFACE_V1_ERROR_INVALID_SERIAL, "the serial must not be 0"); return; }
	if (xs->sf->x11_serial) { wl_resource_post_error(r, XWAYLAND_SURFACE_V1_ERROR_ALREADY_ASSOCIATED, "the surface has an X11 window already"); return; }
	xs->sf->x11_serial_pending = serial;
	xs->sf->x11_serial_set = 1;
}

static const struct xwayland_surface_v1_interface xsurf_impl = { .set_serial = xsurf_set_serial, .destroy = xsurf_destroy_req };

static void xsurf_resource_destroy(struct wl_resource *r)
{
	struct xsurf *xs = wl_resource_get_user_data(r);
	wl_list_remove(&xs->link);
	free(xs);
}

static void shell_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void shell_get_surface(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *surface)
{
	struct xwl *x = wl_resource_get_user_data(res);
	struct surface *sf = wl_resource_get_user_data(surface);
	if (sf->role != ROLE_NONE || sf->xs || sf->panel || sf->sub) {
		wl_resource_post_error(res, XWAYLAND_SHELL_V1_ERROR_ROLE, "the surface has another role");
		return;
	}
	struct xsurf *xs = calloc(1, sizeof *xs);
	if (!xs) { wl_client_post_no_memory(client); return; }
	xs->res = wl_resource_create(client, &xwayland_surface_v1_interface, wl_resource_get_version(res), id);
	if (!xs->res) { free(xs); wl_client_post_no_memory(client); return; }
	xs->sf = sf;
	wl_list_insert(&x->xsurfs, &xs->link);
	wl_resource_set_implementation(xs->res, &xsurf_impl, xs, xsurf_resource_destroy);
}

static const struct xwayland_shell_v1_interface shell_impl = { .destroy = shell_destroy_req, .get_xwayland_surface = shell_get_surface };

static void client_gone(struct wl_listener *l, void *data)
{
	(void)data;
	struct xwl *x = wl_container_of(l, x, client_gone);
	wl_list_remove(&l->link);
	x->client = NULL;
	if (x->connecting) x->cancelled = 1;
	wm_stop(x);
	fprintf(stderr, "vcomp: Xwayland has ended\n");
}

static int client_uid(const struct wl_client *c)
{
	pid_t pid; uid_t uid; gid_t gid;
	wl_client_get_credentials((struct wl_client *)c, &pid, &uid, &gid);
	return (int)uid;
}

static void shell_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct xwl *x = data;
	struct wl_resource *r = wl_resource_create(client, &xwayland_shell_v1_interface, (int)(version < 1 ? version : 1), id);
	if (!r) { wl_client_post_no_memory(client); return; }
	if (client_uid(client) != x->uid || (x->client && x->client != client)) {
		wl_resource_post_error(r, WL_DISPLAY_ERROR_INVALID_OBJECT, "only Xwayland may use xwayland_shell_v1");
		return;
	}
	wl_resource_set_implementation(r, &shell_impl, x, NULL);
	if (!x->client) {
		x->client = client;
		x->client_gone.notify = client_gone;
		wl_client_add_destroy_listener(client, &x->client_gone);
		fprintf(stderr, "vcomp: Xwayland has started\n");
		start_connecting(x);
	}
}

/* xwayland_shell_v1 is not even listed for anyone but Xwayland (the protocol asks for that). */
static bool global_filter(const struct wl_client *client, const struct wl_global *global, void *data)
{
	struct xwl *x = data;
	if (global != x->global) return true;
	return client_uid(client) == x->uid;
}

/* ---- what the rest of vcomp calls -------------------------------------------------------------------------------- */

int xwl_init(struct srv *s)
{
	s->xwl = NULL;
	int uid = -1;
	const char *e = getenv("VCOMP_XWAYLAND_UID");
	if (e && e[0]) uid = atoi(e);
	else {
		struct passwd *pw = getpwnam(XWL_USER);
		if (pw) uid = (int)pw->pw_uid;
	}
	if (uid <= 0) return 0;                              /* no Xwayland user: no X11 apps (not an error) */
	struct xwl *x = calloc(1, sizeof *x);
	if (!x) return 0;
	x->srv = s;
	x->uid = uid;
	e = getenv("VCOMP_XWAYLAND_DISPLAY");
	snprintf(x->display, sizeof x->display, "%s", e && e[0] ? e : XWL_DISPLAY);
	wl_list_init(&x->xsurfs);
	wl_list_init(&x->xwins);
	x->efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	x->global = wl_global_create(s->display, &xwayland_shell_v1_interface, 1, x, shell_bind);
	if (x->efd < 0 || !x->global) {
		if (x->global) wl_global_destroy(x->global);
		if (x->efd >= 0) close(x->efd);
		free(x);
		return 0;
	}
	x->esrc = wl_event_loop_add_fd(s->loop, x->efd, WL_EVENT_READABLE, connected, x);
	wl_display_set_global_filter(s->display, global_filter, x);
	s->xwl = x;
	return 0;
}

void xwl_finish(struct srv *s)
{
	struct xwl *x = X(s);
	if (!x) return;
	if (x->connecting) { pthread_join(x->th, NULL); if (x->pending) xcb_disconnect(x->pending); x->connecting = 0; }
	wm_stop(x);
	if (x->client) { wl_list_remove(&x->client_gone.link); x->client = NULL; }
	struct xsurf *xs, *tmp;
	wl_list_for_each_safe(xs, tmp, &x->xsurfs, link) { xs->sf = NULL; }
	if (x->esrc) wl_event_source_remove(x->esrc);
	close(x->efd);
	s->xwl = NULL;
	free(x);
}

int xwl_is_client(const struct srv *s, const struct wl_client *c)
{
	const struct xwl *x = X(s);
	if (!x || !c) return 0;
	if (x->client) return x->client == c;
	return client_uid(c) == x->uid;                      /* (before it bound the shell protocol) */
}

void xwl_surface_new(struct surface *sf)
{
	struct srv *s = sf->srv;
	if (!X(s) || !xwl_is_client(s, sf->client)) return;
	sf->units = s->out.scale > 0 ? s->out.scale : 1;    /* X pixels per logical pixel */
	sf->scale = sf->p.scale = sf->units;                 /* its pictures are drawn 1:1 on the screen */
}

void xwl_surface_postcommit(struct surface *sf)
{
	struct xwl *x = X(sf->srv);
	if (!x || !sf->x11_serial_set) return;
	sf->x11_serial_set = 0;
	if (sf->x11_serial) return;
	sf->x11_serial = sf->x11_serial_pending;
	struct xwin *xw;
	wl_list_for_each(xw, &x->xwins, link)
		if (xw->serial == sf->x11_serial && !xw->surf) {
			xw->surf = sf;
			sf->xw = xw;
			try_show(x, xw);
			break;
		}
}

void xwl_surface_gone(struct surface *sf)
{
	struct xwl *x = X(sf->srv);
	if (!x) return;
	struct xsurf *xs;
	wl_list_for_each(xs, &x->xsurfs, link) if (xs->sf == sf) xs->sf = NULL;
	struct xwin *xw = sf->xw;
	if (!xw) return;
	window_drop(x, xw);
	xw->surf = NULL;
	xw->serial = 0;                                      /* a new map brings a new serial */
	sf->xw = NULL;
}

void xwl_configure(struct window *w, int width, int height)
{
	struct xwin *xw = w->xw;
	if (!xw || !xw->x->conn) return;
	struct xwl *x = xw->x;
	int k = scale_of(x);
	w->cfg_w = width;
	w->cfg_h = height;
	sync_geometry(x, xw, width > 0 ? width * k : 0, height > 0 ? height * k : 0);
	set_net_state(x, xw);
	xflush(x);
}

void xwl_close(struct window *w)
{
	struct xwin *xw = w->xw;
	if (!xw || !xw->x->conn) return;
	struct xwl *x = xw->x;
	if (xw->app[0]) apps_closing_id(xw->app);
	if (xw->del) send_client_message(x, xw->id, x->atom[A_WM_PROTOCOLS], x->atom[A_WM_DELETE_WINDOW], XCB_CURRENT_TIME, 0);
	else xcb_kill_client(x->conn, xw->id);               /* an app that cannot be asked: its connection is closed */
	if (xw->ping) {                                      /* is it still answering? (window_end_app after 5 s if not) */
		xw->ping_ts = seat_now() | 1;
		send_client_message(x, xw->id, x->atom[A_WM_PROTOCOLS], x->atom[A_NET_WM_PING], xw->ping_ts, xw->id);
	}
	xflush(x);
}

int xwl_ping_unanswered(const struct window *w)
{
	return w->xw && w->xw->ping && w->xw->ping_ts != 0;
}

void xwl_end_app(struct window *w)
{
	struct xwin *xw = w->xw;
	if (!xw) return;
	struct xwl *x = xw->x;
	fprintf(stderr, "vcomp: ending an X11 app: asked to close, it did not answer within 5 s\n");
	char app[64];
	snprintf(app, sizeof app, "%s", xw->app);
	if (x->conn) { xcb_kill_client(x->conn, xw->id); xflush(x); }
	if (app[0]) apps_end_id(app);
}

void xwl_focus(struct srv *s, struct window *w)
{
	struct xwl *x = X(s);
	if (!x || !x->conn) return;
	xcb_window_t want = w && w->xw && !w->x11_or && w->mapped ? w->xw->id : XCB_NONE;
	if (want == x->focused) return;
	xcb_window_t old = x->focused;
	x->focused = want;
	if (want != XCB_NONE) {
		struct xwin *xw = w->xw;
		if (xw->input) xcb_set_input_focus(x->conn, XCB_INPUT_FOCUS_POINTER_ROOT, want, XCB_CURRENT_TIME);
		if (xw->take_focus) send_client_message(x, want, x->atom[A_WM_PROTOCOLS], x->atom[A_WM_TAKE_FOCUS], XCB_CURRENT_TIME, 0);
		set_net_state(x, xw);
	} else {
		xcb_set_input_focus(x->conn, XCB_INPUT_FOCUS_POINTER_ROOT, XCB_NONE, XCB_CURRENT_TIME);
	}
	xcb_change_property(x->conn, XCB_PROP_MODE_REPLACE, x->root, x->atom[A_NET_ACTIVE_WINDOW], XCB_ATOM_WINDOW, 32, 1, &want);
	struct xwin *ow = old != XCB_NONE ? xwin_find(x, old) : NULL;
	if (ow && ow->win) set_net_state(x, ow);
	xflush(x);
}

void xwl_window_changed(struct window *w)
{
	struct xwin *xw = w->xw;
	if (!xw || !xw->x->conn || w->x11_or) return;
	struct xwl *x = xw->x;
	if (w->mapped && !w->minimized) sync_geometry(x, xw, 0, 0);
	int iconic = w->mapped && w->minimized;
	if (iconic != xw->iconic) {                          /* a minimised window goes to the bottom of the X stack, so it cannot catch
	                                                        the pointer of a window that is shown where it was */
		xw->iconic = iconic;
		uint32_t mode = iconic ? XCB_STACK_MODE_BELOW : XCB_STACK_MODE_ABOVE;
		xcb_configure_window(x->conn, xw->id, XCB_CONFIG_WINDOW_STACK_MODE, &mode);
		set_wm_state(x, xw, iconic ? 3 : 1);
		set_net_state(x, xw);
	}
	xflush(x);
}

void xwl_restack(struct srv *s)
{
	struct xwl *x = X(s);
	if (!x) return;
	/* X11 menus and tips stay above every window (they are short-lived and belong to what is under them). */
	struct window *w, *tmp;
	struct wl_list menus;
	wl_list_init(&menus);
	wl_list_for_each_safe(w, tmp, &s->windows, link)
		if (w->x11_or) { wl_list_remove(&w->link); wl_list_insert(menus.prev, &w->link); }
	wl_list_insert_list(&s->windows, &menus);
	/* The topmost X11 window is the top of the X stack too, so the X server sends the pointer where we show it. */
	if (!x->conn) return;
	wl_list_for_each(w, &s->windows, link)
		if (w->xw && !w->x11_or && w->mapped && !w->minimized) {
			uint32_t mode = XCB_STACK_MODE_ABOVE;
			xcb_configure_window(x->conn, w->xw->id, XCB_CONFIG_WINDOW_STACK_MODE, &mode);
			break;
		}
	xflush(x);
}

int xwl_app_id(const struct window *w, char *out, size_t n)
{
	if (n) out[0] = 0;
	if (!w->xw || !w->xw->app[0] || !n) return -1;
	snprintf(out, n, "%s", w->xw->app);
	return 0;
}
