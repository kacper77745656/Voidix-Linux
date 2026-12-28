/* xwayland.c: X11 apps.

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
     - The clipboard (CLIPBOARD; text and any type with a MIME name, like image/png): an X11 app that copies while one of its
       windows is the active one puts it on vcomp's clipboard (a source vcomp holds for it, read from the X app when a
       Wayland app pastes); a Wayland app's clipboard is offered to X11 apps (vcomp owns CLIPBOARD on the X side) and given
       only to the X11 app whose window is active, like the rule for Wayland apps. Large X11 data comes in pieces (INCR);
       vcomp writes at most one request's worth (16 MB with BIG-REQUESTS) to an X11 app.
     - X11 apps are told DISPLAY=:0 (vapp). With that X11 programs try the abstract socket "/tmp/.X11-unix/X0" before the
       file; an abstract name has no owner or rights, so any program on the host network could take it and pose as the X
       server. vcomp takes it first and never listens on it: a connection there is refused at once and
       X11 programs go on to the real socket.
   Not here: drag and drop, the PRIMARY selection (middle-click paste), X11 apps changing the pointer's shape.
   For tests: VCOMP_XWAYLAND_UID (the user Xwayland runs as) and VCOMP_XWAYLAND_DISPLAY (its socket). */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "xwayland-shell-v1-server-protocol.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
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
#include <signal.h>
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
	A_NET_WM_WINDOW_TYPE_DND, A_NET_WM_MOVERESIZE, A_MOTIF_WM_HINTS, A_NET_WM_PING, A_NET_WM_CM_S0,
	A_CLIPBOARD, A_TARGETS, A_TIMESTAMP, A_INCR, A_TEXT, A_VCOMP_SEL, A_VCOMP_TARGETS, A_STEAM_GAME, A_COUNT
};
static const char *const atom_names[A_COUNT] = {
	"WM_PROTOCOLS", "WM_DELETE_WINDOW", "WM_TAKE_FOCUS", "WM_STATE", "WM_CHANGE_STATE", "WL_SURFACE_SERIAL", "WM_S0",
	"UTF8_STRING", "_NET_WM_NAME", "_NET_SUPPORTED", "_NET_SUPPORTING_WM_CHECK", "_NET_ACTIVE_WINDOW", "_NET_WM_STATE",
	"_NET_WM_STATE_FULLSCREEN", "_NET_WM_STATE_MAXIMIZED_VERT", "_NET_WM_STATE_MAXIMIZED_HORZ", "_NET_WM_STATE_HIDDEN",
	"_NET_WM_STATE_FOCUSED", "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_NORMAL", "_NET_WM_WINDOW_TYPE_DIALOG",
	"_NET_WM_WINDOW_TYPE_UTILITY", "_NET_WM_WINDOW_TYPE_SPLASH", "_NET_WM_WINDOW_TYPE_MENU", "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU",
	"_NET_WM_WINDOW_TYPE_POPUP_MENU", "_NET_WM_WINDOW_TYPE_TOOLTIP", "_NET_WM_WINDOW_TYPE_NOTIFICATION", "_NET_WM_WINDOW_TYPE_COMBO",
	"_NET_WM_WINDOW_TYPE_DND", "_NET_WM_MOVERESIZE", "_MOTIF_WM_HINTS", "_NET_WM_PING", "_NET_WM_CM_S0",
	"CLIPBOARD", "TARGETS", "TIMESTAMP", "INCR", "TEXT", "_VCOMP_SELECTION", "_VCOMP_TARGETS", "STEAM_GAME",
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
	int game;                          /* STEAM_GAME: the number of a game, which Steam's overlay writes on its windows */
	int iconic;                        /* told the X server it is minimised */
	int sent_x, sent_y, sent_w, sent_h, sent_valid;   /* the geometry we last configured */
	uint32_t ping_ts;                  /* a _NET_WM_PING is out (its timestamp), 0: none */
};

/* The clipboard. A read: a Wayland app pastes what an X11 app copied (the X app is asked to convert it into our property). */
#define CLIP_MAX (64u << 20)               /* largest clipboard content passed either way */
struct xread {
	struct wl_list link;
	int fd;                            /* the Wayland reader's pipe */
	xcb_atom_t target;
	int latin1;                        /* STRING: made UTF-8 for the reader */
	int started, incr;                 /* asked; it comes in pieces */
	unsigned char *buf;
	size_t n, cap;
	struct wl_event_source *timer;
};
/* A write: an X11 app pastes what a Wayland app copied (the data is read from the Wayland app, then put into its property). */
struct xwrite {
	struct wl_list link;
	struct xwl *x;
	xcb_window_t requestor;
	xcb_atom_t property, target, type;
	xcb_timestamp_t time;
	int latin1;                        /* STRING: the UTF-8 text is made Latin-1 */
	int fd;                            /* our end of the pipe the Wayland app writes into */
	struct wl_event_source *src, *timer;
	unsigned char *buf;
	size_t n, cap;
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
	int abstract_fd;                   /* holds the abstract name X11 programs try first (never listened on) */
	/* the window manager's X connection */
	xcb_connection_t *conn;
	struct wl_event_source *xsrc, *idle;
	xcb_window_t root, check;
	xcb_atom_t atom[A_COUNT];
	struct wl_list xwins;
	int nxwins;
	xcb_window_t focused;              /* the X window we gave the focus to (XCB_NONE: none) */
	/* the clipboard */
	uint8_t xfixes_event;               /* the first XFixes event number */
	struct data_source *clip;           /* the source we hold for an X11 app's clipboard (NULL: none) */
	int targets_wait;                   /* asked the X11 owner for its TARGETS */
	struct wl_list reads, writes;
	size_t max_req;                     /* bytes one property may take in one request */
	int own;                            /* we own CLIPBOARD on the X side (for a Wayland app's clipboard) */
	xcb_timestamp_t own_time;           /* since when */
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

/* Steam's overlay writes the number of the game on every window; Steam's own windows carry 769. */
#define STEAM_ITSELF 769
static void read_game(struct xwl *x, struct xwin *xw)
{
	xcb_get_property_reply_t *r = get_prop(x, xw->id, x->atom[A_STEAM_GAME], XCB_ATOM_CARDINAL, 1);
	uint32_t id = r && r->format == 32 && xcb_get_property_value_length(r) >= 4 ? *(uint32_t *)xcb_get_property_value(r) : 0;
	free(r);
	xw->game = id != 0 && id != STEAM_ITSELF;
}

/* The process of a window's X client (the X server knows it from the connection), 0: not known. */
static int pid_of(struct xwl *x, xcb_window_t id)
{
	xcb_res_client_id_spec_t spec = { .client = id, .mask = XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID };
	xcb_res_query_client_ids_reply_t *r = xcb_res_query_client_ids_reply(x->conn, xcb_res_query_client_ids(x->conn, 1, &spec), NULL);
	int pid = 0;
	if (r) {
		xcb_res_client_id_value_iterator_t it = xcb_res_query_client_ids_ids_iterator(r);
		for (; it.rem; xcb_res_client_id_value_next(&it))
			if ((it.data->spec.mask & XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID) && xcb_res_client_id_value_value_length(it.data) >= 1)
				pid = (int)*xcb_res_client_id_value_value(it.data);
		free(r);
	}
	return pid;
}

/* The app of an X window: its process, then apps.c's rules. "" if it is not an app. */
static void app_of(struct xwl *x, xcb_window_t id, char *out, size_t n)
{
	int pid = pid_of(x, id);
	if (pid <= 0 || apps_process_id(pid, out, n) != 0) out[0] = 0;
	dbg("x11 window 0x%x: process %d, app \"%s\"", id, pid, out);
}

static void read_app(struct xwl *x, struct xwin *xw)
{
	if (xw->app_known) return;
	xw->app_known = 1;
	app_of(x, xw->id, xw->app, sizeof xw->app);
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
	w->scroll_touchpad = 1.0;
	w->x11_or = xw->override_redirect;
	w->own_top = xw->override_redirect || xw->no_decor;
	read_game(x, xw);
	w->game = xw->game && !xw->override_redirect;
	snprintf(w->title, sizeof w->title, "%s", xw->title);
	read_app(x, xw);
	snprintf(w->app_id, sizeof w->app_id, "%s", xw->app);
	int own;                                               /* (only where the dots go: who draws the frame is said by the window itself) */
	double scroll;
	app_file_settings(w->app_id, &own, &scroll, &w->dot_x, &w->dot_y);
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
	window_game_check(w);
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
	if (floating && w->game && nw / k >= w->srv->work.w && nh / k >= w->srv->work.h) {   /* a game picked a screen-filling size */
		window_set_fullscreen(w, 1);
		set_net_state(x, xw);
		return;
	}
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

/* ---- the clipboard ---------------------------------------------------------------------------------------------------- */

/* An X11 app may put its clipboard on vcomp's, and read vcomp's, only while one of its windows is the active one (the
   window has the keyboard: the same rule as for Wayland apps). */
static int is_active_app(struct xwl *x, xcb_window_t id)
{
	struct xwin *fw = x->focused != XCB_NONE ? xwin_find(x, x->focused) : NULL;
	if (!fw) return 0;
	read_app(x, fw);
	char app[64];
	app_of(x, id, app, sizeof app);
	return !strcmp(app, fw->app);
}

/* STRING (Latin-1) to UTF-8. */
static unsigned char *latin1_to_utf8(const unsigned char *p, size_t n, size_t *out_n)
{
	unsigned char *o = malloc(n * 2 + 1);
	if (!o) return NULL;
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (p[i] < 0x80) o[k++] = p[i];
		else { o[k++] = (unsigned char)(0xc0 | p[i] >> 6); o[k++] = (unsigned char)(0x80 | (p[i] & 0x3f)); }
	}
	*out_n = k;
	return o;
}

/* UTF-8 to STRING (Latin-1), in place (it never grows): characters Latin-1 does not have become '?'. */
static size_t utf8_to_latin1(unsigned char *p, size_t n)
{
	size_t k = 0;
	for (size_t i = 0; i < n;) {
		unsigned c = p[i];
		if (c < 0x80) { p[k++] = (unsigned char)c; i++; continue; }
		size_t len = (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3 : (c & 0xf8) == 0xf0 ? 4 : 1;
		unsigned cp = len == 2 && i + 1 < n ? (c & 0x1fu) << 6 | (p[i + 1] & 0x3fu) : 0x100;
		p[k++] = cp < 0x100 ? (unsigned char)cp : '?';
		i += i + len <= n ? len : n - i;
	}
	return k;
}

/* -- X11 to Wayland: the source vcomp holds for an X11 app's clipboard; a Wayland app's paste is read from the X11 app -- */

struct xclip { struct xwl *x; xcb_atom_t atom[SRV_MAX_MIMES]; unsigned char latin1[SRV_MAX_MIMES]; };

static void read_next(struct xwl *x);

static void read_free(struct xread *r)
{
	wl_list_remove(&r->link);
	if (r->timer) wl_event_source_remove(r->timer);
	if (r->fd >= 0) close(r->fd);
	free(r->buf);
	free(r);
}

/* The read at the head of the queue has ended (ok: its data is complete): the data goes to the reader, the next one starts. */
static void read_end(struct xwl *x, int ok)
{
	if (wl_list_empty(&x->reads)) return;
	struct xread *r = wl_container_of(x->reads.next, r, link);
	if (ok && r->latin1) {
		size_t m;
		unsigned char *u = latin1_to_utf8(r->buf, r->n, &m);
		if (u) seat_write_data(x->srv, u, m, r->fd);
		free(u);
	} else if (ok) {
		seat_write_data(x->srv, r->buf, r->n, r->fd);
	}
	read_free(r);
	read_next(x);
}

static int read_timeout(void *data)
{
	dbg("x11 clipboard: the X11 app did not give its data within 5 s");
	read_end(data, 0);
	return 0;
}

/* One read at a time: they all use our one property. */
static void read_next(struct xwl *x)
{
	if (wl_list_empty(&x->reads) || !x->conn) return;
	struct xread *r = wl_container_of(x->reads.next, r, link);
	if (r->started) return;
	r->started = 1;
	r->timer = wl_event_loop_add_timer(x->srv->loop, read_timeout, x);
	if (r->timer) wl_event_source_timer_update(r->timer, 5000);
	xcb_delete_property(x->conn, x->check, x->atom[A_VCOMP_SEL]);
	xcb_convert_selection(x->conn, x->check, x->atom[A_CLIPBOARD], r->target, x->atom[A_VCOMP_SEL], XCB_CURRENT_TIME);
	xflush(x);
}

/* Data is in our property: take it (deleting it tells an app that sends in pieces to send the next one). Returns 1 for an
   empty piece (the end of a transfer in pieces), -1 when something is wrong, 0 otherwise. */
static int read_take(struct xwl *x, struct xread *r)
{
	xcb_get_property_reply_t *p = xcb_get_property_reply(x->conn,
		xcb_get_property(x->conn, 1, x->check, x->atom[A_VCOMP_SEL], XCB_GET_PROPERTY_TYPE_ANY, 0, CLIP_MAX / 4), NULL);
	if (!p) return -1;
	int ret = 0;
	size_t len = (size_t)xcb_get_property_value_length(p);
	if (!r->incr && p->type == x->atom[A_INCR]) {
		r->incr = 1;                               /* the app sends it in pieces, beginning now (we deleted the property) */
	} else if (len == 0) {
		ret = r->incr ? 1 : 0;
	} else if (p->bytes_after || r->n + len > CLIP_MAX) {
		ret = -1;
	} else {
		if (r->n + len > r->cap) {
			size_t cap = r->cap ? r->cap : 65536;
			while (cap < r->n + len) cap *= 2;
			unsigned char *b = realloc(r->buf, cap);
			if (!b) { free(p); return -1; }
			r->buf = b;
			r->cap = cap;
		}
		memcpy(r->buf + r->n, xcb_get_property_value(p), len);
		r->n += len;
	}
	free(p);
	return ret;
}

/* A Wayland app pastes: ask the X11 app for its data in that type (one read at a time, in the order asked). */
static void clip_send(struct data_source *src, const char *mime, int fd)
{
	struct xclip *c = src->ctx;
	struct xwl *x = c->x;
	if (!x || !x->conn || wl_list_length(&x->reads) >= 8) return;
	int i = 0;
	while (i < src->nmime && strcmp(src->mime[i], mime)) i++;
	if (i == src->nmime) return;
	struct xread *r = calloc(1, sizeof *r);
	if (!r) return;
	r->fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
	if (r->fd < 0) { free(r); return; }
	r->target = c->atom[i];
	r->latin1 = c->latin1[i];
	wl_list_insert(x->reads.prev, &r->link);
	read_next(x);
}

static void clip_gone(struct data_source *src)
{
	struct xclip *c = src->ctx;
	if (c->x && c->x->clip == src) c->x->clip = NULL;
	free(c);
}

static void add_mime(struct data_source *src, struct xclip *c, const char *mime, size_t len, xcb_atom_t atom, int latin1)
{
	if (src->nmime >= SRV_MAX_MIMES || len == 0 || len > 255) return;
	for (int i = 0; i < src->nmime; i++) if (strlen(src->mime[i]) == len && !memcmp(src->mime[i], mime, len)) return;
	char *m = strndup(mime, len);
	if (!m) return;
	c->atom[src->nmime] = atom;
	c->latin1[src->nmime] = (unsigned char)latin1;
	src->mime[src->nmime++] = m;
}

/* The X11 app said in which types it has its clipboard: that becomes vcomp's clipboard (text as UTF-8, and every type named
   like a MIME type, such as text/html or image/png, as it is). */
static void got_targets(struct xwl *x, xcb_atom_t prop)
{
	if (prop == XCB_NONE) return;
	xcb_get_property_reply_t *p = xcb_get_property_reply(x->conn, xcb_get_property(x->conn, 1, x->check, prop, XCB_ATOM_ATOM, 0, 256), NULL);
	if (!p) return;
	int n = p->format == 32 ? xcb_get_property_value_length(p) / 4 : 0;
	if (n > 256) n = 256;
	const xcb_atom_t *a = xcb_get_property_value(p);
	struct data_source *src = calloc(1, sizeof *src);
	struct xclip *c = calloc(1, sizeof *c);
	if (!src || !c) { free(src); free(c); free(p); return; }
	src->srv = x->srv;
	src->send = clip_send;
	src->gone = clip_gone;
	src->ctx = c;
	c->x = x;
	int utf8 = 0, latin1 = 0;
	for (int i = 0; i < n; i++) {
		if (a[i] == x->atom[A_UTF8_STRING]) utf8 = 1;
		else if (a[i] == XCB_ATOM_STRING) latin1 = 1;
	}
	static const char utf8_mime[] = "text/plain;charset=utf-8";
	if (utf8 || latin1) add_mime(src, c, utf8_mime, sizeof utf8_mime - 1, utf8 ? x->atom[A_UTF8_STRING] : XCB_ATOM_STRING, !utf8);
	xcb_get_atom_name_cookie_t ck[256];
	for (int i = 0; i < n; i++) ck[i] = xcb_get_atom_name(x->conn, a[i]);
	for (int i = 0; i < n; i++) {
		xcb_get_atom_name_reply_t *r = xcb_get_atom_name_reply(x->conn, ck[i], NULL);
		if (!r) continue;
		const char *name = xcb_get_atom_name_name(r);
		size_t len = (size_t)xcb_get_atom_name_name_length(r);
		if (memchr(name, '/', len)) add_mime(src, c, name, len, a[i], 0);
		free(r);
	}
	if (utf8 || latin1) add_mime(src, c, "text/plain", 10, utf8 ? x->atom[A_UTF8_STRING] : XCB_ATOM_STRING, !utf8);
	free(p);
	if (!src->nmime) { free(src); free(c); return; }
	dbg("x11 clipboard: an X11 app copied (%d types)", src->nmime);
	seat_set_source(x->srv, src);                         /* (the source it replaces is let go of: clip_gone) */
	x->clip = src;
}

/* Who owns CLIPBOARD on the X side changed (XFixes tells us). */
static void on_owner(struct xwl *x, xcb_xfixes_selection_notify_event_t *e)
{
	if (e->selection != x->atom[A_CLIPBOARD]) return;
	if (e->owner == x->check) { x->own_time = e->selection_timestamp; return; }   /* ours (for a Wayland app's clipboard) */
	x->own = 0;
	if (e->owner != XCB_NONE && is_active_app(x, e->owner)) {
		x->targets_wait = 1;
		xcb_convert_selection(x->conn, x->check, x->atom[A_CLIPBOARD], x->atom[A_TARGETS], x->atom[A_VCOMP_TARGETS], e->selection_timestamp);
		xflush(x);
		return;
	}
	/* The X11 app whose clipboard vcomp held gave it up or went away (as when a Wayland app quits), or an X11 app in the
	   background took it: what vcomp held cannot be read any more (it would come from that app). */
	if (x->clip) seat_set_source(x->srv, NULL);
	if (e->owner != XCB_NONE) dbg("x11 clipboard: copied by an X11 app that is not the active one: not taken");
}

/* -- Wayland to X11: vcomp owns CLIPBOARD on the X side and answers an X11 app's paste with a Wayland app's data -- */

struct tgt { xcb_atom_t atom; const char *mime; int latin1; };

/* The X types a Wayland clipboard is offered in: text as UTF8_STRING, TEXT and STRING; every MIME type under its own name. */
static int wayland_targets(struct xwl *x, const struct data_source *sel, struct tgt *t, int max)
{
	int n = 0;
	const char *text = NULL;
	static const char *const pref[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain" };
	for (size_t p = 0; p < sizeof pref / sizeof pref[0] && !text; p++)
		for (int i = 0; i < sel->nmime; i++) if (!strcmp(sel->mime[i], pref[p])) { text = sel->mime[i]; break; }
	if (text) {
		t[n++] = (struct tgt){ x->atom[A_UTF8_STRING], text, 0 };
		t[n++] = (struct tgt){ x->atom[A_TEXT], text, 0 };
		t[n++] = (struct tgt){ XCB_ATOM_STRING, text, 1 };
	}
	xcb_intern_atom_cookie_t ck[SRV_MAX_MIMES];
	int idx[SRV_MAX_MIMES], m = 0;
	for (int i = 0; i < sel->nmime; i++)
		if (strchr(sel->mime[i], '/')) { ck[m] = xcb_intern_atom(x->conn, 0, (uint16_t)strlen(sel->mime[i]), sel->mime[i]); idx[m++] = i; }
	for (int j = 0; j < m; j++) {
		xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(x->conn, ck[j], NULL);
		if (r && n < max) t[n++] = (struct tgt){ r->atom, sel->mime[idx[j]], 0 };
		free(r);
	}
	return n;
}

static void notify_requestor(struct xwl *x, xcb_window_t req, xcb_atom_t target, xcb_atom_t prop, xcb_timestamp_t time)
{
	xcb_selection_notify_event_t ev = { 0 };
	ev.response_type = XCB_SELECTION_NOTIFY;
	ev.time = time;
	ev.requestor = req;
	ev.selection = x->atom[A_CLIPBOARD];
	ev.target = target;
	ev.property = prop;
	xcb_send_event(x->conn, 0, req, XCB_EVENT_MASK_NO_EVENT, (const char *)&ev);
}

static void write_free(struct xwrite *w)
{
	wl_list_remove(&w->link);
	if (w->src) wl_event_source_remove(w->src);
	if (w->timer) wl_event_source_remove(w->timer);
	if (w->fd >= 0) close(w->fd);
	free(w->buf);
	free(w);
}

/* The Wayland app's data is complete (ok) or not coming: the X11 app is given it in its property, or told there is none.
   It is written in one request (no INCR): at most max_req bytes. */
static void write_end(struct xwrite *w, int ok)
{
	struct xwl *x = w->x;
	xcb_atom_t prop = XCB_NONE;
	if (ok && w->latin1) w->n = utf8_to_latin1(w->buf, w->n);
	if (ok && w->n <= x->max_req) {
		xcb_change_property(x->conn, XCB_PROP_MODE_REPLACE, w->requestor, w->property, w->type, 8, (uint32_t)w->n, w->buf);
		prop = w->property;
	} else if (ok) {
		dbg("x11 clipboard: %zu bytes are more than an X11 app can be given at once", w->n);
	}
	notify_requestor(x, w->requestor, w->target, prop, w->time);
	write_free(w);
	xflush(x);
}

static int write_readable(int fd, uint32_t mask, void *data)
{
	(void)mask;
	struct xwrite *w = data;
	for (;;) {
		if (w->n == w->cap) {
			size_t cap = w->cap ? w->cap * 2 : 65536;
			unsigned char *b = realloc(w->buf, cap);
			if (!b) { write_end(w, 0); return 0; }
			w->buf = b;
			w->cap = cap;
		}
		ssize_t r = read(fd, w->buf + w->n, w->cap - w->n);
		if (r > 0) {
			w->n += (size_t)r;
			if (w->n > w->x->max_req) { write_end(w, 1); return 0; }    /* too much: write_end says so and gives none */
			continue;
		}
		if (r < 0 && errno == EINTR) continue;
		if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return 0;
		write_end(w, r == 0);
		return 0;
	}
}

static int write_timeout(void *data)
{
	dbg("x11 clipboard: the Wayland app did not give its data within 5 s");
	write_end(data, 0);
	return 0;
}

/* Get the data from the Wayland clipboard for an X11 app's paste. Returns 0 if it cannot be. */
static int write_start(struct xwl *x, const xcb_selection_request_event_t *e, xcb_atom_t prop, struct data_source *sel, const struct tgt *t)
{
	if (wl_list_length(&x->writes) >= 8 || (!sel->blob && !sel->res)) return 0;
	struct xwrite *w = calloc(1, sizeof *w);
	if (!w) return 0;
	w->x = x;
	w->requestor = e->requestor;
	w->property = prop;
	w->target = e->target;
	w->time = e->time;
	w->latin1 = t->latin1;
	w->type = t->latin1 ? XCB_ATOM_STRING : e->target == x->atom[A_TEXT] ? x->atom[A_UTF8_STRING] : e->target;
	w->fd = -1;
	wl_list_insert(&x->writes, &w->link);
	if (sel->blob) {                                     /* the compositor's own (a screenshot): at hand */
		w->buf = malloc(sel->blob->n ? sel->blob->n : 1);
		if (!w->buf) { write_free(w); return 0; }
		memcpy(w->buf, sel->blob->p, sel->blob->n);
		w->n = sel->blob->n;
		write_end(w, 1);
		return 1;
	}
	int p[2];
	if (pipe2(p, O_CLOEXEC)) { write_free(w); return 0; }
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	wl_data_source_send_send(sel->res, t->mime, p[1]);
	close(p[1]);
	w->fd = p[0];
	w->src = wl_event_loop_add_fd(x->srv->loop, p[0], WL_EVENT_READABLE, write_readable, w);
	w->timer = wl_event_loop_add_timer(x->srv->loop, write_timeout, w);
	if (!w->src || !w->timer) { write_free(w); return 0; }
	wl_event_source_timer_update(w->timer, 5000);
	srv_flush(x->srv);
	return 1;
}

/* An X11 app asks for the clipboard we own: given only to the app whose window is active. Returns 1 when the answer comes
   later (the data is being read from the Wayland app); else 0, with *answer the property answered with or XCB_NONE ("no"). */
static int answer_request(struct xwl *x, const xcb_selection_request_event_t *e, xcb_atom_t prop, xcb_atom_t *answer)
{
	*answer = XCB_NONE;
	struct data_source *sel = x->srv->seat.selection;
	if (e->selection != x->atom[A_CLIPBOARD] || !x->own || !sel || sel == x->clip) return 0;
	if (!is_active_app(x, e->requestor)) { dbg("x11 clipboard: asked for by an X11 app that is not the active one: refused"); return 0; }
	struct tgt t[3 + SRV_MAX_MIMES];
	int n = wayland_targets(x, sel, t, (int)(sizeof t / sizeof t[0]));
	if (e->target == x->atom[A_TARGETS]) {
		xcb_atom_t a[2 + 3 + SRV_MAX_MIMES];
		int k = 0;
		a[k++] = x->atom[A_TARGETS];
		a[k++] = x->atom[A_TIMESTAMP];
		for (int i = 0; i < n; i++) a[k++] = t[i].atom;
		xcb_change_property(x->conn, XCB_PROP_MODE_REPLACE, e->requestor, prop, XCB_ATOM_ATOM, 32, (uint32_t)k, a);
		*answer = prop;
		return 0;
	}
	if (e->target == x->atom[A_TIMESTAMP]) {
		uint32_t ts = x->own_time;
		xcb_change_property(x->conn, XCB_PROP_MODE_REPLACE, e->requestor, prop, XCB_ATOM_INTEGER, 32, 1, &ts);
		*answer = prop;
		return 0;
	}
	for (int i = 0; i < n; i++)
		if (t[i].atom == e->target) return write_start(x, e, prop, sel, &t[i]);
	return 0;
}

static void on_selection_request(struct xwl *x, xcb_selection_request_event_t *e)
{
	xcb_atom_t prop = e->property != XCB_NONE ? e->property : e->target;   /* (very old clients name the property so) */
	xcb_atom_t got;
	if (answer_request(x, e, prop, &got)) return;
	notify_requestor(x, e->requestor, e->target, got, e->time);
	xflush(x);
}

/* An answer to our conversions: the X11 app's TARGETS, or data for a Wayland app's paste. */
static void on_selection_notify(struct xwl *x, xcb_selection_notify_event_t *e)
{
	if (e->requestor != x->check || e->selection != x->atom[A_CLIPBOARD]) return;
	if (e->target == x->atom[A_TARGETS]) {
		if (x->targets_wait) { x->targets_wait = 0; got_targets(x, e->property); }
		return;
	}
	if (wl_list_empty(&x->reads)) return;
	struct xread *r = wl_container_of(x->reads.next, r, link);
	if (!r->started || e->target != r->target) return;
	if (e->property == XCB_NONE) { read_end(x, 0); return; }     /* the app cannot give it in that type */
	int t = read_take(x, r);
	if (t < 0) read_end(x, 0);
	else if (!r->incr) read_end(x, 1);
	else if (r->timer) wl_event_source_timer_update(r->timer, 5000);
}

/* A piece of a transfer in pieces (INCR) is in our property. */
static void on_own_property(struct xwl *x, xcb_property_notify_event_t *e)
{
	if (e->atom != x->atom[A_VCOMP_SEL] || e->state != XCB_PROPERTY_NEW_VALUE || wl_list_empty(&x->reads)) return;
	struct xread *r = wl_container_of(x->reads.next, r, link);
	if (!r->started || !r->incr) return;
	int t = read_take(x, r);
	if (t != 0) read_end(x, t > 0);
	else if (r->timer) wl_event_source_timer_update(r->timer, 5000);
}

static void clipboard_stop(struct xwl *x)
{
	struct xread *r, *rt;
	wl_list_for_each_safe(r, rt, &x->reads, link) read_free(r);
	struct xwrite *w, *wt;
	wl_list_for_each_safe(w, wt, &x->writes, link) write_free(w);
	if (x->clip) {                                        /* the X11 app's clipboard cannot be read any more */
		((struct xclip *)x->clip->ctx)->x = NULL;
		struct data_source *c = x->clip;
		x->clip = NULL;
		if (x->srv->seat.selection == c) seat_set_source(x->srv, NULL);
	}
	x->own = 0;
	x->targets_wait = 0;
}

static void on_property(struct xwl *x, xcb_property_notify_event_t *e)
{
	if (e->window == x->check) { on_own_property(x, e); return; }
	struct xwin *xw = xwin_find(x, e->window);
	if (!xw) return;
	if (e->atom == XCB_ATOM_WM_NAME || e->atom == x->atom[A_NET_WM_NAME]) read_title(x, xw);
	else if (e->atom == x->atom[A_WM_PROTOCOLS]) read_protocols(x, xw);
	else if (e->atom == x->atom[A_STEAM_GAME]) {
		read_game(x, xw);
		if (xw->win && !xw->win->x11_or) {
			xw->win->game = xw->game;
			window_game_check(xw->win);
		}
	}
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
	if (x->xfixes_event && type == x->xfixes_event + XCB_XFIXES_SELECTION_NOTIFY) { on_owner(x, (void *)ev); return; }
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
	case XCB_SELECTION_REQUEST: on_selection_request(x, (void *)ev); break;
	case XCB_SELECTION_NOTIFY: on_selection_notify(x, (void *)ev); break;
	case XCB_SELECTION_CLEAR: {
		xcb_selection_clear_event_t *e = (void *)ev;
		if (e->owner == x->check && e->selection == x->atom[A_CLIPBOARD]) x->own = 0;
		break;
	}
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
		if (x->client) srv_client_destroy(x->srv, x->client);   /* Xwayland without its window manager is no use: it ends */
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
	/* Our own window: the WM check window, and where clipboard conversions are put (its property changes tell us of pieces). */
	x->check = xcb_generate_id(c);
	uint32_t pmask = XCB_EVENT_MASK_PROPERTY_CHANGE;
	xcb_create_window(c, XCB_COPY_FROM_PARENT, x->check, x->root, 0, 0, 10, 10, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
	                  XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &pmask);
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
	/* The clipboard: XFixes tells us whenever CLIPBOARD gets a new owner. */
	const xcb_query_extension_reply_t *fx = xcb_get_extension_data(c, &xcb_xfixes_id);
	if (fv && fx && fx->present) {
		x->xfixes_event = fx->first_event;
		xcb_xfixes_select_selection_input(c, x->check, x->atom[A_CLIPBOARD], XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER |
		                                  XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_WINDOW_DESTROY | XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_CLIENT_CLOSE);
	}
	free(fv);
	uint32_t maxreq = xcb_get_maximum_request_length(c);    /* in 4-byte units (BIG-REQUESTS is used if the server has it) */
	x->max_req = maxreq > 64 ? (size_t)maxreq * 4 - 64 : 0;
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
	xwl_selection_changed(x->srv);                       /* a Wayland app's clipboard is there already: offer it */
	xcb_flush(c);
	handle_events(x);
}

static void wm_stop(struct xwl *x)
{
	struct xwin *xw, *tmp;
	wl_list_for_each_safe(xw, tmp, &x->xwins, link) xwin_free(x, xw);
	clipboard_stop(x);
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

/* Take the abstract name "/tmp/.X11-unix/X<n>" for the display whose socket is `display` (".../X<n>"). */
static int hold_abstract(const char *display)
{
	const char *base = strrchr(display, '/');
	base = base ? base + 1 : display;
	char name[100];
	int n = snprintf(name, sizeof name, "/tmp/.X11-unix/%s", base);
	if (n <= 0 || (size_t)n >= sizeof name) return -1;
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	memcpy(a.sun_path + 1, name, (size_t)n);                /* sun_path[0] = 0: abstract */
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) return -1;
	if (bind(fd, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n))) {
		fprintf(stderr, "vcomp: the abstract name %s is taken by another program: X11 apps on the host network could be "
		                "connected to it instead of the X server\n", name);
		close(fd);
		return -1;
	}
	return fd;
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
	wl_list_init(&x->reads);
	wl_list_init(&x->writes);
	x->abstract_fd = hold_abstract(x->display);
	x->efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	x->global = wl_global_create(s->display, &xwayland_shell_v1_interface, 1, x, shell_bind);
	if (x->efd < 0 || !x->global) {
		if (x->global) wl_global_destroy(x->global);
		if (x->efd >= 0) close(x->efd);
		if (x->abstract_fd >= 0) close(x->abstract_fd);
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
	if (x->abstract_fd >= 0) close(x->abstract_fd);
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
	if (w->game) {                                       /* only the game: Steam goes on, and brings its saves to the cloud */
		int pid = pid_of(x, xw->id);
		fprintf(stderr, "vcomp: ending a game (process %d): asked to close, it did not answer within 20 s\n", pid);
		if (x->conn) { xcb_kill_client(x->conn, xw->id); xflush(x); }
		if (pid > 1 && pid != getpid()) kill(pid, SIGKILL);
		return;
	}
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

/* The Wayland clipboard changed (a Wayland app copied, or the compositor did, or it was emptied): X11 apps are offered it
   (we own CLIPBOARD on the X side), or no longer. */
void xwl_selection_changed(struct srv *s)
{
	struct xwl *x = X(s);
	if (!x || !x->conn) return;
	struct data_source *sel = s->seat.selection;
	if (sel && sel != x->clip) {
		xcb_set_selection_owner(x->conn, x->check, x->atom[A_CLIPBOARD], XCB_CURRENT_TIME);
		x->own = 1;
	} else if (!sel && x->own) {
		xcb_set_selection_owner(x->conn, XCB_NONE, x->atom[A_CLIPBOARD], XCB_CURRENT_TIME);
		x->own = 0;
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
