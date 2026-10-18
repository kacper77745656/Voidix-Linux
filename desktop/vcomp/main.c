/* vcomp: the Voidix compositor. Milestone 7, step 5: the screen, the input,
   the Wayland server and window management. It shows the desktop background,
   the windows apps open (with title bars, which you can move, resize, snap,
   minimise, maximise and close) and a pointer you move with the mouse or
   touchpad.

     vcomp [--test] [--no-box] [--scale N] [--seconds N] [--trace] [--socket-dir DIR] [--font-dir DIR] [--anim-ms N]

   --test     show a status box with what it sees (devices, pointer, keys),
              end when Esc is pressed (and no app has the keyboard) or after
              --seconds (default 300)
   --no-box   with --test: do not draw the status box (the QEMU tests of windows)
   --socket-dir DIR  where the Wayland socket goes (default $XDG_RUNTIME_DIR, else /run/vcomp)
   --font-dir DIR    where Inter-Regular.ttf and Inter-SemiBold.ttf are (default /usr/share/fonts/inter)
   --scale N  whole-number scale (default 2: the panel is 2880 x 1800 and
              the desktop works as 1440 x 900; decided 2026-10-17); only the
              QEMU tests use another value
   --anim-ms N  length of every animation in milliseconds (default 200; 0 turns them off, which the
              QEMU tests of window positions use; longer values let a test look at a half-way picture)
   --trace    print a STATE line when something changed (for the tests)
   SIGUSR1 prints a STATE line; SIGTERM and SIGINT end the program. */
#define _GNU_SOURCE
#include "draw.h"
#include "input.h"
#include "kms.h"
#include "srv.h"
#include <errno.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <time.h>
#include <unistd.h>

struct vcomp {
	struct kms kms;
	struct input input;
	struct srv *srv;
	int scale;
	int lw, lh;                    /* logical size (physical / scale) */
	struct canvas cv;              /* the shadow picture, physical pixels */
	struct sprite cursors[CUR_COUNT];   /* the arrow and the double arrows over window edges */
	int cur_kind;                  /* which of them is shown now */
	double px, py;                 /* pointer, logical */
	unsigned buttons;              /* bit 0 left, 1 right, 2 middle */
	struct rect cursor_rect;       /* where the pointer sprite is drawn now (physical) */
	struct region dmg;

	int test, trace, stress, nobox;
	double paint_ms, show_ms, show_worst_ms;
	int stress_x;
	long deadline_ms;
	struct rect box;               /* the status box (physical); empty when not shown */
	char box_text[16][96];
	int box_lines;
	unsigned long events, keys, presses, frames;
	unsigned last_key;
	int last_key_down;
	double wheel_h, wheel_v;
	int changed, dirty_box;
	long last_trace_ms, fps_ms, last_cb_ms;
	unsigned long fps_frames;
	double fps;
	int quit;
};

static long mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static double mono_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}

/* ---- scene ----------------------------------------------------------- */

static struct rect cursor_box(const struct vcomp *v)
{
	int x = (int)(v->px * v->scale), y = (int)(v->py * v->scale);
	const struct sprite *c = &v->cursors[v->cur_kind];
	return (struct rect){ x - c->hot_x, y - c->hot_y, c->w, c->h };
}

/* The window manager may want another pointer shape (over a window edge). */
static void sync_cursor(struct vcomp *v)
{
	int k = v->srv ? srv_cursor_kind(v->srv) : CUR_ARROW;
	if (k < 0 || k >= CUR_COUNT) k = CUR_ARROW;
	if (k == v->cur_kind) return;
	region_add(&v->dmg, v->cursor_rect);
	v->cur_kind = k;
	v->cursor_rect = cursor_box(v);
	region_add(&v->dmg, v->cursor_rect);
	v->changed = 1;
}

static void paint(struct vcomp *v, struct rect r)
{
	draw_background(&v->cv, r);
	if (v->srv) srv_paint(v->srv, &v->cv, r);
	if (v->box.w > 0 && rect_touch(r, v->box)) {
		int pad = 16;
		draw_fill(&v->cv, v->box, RGB(0x14, 0x23, 0x3a));
		for (int i = 0; i < v->box_lines; i++)
			draw_text16(&v->cv, v->box.x + pad, v->box.y + pad + i * 32, v->box_text[i], RGB(0xe8, 0xea, 0xf0), RGB(0x14, 0x23, 0x3a));
	}
	if (v->stress) {                       /* a box that moves every frame, so every frame really differs */
		struct rect b = { v->stress_x, v->cv.h / 2 - 100, 200, 200 };
		struct rect c = rect_clip(b, v->cv.w, v->cv.h);
		draw_fill(&v->cv, (struct rect){ c.x, c.y, c.w, c.h }, RGB(0x4a, 0x7a, 0xc4));
	}
	draw_sprite(&v->cv, &v->cursors[v->cur_kind], (int)(v->px * v->scale), (int)(v->py * v->scale), r);
}

static const char *mode_name(const struct vcomp *v) { return v->kms.blit_mode ? "copying" : "page flipping"; }

static void state_line(const struct vcomp *v, const char *why)
{
	fprintf(stderr, "STATE %s px=%.2f py=%.2f buttons=%u wheel=%.1f,%.1f keys=%lu lastkey=%u%s events=%lu frames=%lu flips=%lu mode=%s devices=%d fps=%.1f paint=%.2f show=%.2f\n",
		why, v->px, v->py, v->buttons, v->wheel_h, v->wheel_v, v->keys, v->last_key, v->last_key_down ? "d" : "u",
		v->events, v->frames, v->kms.flips, v->kms.blit_mode ? "blit" : "flip", v->input.ndev, v->fps, v->paint_ms, v->show_ms);
}

/* Rebuild the status box text; damage it if the text or size changed. */
static void refresh_box(struct vcomp *v, long now)
{
	char (*L)[96] = v->box_text;
	int n = 0;
	snprintf(L[n++], 96, "vcomp test (milestone 7, step 3)");
	snprintf(L[n++], 96, "%s %dx%d %.1f Hz, scale %d = %dx%d", v->kms.driver, v->kms.width, v->kms.height,
		v->kms.mode.vrefresh ? (double)v->kms.mode.vrefresh : 0.0, v->scale, v->lw, v->lh);
	snprintf(L[n++], 96, "output: %s, %.0f frames/s", mode_name(v), v->fps);
	for (int i = 0; i < v->input.ndev && n < 8; i++) {
		const struct input_device_info *d = &v->input.dev[i];
		if (!d->keyboard && !d->pointer && !d->touch) continue;
		snprintf(L[n++], 96, "%.30s [%s%s%s%s]", d->name, d->keyboard ? "key " : "", d->touchpad ? "touchpad " : d->pointer ? "mouse " : "",
			d->touch ? "touch(off) " : "", "");
	}
	snprintf(L[n++], 96, "wayland: %s, %d apps, %d windows", srv_socket_name(v->srv), srv_client_count(v->srv), srv_window_count(v->srv));
	snprintf(L[n++], 96, "pointer %.1f, %.1f  buttons %c%c%c", v->px, v->py,
		v->buttons & 1 ? 'L' : '-', v->buttons & 2 ? 'R' : '-', v->buttons & 4 ? 'M' : '-');
	snprintf(L[n++], 96, "scroll %.1f, %.1f  last key %u %s", v->wheel_h, v->wheel_v, v->last_key, v->last_key_down ? "down" : "up");
	snprintf(L[n++], 96, "frame: paint %.1f ms, show %.1f ms (worst %.1f)", v->paint_ms, v->show_ms, v->show_worst_ms);
	snprintf(L[n++], 96, "Space: speed test of full-screen frames [%s]", v->stress ? "ON" : "off");
	snprintf(L[n++], 96, "events %lu  Esc ends the test (%lds left)", v->events, (v->deadline_ms - now) / 1000);
	int w = 0;
	for (int i = 0; i < n; i++) if ((int)strlen(L[i]) > w) w = strlen(L[i]);
	struct rect nb = { 32, 32, w * 16 + 32, n * 32 + 32 };
	region_add(&v->dmg, v->box);          /* old size */
	v->box = nb;
	v->box_lines = n;
	region_add(&v->dmg, nb);
	v->dirty_box = 0;
}

/* ---- input ------------------------------------------------------------ */

static void move_to(struct vcomp *v, double x, double y)
{
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x > v->lw - 1) x = v->lw - 1;
	if (y > v->lh - 1) y = v->lh - 1;
	region_add(&v->dmg, v->cursor_rect);
	v->px = x; v->py = y;
	v->cursor_rect = cursor_box(v);
	region_add(&v->dmg, v->cursor_rect);
	v->dirty_box = v->test;
	v->changed = 1;
}

static void on_motion(void *ctx, double dx, double dy)
{
	struct vcomp *v = ctx;
	v->events++;
	move_to(v, v->px + dx, v->py + dy);
	srv_pointer_motion(v->srv, v->px, v->py, (uint32_t)mono_ms());
	sync_cursor(v);
}

static void on_motion_abs(void *ctx, double fx, double fy)
{
	struct vcomp *v = ctx;
	v->events++;
	move_to(v, fx * (v->lw - 1), fy * (v->lh - 1));
	srv_pointer_motion(v->srv, v->px, v->py, (uint32_t)mono_ms());
	sync_cursor(v);
}

static void on_button(void *ctx, unsigned code, int pressed)
{
	struct vcomp *v = ctx;
	unsigned bit = code == BTN_LEFT ? 1 : code == BTN_RIGHT ? 2 : code == BTN_MIDDLE ? 4 : 0;
	v->events++;
	if (pressed) { v->buttons |= bit; v->presses++; } else v->buttons &= ~bit;
	v->dirty_box = v->test;
	v->changed = 1;
	srv_pointer_button(v->srv, code, pressed, (uint32_t)mono_ms());
	sync_cursor(v);
}

static void on_scroll(void *ctx, double h, double vv, int wheel)
{
	struct vcomp *v = ctx;
	(void)wheel;
	v->events++;
	v->wheel_h += h; v->wheel_v += vv;
	v->dirty_box = v->test;
	v->changed = 1;
	srv_pointer_axis(v->srv, h, vv, wheel, (uint32_t)mono_ms());
}

static void on_key(void *ctx, unsigned code, int pressed)
{
	struct vcomp *v = ctx;
	v->events++;
	if (pressed) v->keys++;
	v->last_key = code; v->last_key_down = pressed;
	int to_app = srv_has_keyboard_focus(v->srv);       /* an app has the keyboard: the keys are its own */
	srv_key(v->srv, code, pressed, (uint32_t)mono_ms());
	if (!to_app && pressed && code == KEY_ESC && v->test) v->quit = 1;
	if (!to_app && pressed && code == KEY_SPACE && v->test) { v->stress = !v->stress; v->show_worst_ms = 0; }
	v->dirty_box = v->test;
	v->changed = 1;
}

static void on_devices(void *ctx)
{
	struct vcomp *v = ctx;
	v->dirty_box = v->test;
	v->changed = 1;
}

/* ---- main loop ------------------------------------------------------------ */

static void frame(struct vcomp *v, long now)
{
	if (v->kms.flip_pending) return;
	if (v->stress) {
		v->stress_x = (v->stress_x + 40) % (v->cv.w - 200);
		region_add(&v->dmg, (struct rect){ 0, 0, v->cv.w, v->cv.h });
		v->dirty_box = 1;
	}
	if (v->dirty_box && v->test && !v->nobox) refresh_box(v, now);
	if (!v->dmg.n) return;
	double t0 = mono_us();
	for (int i = 0; i < v->dmg.n; i++) {
		v->dmg.r[i] = rect_clip(v->dmg.r[i], v->cv.w, v->cv.h);
		paint(v, v->dmg.r[i]);
	}
	double t1 = mono_us();
	int r = kms_present(&v->kms, v->cv.pix, &v->dmg);
	if (r == 1) return;
	double t2 = mono_us();
	v->paint_ms = (t1 - t0) / 1000;
	v->show_ms = (t2 - t1) / 1000;
	if (v->show_ms > v->show_worst_ms) v->show_worst_ms = v->show_ms;
	if (!v->frames) fprintf(stderr, "vcomp: first frame: paint %.1f ms, copy and show %.1f ms (whole screen)\n", v->paint_ms, v->show_ms);
	if (r < 0) { fprintf(stderr, "vcomp: the display went away\n"); v->quit = 1; return; }
	region_clear(&v->dmg);
	v->frames++;
	v->fps_frames++;
	srv_frame_done(v->srv, (uint32_t)now);
	v->last_cb_ms = now;
}

static void srv_damaged(void *ctx, struct rect phys)
{
	struct vcomp *v = ctx;
	region_add(&v->dmg, rect_clip(phys, v->cv.w, v->cv.h));
}

static void srv_changed_hook(void *ctx)
{
	struct vcomp *v = ctx;
	v->dirty_box = v->test;
	v->changed = 1;
	sync_cursor(v);
}

int main(int argc, char **argv)
{
	struct vcomp *v = calloc(1, sizeof *v);
	v->scale = 2;
	int seconds = 300;
	const char *socket_dir = NULL, *font_dir = NULL;
	int anim_ms = -1;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--test")) v->test = 1;
		else if (!strcmp(argv[i], "--no-box")) v->nobox = 1;
		else if (!strcmp(argv[i], "--socket-dir") && i + 1 < argc) socket_dir = argv[++i];
		else if (!strcmp(argv[i], "--font-dir") && i + 1 < argc) font_dir = argv[++i];
		else if (!strcmp(argv[i], "--anim-ms") && i + 1 < argc) anim_ms = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--trace")) v->trace = 1;
		else if (!strcmp(argv[i], "--scale") && i + 1 < argc) v->scale = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
		else { fprintf(stderr, "usage: vcomp [--test] [--no-box] [--scale N] [--seconds N] [--trace] [--socket-dir DIR] [--font-dir DIR] [--anim-ms N]\n"); return 2; }
	}
	if (v->scale < 1 || v->scale > 4) { fprintf(stderr, "vcomp: scale must be 1 to 4\n"); return 2; }

	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGTERM); sigaddset(&mask, SIGINT); sigaddset(&mask, SIGUSR1);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	signal(SIGPIPE, SIG_IGN);
	int sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

	if (kms_open(&v->kms, 5000)) { fprintf(stderr, "vcomp: no display\n"); return 1; }
	v->lw = v->kms.width / v->scale;
	v->lh = v->kms.height / v->scale;
	fprintf(stderr, "vcomp: display %s (%s) %dx%d at %u Hz, scale %d: the desktop is %dx%d\n", v->kms.path, v->kms.driver,
		v->kms.width, v->kms.height, v->kms.mode.vrefresh, v->scale, v->lw, v->lh);

	v->cv.w = v->kms.width; v->cv.h = v->kms.height;
	v->cv.pix = calloc((size_t)v->cv.w * v->cv.h, 4);
	double tb = mono_us();
	draw_background(&v->cv, (struct rect){ 0, 0, 1, 1 });        /* works out the whole slant once */
	fprintf(stderr, "vcomp: background worked out in %.0f ms\n", (mono_us() - tb) / 1000);
	for (int k = 0; k < CUR_COUNT; k++) sprite_cursor(&v->cursors[k], v->scale, k);
	v->px = v->lw / 2.0; v->py = v->lh / 2.0;
	v->cursor_rect = cursor_box(v);
	v->deadline_ms = mono_ms() + seconds * 1000L;
	v->dirty_box = v->test;
	region_add(&v->dmg, (struct rect){ 0, 0, v->cv.w, v->cv.h });
	struct srv_output so = { .width = v->kms.width, .height = v->kms.height, .scale = v->scale,
		.refresh_mhz = (int)v->kms.mode.vrefresh * 1000, .mm_w = v->kms.mm_w, .mm_h = v->kms.mm_h };
	snprintf(so.name, sizeof so.name, "%s", v->kms.conn_name);
	struct srv_hooks hooks = { v, srv_damaged, srv_changed_hook };
	v->srv = srv_create(&so, &hooks, socket_dir, font_dir);
	if (!v->srv) { fprintf(stderr, "vcomp: cannot start the Wayland server\n"); kms_close(&v->kms, 1); return 1; }
	if (anim_ms >= 0) srv_set_animation_ms(v->srv, anim_ms);
	fprintf(stderr, "vcomp: Wayland socket %s (in %s)\n", srv_socket_name(v->srv), getenv("XDG_RUNTIME_DIR"));
	if (v->test && !v->nobox) refresh_box(v, mono_ms());
	frame(v, mono_ms());
	fprintf(stderr, "vcomp: first picture shown (%s)\n", mode_name(v));

	static const struct input_handlers h = { on_motion, on_motion_abs, on_button, on_scroll, on_key, on_devices };
	if (input_open(&v->input, &h, v)) { fprintf(stderr, "vcomp: cannot start libinput\n"); kms_close(&v->kms, 1); return 1; }
	fprintf(stderr, "vcomp: input ready, %d devices\n", v->input.ndev);
	v->changed = 1;

	while (!v->quit) {
		long now = mono_ms();
		struct pollfd p[5] = { { v->kms.fd, POLLIN }, { input_fd(&v->input), POLLIN }, { input_watch_fd(&v->input), POLLIN }, { sfd, POLLIN }, { srv_fd(v->srv), POLLIN } };
		int timeout = (v->dmg.n || v->dirty_box || v->stress) && !v->kms.flip_pending ? 0 : v->kms.flip_pending ? 100 : 500;
		int frame_ms = v->kms.mode.vrefresh ? 1000 / (int)v->kms.mode.vrefresh : 16;
		if ((srv_wants_frame(v->srv) || srv_animating(v->srv)) && timeout > frame_ms) timeout = frame_ms;
		poll(p, 5, timeout);
		now = mono_ms();
		if (p[0].revents) kms_events(&v->kms);
		if (p[1].revents) input_dispatch(&v->input);
		if (p[2].revents) input_watch_dispatch(&v->input);
		if (p[4].revents) srv_dispatch(v->srv);
		if (p[3].revents) {
			struct signalfd_siginfo si;
			while (read(sfd, &si, sizeof si) == sizeof si) {
				if (si.ssi_signo == SIGUSR1) state_line(v, "signal");
				else v->quit = 1;
			}
		}
		if (kms_watchdog(&v->kms, now)) v->dirty_box = v->test;
		if (v->test && now >= v->deadline_ms) { fprintf(stderr, "vcomp: test time is over\n"); v->quit = 1; }
		if (now - v->fps_ms >= 1000) {
			v->fps = v->fps_frames * 1000.0 / (now - v->fps_ms);
			v->fps_frames = 0; v->fps_ms = now;
			if (v->test) v->dirty_box = 1;   /* clock and frame rate in the box */
		}
		srv_tick(v->srv);                       /* animations move on (what changed is damaged); the shell hears about the windows */
		frame(v, now);
		if (!v->dmg.n && !v->kms.flip_pending && srv_wants_frame(v->srv) && now - v->last_cb_ms >= frame_ms) {
			srv_frame_done(v->srv, (uint32_t)now);          /* apps waiting for a frame that has nothing to show */
			v->last_cb_ms = now;
		}
		if (v->trace && v->changed && now - v->last_trace_ms >= 100 && !v->dmg.n && !v->kms.flip_pending) {
			state_line(v, "change");
			v->changed = 0;
			v->last_trace_ms = now;
		}
	}
	if (v->trace) state_line(v, "final");
	fprintf(stderr, "vcomp: bye (%lu frames shown)\n", v->frames);
	srv_destroy(v->srv);
	input_close(&v->input);
	kms_close(&v->kms, 1);
	return 0;
}
