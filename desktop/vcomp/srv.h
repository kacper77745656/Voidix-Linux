/* The Wayland server inside vcomp (milestone 7, step 4): what the rest of
   vcomp sees of it. Apps connect over a socket, hand over their window
   pictures in shared memory, and get the pointer and the keyboard.

   Supported: wl_compositor (surfaces, frame callbacks, buffer scale),
   wl_shm (ARGB8888 and XRGB8888), wl_output, wl_seat (pointer and keyboard,
   no touch), the clipboard (wl_data_device; only the app that has the
   keyboard focus may set or read it), and xdg-shell (windows and popups).
   Window management (step 5, wm.c): title bars drawn by vcomp, moving,
   resizing, snapping, minimise, maximise, close, Alt+Tab, Alt+F4 and Windows
   key + arrows. Everything is drawn by the GPU (gpu.h, since milestone 8 step 4b). Since step 4c (voidix-desktop 0.10):
   subsurfaces (sub.c; synchronized and desynchronized, stacking order, positions), input regions (wl_region), pictures
   from apps in GPU memory (linux-dmabuf version 3, dmabuf.c) next to shared memory, and a real UK keyboard map (xkb_v1,
   keymap_gb.c). Not supported yet: client-drawn cursors, drag and drop, fractional scale, viewporter. */
#ifndef VCOMP_SRV_H
#define VCOMP_SRV_H
#include <stddef.h>
#include <stdint.h>
#include "draw.h"
#include "region.h"

struct srv;
struct window;
struct gpu;
struct wl_client;

struct srv_output {
	int width, height;      /* physical pixels */
	int scale;              /* whole number: logical = physical / scale */
	int refresh_mhz;        /* 0: unknown */
	int mm_w, mm_h;         /* physical size, millimetres (0: unknown) */
	char name[32];          /* like "eDP-1" */
};

struct srv_hooks {
	void *ctx;
	void (*damage)(void *ctx, struct rect phys);   /* this screen area must be drawn again */
	void (*changed)(void *ctx);                    /* something to show in the test box */
};

/* Start the server and its socket (named in `socket_dir`; NULL: $XDG_RUNTIME_DIR,
   else /run/vcomp). `font_dir` holds Inter-Regular.ttf and Inter-SemiBold.ttf for the title bars
   (NULL: /usr/share/fonts/inter). NULL if it cannot start. */
struct srv *srv_create(const struct srv_output *out, const struct srv_hooks *hooks, const char *socket_dir, const char *font_dir);
void srv_destroy(struct srv *s);
const char *srv_socket_name(const struct srv *s);

int srv_fd(struct srv *s);          /* poll this for readable, then call srv_dispatch */
void srv_dispatch(struct srv *s, int wait_ms);   /* handle what the apps sent (waiting up to wait_ms for it), then flush */
void srv_flush(struct srv *s);      /* send what is queued to the apps */

/* The GPU every picture is drawn with (set once, right after srv_create, before anything is shown). The server keeps GPU
   memory for the apps' pictures, so the GPU must stay open until after srv_destroy. */
void srv_set_gpu(struct srv *s, struct gpu *g);

/* Draw the windows, popups, the shell's panels and the overlays on the GPU's current target (the screen, after gpu_begin),
   above whatever is there (the background). Windows that fade are drawn through a picture off-screen. */
/* Draw windows, popups, panels and overlays; `from`: start at this window (the ones under it are hidden, see srv_cover). */
void srv_render(struct srv *s, struct window *from);
/* The topmost window that hides everything under it in `clip` (see srv.c), or NULL. With `holes`: such a window may still
   show what is under it in up to four small parts of the clip (its round corners), returned there (*nholes of them); the
   caller draws the wallpaper and srv_render_below in those parts first. */
struct window *srv_cover(struct srv *s, struct rect clip, struct rect holes[4], int *nholes);
/* The windows under `upto` (bottom first), not `upto` itself. */
void srv_render_below(struct srv *s, struct window *upto);
/* Include the entire sampled backdrop of every intersecting translucent panel. */
void srv_panel_clips(struct srv *s, struct region *clips);
/* One frame's part `clip` (physical px; the GPU's clip is already set to it): draw_bg (the wallpaper, drawn over the whole
   screen and cut by the GPU's clip) where nothing hides it, then the windows and all above them (srv_render), skipping what a
   window hides (srv_cover, with its corner holes). Returns that window (NULL: none). */
struct window *srv_render_frame(struct srv *s, struct rect clip, void (*draw_bg)(void *ctx), void *ctx);

/* Pictures of the screen for the Snipping app (capture.c). `grab` takes a picture of the whole screen without the windows of
   `skip` (a client; NULL: all windows) and without the pointer: w * h pixels, 4 bytes each (B, G, R, X), top row first, into
   `out`. It returns 0 on success. Without it the Snipping app gets no pictures. */
typedef int (*srv_grab_fn)(void *ctx, struct wl_client *skip, uint32_t *out, int w, int h);
void srv_set_grabber(struct srv *s, srv_grab_fn fn, void *ctx);
/* Screen recording for the Snipping app (capture.c, protocol version 2). The compositor's GPU side (main.c): `import` takes a
   buffer the app made (XRGB8888, one plane; the fd stays the caller's) and returns a handle (NULL: it cannot be used); `drop`
   frees one; `render` draws the screen into it as `grab` does (without the windows of `skip`, with the pointer if `pointer`)
   and returns a fence (a file that becomes readable when the GPU is done), -1 if the drawing is already finished, -2 if it
   failed; `size` says the screen's size and refresh (millihertz) and `period_us` the shortest time between two pictures.
   Without it the app's recordings are stopped at once. */
struct srv_recorder {
	void *(*import)(void *ctx, int fd, int w, int h, unsigned stride, unsigned offset, uint64_t modifier);
	void (*drop)(void *ctx, void *buf);
	int (*render)(void *ctx, void *buf, struct wl_client *skip, int pointer);
	void (*size)(void *ctx, int *w, int *h, int *refresh_mhz);
	long (*period_us)(void *ctx);
};
void srv_set_recorder(struct srv *s, const struct srv_recorder *ops, void *ctx);
/* The screen changed (a picture was shown), or with `pointer_only` only the pointer moved (the display draws it): a recording
   needs a new picture (with `pointer_only`, only one that shows the pointer). */
void srv_record_changed(struct srv *s, int pointer_only);
/* Who may use the protocol: by default the Snipping app (user root, control group apps/snipping). Tests give their own rule. */
void srv_set_capture_policy(struct srv *s, int (*allow)(struct wl_client *c));
/* vinit's launch socket, used to start the Snipping app when Windows + Shift + S is pressed ("" or NULL: do not). Default /run/vinit/apps. */
void srv_set_launch_socket(struct srv *s, const char *path);
/* The windows, popups and panels as a capture sees them: no animations, ghosts or overlays, and none of the windows of `skip`.
   Drawn on the GPU's current target, like srv_render. */
void srv_render_capture(struct srv *s, struct wl_client *skip);

/* Animations (about 0.2 s, a fade plus a small movement). `ms` is the length of every animation, 0 turns
   them off (default 200). srv_tick moves them on and damages what changed, and tells the desktop shell
   what the windows did: call it once in every round of the main loop before drawing. While srv_animating
   is true the next frame should come in about 1/60 s. */
void srv_set_animation_ms(struct srv *s, int ms);
struct look;
void srv_set_look(struct srv *s, const struct look *l);   /* the look file changed (Settings): buttons, corners, maximise style */
void srv_tick(struct srv *s);
/* Apps are pinged every `every_ms` (default 5000); one that has not answered after `stuck_ms` (default 5000) is "not
   responding": its title bar says so, and the close button (or Alt+F4) ends the app instead of asking it. */
void srv_set_ping(struct srv *s, unsigned every_ms, unsigned stuck_ms);
/* Only a program running as this user may bind the shell protocol (the desktop shell); -1: anyone. */
void srv_set_shell_uid(struct srv *s, int uid);
int srv_animating(const struct srv *s);
/* How long until srv_tick must run again even if nothing happens (pings waiting for an answer, an app's 400 ms or 5 s, a
   window being closed): milliseconds, or -1 if only an event can change anything. */
long srv_next_ms(struct srv *s);

/* A picture has just been shown: answer the apps' frame requests. */
void srv_frame_done(struct srv *s, uint32_t time_ms);
int srv_wants_frame(const struct srv *s);   /* apps are waiting for a frame callback */
/* The frame watch (2026-11-14): a window that has waited FRAME_WATCH_MS for its frame callbacks although it is on screen and
   its app is not frozen gets them now, and why it had to wait is written to the log (once per wait). `state` writes a line
   on the compositor's side (damage, page flip) into out; it is called only when a line is written (review 2026-12-06: it
   was made on every turn of the loop). Returns how many surfaces were answered. */
#define FRAME_WATCH_MS 2000
int srv_frame_watch(struct srv *s, uint32_t now, void (*state)(void *ud, char *out, size_t n), void *ud);
long srv_frame_watch_next_ms(struct srv *s, uint32_t now);

/* Input, as libinput reports it. The pointer position is in logical pixels.
   srv_key returns 1 if an app has the keyboard focus (the key went to it). */
void srv_pointer_motion(struct srv *s, double lx, double ly, uint32_t time_ms);
/* Before srv_pointer_motion, for a mouse that says how far it moved (hold.c): dx, dy in logical pixels, ux, uy without
   acceleration, us the time. The pointer would go to x, y. 1: a game has locked it and it stays; 0: it goes to x, y, which are
   changed if it has to stay inside a window. */
int srv_pointer_delta(struct srv *s, double dx, double dy, double ux, double uy, uint64_t us, double *x, double *y);
int srv_pointer_warped(struct srv *s, double *x, double *y);   /* a lock ended and the pointer goes on from here: 1 once */
void srv_pointer_button(struct srv *s, unsigned code, int pressed, uint32_t time_ms);
/* A pinch on the touchpad (gesture.c): scale is how far the fingers are apart compared to its begin. */
void srv_pinch_begin(struct srv *s, int fingers, uint32_t time_ms);
void srv_pinch_update(struct srv *s, double dx, double dy, double scale, double rotation, uint32_t time_ms);
void srv_pinch_end(struct srv *s, int cancelled, uint32_t time_ms);
void srv_pointer_axis(struct srv *s, double h, double v, int wheel, int stop, uint32_t time_ms);   /* stop: 1 vertical, 2 horizontal scrolling ended */
int srv_key(struct srv *s, unsigned code, int pressed, uint32_t time_ms);
int srv_has_keyboard_focus(const struct srv *s);
/* The screen was handed to another program (active = 0) or has come back (1). Going away: the keys that are down
   are released, the apps and the shell lose the keyboard and the pointer, an open menu of the shell is closed.
   Coming back: the window that was active gets the keyboard again and the pointer is looked up afresh. While away
   the caller must not pass on any input. */
void srv_set_active(struct srv *s, int active);
/* Which pointer shape to show now: CUR_ARROW, a double arrow over a window edge, or CUR_NONE in a game (draw.h). */
int srv_cursor_kind(const struct srv *s);

/* The debug log (dbg.c) and the "vcomp: wm ..." lines: normally switched by the file /etc/voidix/vcomp-debug; a test program
   sets it itself, before srv_create. */
void srv_set_debug(int on);

/* For the test box and the tests. */
int srv_window_count(const struct srv *s);
int srv_client_count(const struct srv *s);

#endif
