/* vcomp: the Voidix compositor. Milestone 7, step 5: the screen, the input,
   the Wayland server and window management. It shows the desktop background,
   the windows apps open (with title bars, which you can move, resize, snap,
   minimise, maximise and close) and a pointer you move with the mouse or
   touchpad.

   Since milestone 8, step 4b, everything is drawn by the GPU (OpenGL ES through EGL on GBM buffers, gpu.c; Mesa's iris
   driver): the background, the windows' pictures, title bars, letters, animations, the shell's panels and the pointer.
   There is no drawing by the CPU any more and no fallback: if the GPU path cannot start, vcomp says why (it is also written
   to /run/vcomp-gpu.log) and ends at once, a clean end that leaves the rescue terminal on the screen.

     vcomp [--test] [--no-box] [--scale N] [--seconds N] [--trace] [--socket-dir DIR] [--font-dir DIR] [--anim-ms N]
           [--power SOCKET] [--ping-ms EVERY STUCK] [--shell-uid N]

   --gpu      accepted and ignored (step 4a had the GPU path only behind this switch).

   --test     show a status box with what it sees (devices, pointer, keys),
              end when Esc is pressed (and no app has the keyboard) or after
              --seconds (default 300)
   --no-box   with --test: do not draw the status box (the QEMU tests of windows)
   --socket-dir DIR  where the Wayland socket goes (default $XDG_RUNTIME_DIR, else /run/vcomp)
   --font-dir DIR    where Inter-Regular.ttf, Inter-SemiBold.ttf and the two italic files are (default /usr/share/fonts/inter)
   --scale N  whole-number scale, 1 to 4. Without it the screen's size decides (scale.h): 2 on the laptop, whose
              2880 x 1800 panel gives a desktop of 1440 x 900 (decided 2026-10-17), 1 on an ordinary monitor
   --anim-ms N  length of every animation in milliseconds (default 200; 0 turns them off, which the
              QEMU tests of window positions use; longer values let a test look at a half-way picture)
   --power SOCKET  vpower's socket for the desktop (default /run/vpower/desktop; "none" for no link): vpower
              gives the screen to this program and takes it back for the rescue terminal and the lock screen
              (link.h). Without vpower the screen is simply taken at start-up.
   --ping-ms EVERY STUCK  how often apps are pinged and how long without an answer is "not responding" (default 5000 5000)
   --shell-uid N  only a program running as this user may be the desktop shell (default 0; -1: anyone, for the tests)
   --trace    print a STATE line when something changed (for the tests)
   SIGUSR1 prints a STATE line; SIGTERM and SIGINT end the program.

   An external screen shows a copy of the laptop's
   picture: found at start and whenever the kernel says something about the display changed (a uevent of subsystem drm),
   set to its own best mode, and given every new laptop picture scaled to fit (the laptop stays as it is; bars where the
   shapes differ), with its own hardware pointer drawn at its size. It is switched off before the screen is handed to the
   lock screen or the rescue terminal (nothing may stay on the TV then) and looked for again when the screen comes back. */
#define _GNU_SOURCE
#include "draw.h"
#include "gpu.h"
#include "input.h"
#include "kms.h"
#include "link.h"
#include "scale.h"
#include "srv.h"
#include <errno.h>
#include <malloc.h>
#include <linux/capability.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/syscall.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include "look.h"
#include "wp_palette.h"

struct vcomp {
	struct kms kms;
	struct gpu gpu;                /* everything is drawn with this */
	int uev_fd;                    /* the kernel's device messages (a screen plugged in or out), -1 if not available */
	struct sprite ext_cursors[CUR_COUNT];   /* the pointer shapes at the external screen's size (made with it) */
	int ext_hwcur;                 /* the external screen shows its own hardware pointer */
	struct gpu_wallpaper background;
	unsigned box_tex, cur_tex[CUR_COUNT];
	int box_tex_dirty;
	struct input input;
	struct link link;              /* the connection to vpower */
	int active;                    /* we have the screen (0: the terminal has it) */
	int failed;                    /* ending because something went wrong (no "bye" to vpower) */
	struct srv *srv;
	int scale;
	int lw, lh;                    /* logical size (physical / scale) */
	struct sprite cursors[CUR_COUNT];   /* the arrow and the double arrows over window edges */
	int cur_kind;                  /* which of them is shown now */
	double px, py;                 /* pointer, logical */
	unsigned buttons;              /* bit 0 left, 1 right, 2 middle */
	struct rect cursor_rect;       /* where the pointer is drawn now (physical) */
	struct region dmg;
	int hwcur;                     /* the display shows the pointer (kms cursor plane): it is not in the picture */
	struct region hist[4];         /* what changed in each of the last frames (newest first), for drawing only part of the screen */
	struct region clips;           /* the parts of the screen the frame being drawn covers (frame_clip; at most FRAME_BOXES) */
	int nhist;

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
	long last_shown_ms;            /* the last picture that reached the screen (the frame watch reports it) */
	int saver;                     /* Power Saver (vpower says): at most 60 frames a second */
	long flip_landed_ms;           /* when the last page flip landed (a screen refresh): the 60-a-second pace counts from it */
	int present_busy;              /* gpu_present said "not now" for the last frame (a page flip still pending) */
	long last_input_ms;                 /* when the user last moved, clicked, scrolled or typed (vpower asks: "idle?") */
	int watch_input;                    /* vpower asked to hear of the next input ("watch-input": the screen is dimmed) */
	unsigned long fps_frames;
	double fps;
	int quit;
	/* the wallpaper (Personalisation, 2026-11-22): LOOK_DIR/look says which, watched with inotify */
	const char *look_dir;
	int look_fd;                   /* inotify on look_dir, -1 if not watching */
	char wp_key[600];              /* what the background texture shows now: the wallpaper id, and for a picture its file's time */
};

static void ext_cursor_place(struct vcomp *v);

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
	if (v->hwcur) { v->cur_kind = k; kms_cursor_shape(&v->kms, k); kms_ext_cursor_shape(&v->kms, k); v->cursor_rect = cursor_box(v); if (v->srv) srv_record_changed(v->srv, 1); return; }
	region_add(&v->dmg, v->cursor_rect);
	v->cur_kind = k;
	v->cursor_rect = cursor_box(v);
	region_add(&v->dmg, v->cursor_rect);
	v->changed = 1;
}

static const char *mode_name(const struct vcomp *v)
{
	return v->kms.blit_mode ? "GPU, mode set every frame" : "GPU, page flipping";
}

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
	snprintf(L[n++], 96, "vcomp test (milestone 8, step 4b: GPU)");
	snprintf(L[n++], 96, "%s %dx%d %.1f Hz, scale %d = %dx%d", v->kms.driver, v->kms.width, v->kms.height,
		v->kms.mode.vrefresh ? (double)v->kms.mode.vrefresh : 0.0, v->scale, v->lw, v->lh);
	snprintf(L[n++], 96, "output: %s, %.0f frames/s", mode_name(v), v->fps);
	snprintf(L[n++], 96, "%.60s", v->gpu.renderer);
	snprintf(L[n++], 96, "%.40s, %.50s", v->gpu.egl_version, v->gpu.version);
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
	v->box_tex_dirty = 1;
}

/* ---- input ------------------------------------------------------------ */

static void move_to(struct vcomp *v, double x, double y)
{
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x > v->lw - 1) x = v->lw - 1;
	if (y > v->lh - 1) y = v->lh - 1;
	v->px = x; v->py = y;
	if (v->hwcur) {                       /* the display moves it: nothing to draw */
		v->cursor_rect = cursor_box(v);
		kms_cursor_move(&v->kms, (int)(v->px * v->scale), (int)(v->py * v->scale));
		ext_cursor_place(v);
		if (v->srv) srv_record_changed(v->srv, 1);
	} else {
		region_add(&v->dmg, v->cursor_rect);
		v->cursor_rect = cursor_box(v);
		region_add(&v->dmg, v->cursor_rect);
	}
	v->dirty_box = v->test;
	v->changed = 1;
}

/* The user did something. While the screen is dimmed vpower waits for the next input (the mouse and touchpad are read here,
   not in vpower): it is told once, and puts the brightness back. */
static void user_input(struct vcomp *v)
{
	v->last_input_ms = mono_ms();
	if (v->watch_input) {
		v->watch_input = 0;
		link_send(&v->link, "input");
	}
}

static void on_motion(void *ctx, double dx, double dy, double ux, double uy, uint64_t us)
{
	struct vcomp *v = ctx;
	if (!v->active) return;
	v->events++;
	user_input(v);
	double x = v->px + dx, y = v->py + dy;
	if (!srv_pointer_delta(v->srv, dx, dy, ux, uy, us, &x, &y)) move_to(v, x, y);   /* (a game may have locked the pointer) */
	srv_pointer_motion(v->srv, v->px, v->py, (uint32_t)mono_ms());
	sync_cursor(v);
}

static void on_motion_abs(void *ctx, double fx, double fy)
{
	struct vcomp *v = ctx;
	if (!v->active) return;
	v->events++;
	user_input(v);
	move_to(v, fx * (v->lw - 1), fy * (v->lh - 1));
	srv_pointer_motion(v->srv, v->px, v->py, (uint32_t)mono_ms());
	sync_cursor(v);
}

static void on_button(void *ctx, unsigned code, int pressed)
{
	struct vcomp *v = ctx;
	unsigned bit = code == BTN_LEFT ? 1 : code == BTN_RIGHT ? 2 : code == BTN_MIDDLE ? 4 : 0;
	if (!v->active) return;
	v->events++;
	user_input(v);
	if (pressed) { v->buttons |= bit; v->presses++; } else v->buttons &= ~bit;
	v->dirty_box = v->test;
	v->changed = 1;
	srv_pointer_button(v->srv, code, pressed, (uint32_t)mono_ms());
	sync_cursor(v);
}

static void on_scroll(void *ctx, double h, double vv, int wheel, int stop)
{
	struct vcomp *v = ctx;
	(void)wheel;
	if (!v->active) return;
	v->events++;
	user_input(v);
	v->wheel_h += h; v->wheel_v += vv;
	v->dirty_box = v->test;
	v->changed = 1;
	srv_pointer_axis(v->srv, h, vv, wheel, stop, (uint32_t)mono_ms());
}

static void on_pinch_begin(void *ctx, int fingers)
{
	struct vcomp *v = ctx;
	if (!v->active) return;
	v->events++;
	user_input(v);
	srv_pinch_begin(v->srv, fingers, (uint32_t)mono_ms());
}

static void on_pinch(void *ctx, double dx, double dy, double scale, double rotation)
{
	struct vcomp *v = ctx;
	if (!v->active) return;
	v->events++;
	user_input(v);
	srv_pinch_update(v->srv, dx, dy, scale, rotation, (uint32_t)mono_ms());
}

static void on_pinch_end(void *ctx, int cancelled)
{
	struct vcomp *v = ctx;
	srv_pinch_end(v->srv, cancelled, (uint32_t)mono_ms());   /* (also while another console is shown: the app must not wait for it) */
}

static void on_key(void *ctx, unsigned code, int pressed)
{
	struct vcomp *v = ctx;
	if (!v->active) return;
	v->events++;
	user_input(v);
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

/* ---- the screen goes to the terminal and comes back --------------------------------------------- */

/* Drop every special right: the screen, the input devices and the socket are open, and nothing else needs one. */
static void drop_everything(void)
{
	prctl(PR_SET_DUMPABLE, 0);
	for (int c = 0; c <= CAP_LAST_CAP + 8; c++) prctl(PR_CAPBSET_DROP, c, 0, 0, 0);
	struct __user_cap_header_struct h = { .version = _LINUX_CAPABILITY_VERSION_3 };
	struct __user_cap_data_struct d[2];
	memset(d, 0, sizeof d);
	if (syscall(SYS_capset, &h, d)) fprintf(stderr, "vcomp: dropping capabilities failed: %s\n", strerror(errno));
	prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
	fprintf(stderr, "vcomp: all special rights given up\n");
}

/* ---- the external screen (mirror) ------------------------------------------------------------------------------------------ */

/* The pointer's place on the external screen: the laptop's pixel scaled into where its picture goes there. */
static void ext_cursor_place(struct vcomp *v)
{
	if (!v->ext_hwcur) return;
	struct rect d = v->gpu.ext_dst;
	double s = v->kms.width > 0 ? (double)d.w / v->kms.width : 1;
	kms_ext_cursor_move(&v->kms, d.x + (int)(v->px * v->scale * s), d.y + (int)(v->py * v->scale * s));
}

static void ext_stop(struct vcomp *v)
{
	if (!v->kms.ext.on && !v->gpu.ext_surf) return;
	kms_ext_cursor_free(&v->kms);
	gpu_ext_close(&v->gpu);
	kms_ext_off(&v->kms);
	for (int k = 0; k < CUR_COUNT; k++) sprite_free(&v->ext_cursors[k]);
	v->ext_hwcur = 0;
}

/* Look at the connectors again: start, stop or change the copy. */
static void ext_check(struct vcomp *v)
{
	if (!v->active) return;                       /* (looked at again when the screen comes back) */
	int r = kms_ext_probe(&v->kms);
	if (r == 0) return;
	if (r < 0) { ext_stop(v); return; }
	gpu_ext_close(&v->gpu);                       /* (a changed screen: its old buffers go) */
	for (int k = 0; k < CUR_COUNT; k++) sprite_free(&v->ext_cursors[k]);
	v->ext_hwcur = 0;
	if (gpu_ext_open(&v->gpu, &v->kms)) { kms_ext_off(&v->kms); return; }
	if (gpu_ext_present(&v->gpu, &v->kms) < 0) { fprintf(stderr, "vcomp: the external screen cannot be shown\n"); ext_stop(v); return; }
	if (v->hwcur) {                               /* the laptop's pointer is not in the picture: the TV needs its own */
		/* (after the first picture: a pointer cannot be put on an output that is not running yet) */
		double s = v->kms.width > 0 ? (double)v->gpu.ext_dst.w / v->kms.width : 1;
		int es = (int)(v->scale * s + 0.5);
		if (es < 1) es = 1;
		for (int k = 0; k < CUR_COUNT; k++) sprite_cursor(&v->ext_cursors[k], es, k);
		v->ext_hwcur = kms_ext_cursor_init(&v->kms, v->ext_cursors, CUR_COUNT) == 0;
		if (v->ext_hwcur) { kms_ext_cursor_shape(&v->kms, v->cur_kind); ext_cursor_place(v); }
	}
}

static void give_up_screen(struct vcomp *v)
{
	if (v->active) {
		/* Whatever is held down is let go, so no app is left thinking a button or a key is pressed. */
		for (unsigned b = 1; b <= 4; b <<= 1)
			if (v->buttons & b) srv_pointer_button(v->srv, b == 1 ? BTN_LEFT : b == 2 ? BTN_RIGHT : BTN_MIDDLE, 0, (uint32_t)mono_ms());
		v->buttons = 0;
		srv_set_active(v->srv, 0);
		ext_stop(v);                          /* the TV goes dark before the lock screen or terminal shows */
		kms_release(&v->kms);
		v->active = 0;
		fprintf(stderr, "vcomp: the screen is handed over\n");
	}
	link_send(&v->link, "released");
}

/* The whole picture again: someone else had the screen, or it was unplugged. */
static void draw_all(struct vcomp *v)
{
	gpu_reset(&v->gpu);
	v->nhist = 0;
	region_add(&v->dmg, (struct rect){ 0, 0, v->kms.width, v->kms.height });
}

/* A screen was plugged in or out. */
static void plug_check(struct vcomp *v)
{
	if (v->active && kms_replugged(&v->kms)) draw_all(v);
	ext_check(v);
}

static void take_screen(struct vcomp *v)
{
	if (!v->active) {
		if (kms_take(&v->kms) < 0) {
			fprintf(stderr, "vcomp: cannot take the screen back: %s\n", strerror(errno));
			link_send(&v->link, "failed");
			return;
		}
		v->active = 1;
		(void)kms_replugged(&v->kms);         /* (only to know: the mode is set again anyway) */
		draw_all(v);
		srv_set_active(v->srv, 1);
		v->changed = 1;
		v->dirty_box = v->test;
		fprintf(stderr, "vcomp: the screen is back\n");
		ext_check(v);                         /* (shows the old picture until the new one is drawn) */
	}
	link_send(&v->link, "taken");
}

static void link_events(struct vcomp *v, long now)
{
	int c;
	while ((c = link_next(&v->link)) != LINK_NONE) {
		if (c == LINK_RELEASE) give_up_screen(v);
		else if (c == LINK_TAKE) take_screen(v);
		else if (c == LINK_IDLE) {
			char b[40];
			snprintf(b, sizeof b, "idle %ld", now > v->last_input_ms ? now - v->last_input_ms : 0L);
			link_send(&v->link, b);
		}
		else if (c == LINK_WATCH_INPUT) v->watch_input = 1;
		else if (c == LINK_SAVER_ON || c == LINK_SAVER_OFF) {
			int on = c == LINK_SAVER_ON;
			if (on != v->saver) fprintf(stderr, "vcomp: Power Saver %s: %s\n", on ? "on" : "off", on ? "at most 60 frames a second" : "every refresh");
			v->saver = on;
		}
		else if (c == LINK_GONE) fprintf(stderr, "vcomp: vpower went away\n");
	}
	/* vpower may restart: connect again and say what we have. */
	if (v->link.fd < 0 && v->link.path[0] && now >= v->link.retry_at_ms) {
		v->link.retry_at_ms = now + 2000;
		if (link_expected(&v->link) && link_connect(&v->link, v->active ? "active" : "released") == 0)
			fprintf(stderr, "vcomp: connected to vpower\n");
	}
}

/* ---- main loop ------------------------------------------------------------ */

/* The status box as a picture in GPU memory. */
static void gpu_make_box(struct vcomp *v)
{
	struct canvas bc = { v->box.w, v->box.h, malloc((size_t)v->box.w * v->box.h * 4) };
	if (!bc.pix) return;
	uint32_t bg = RGB(0x14, 0x23, 0x3a);
	draw_fill(&bc, (struct rect){ 0, 0, bc.w, bc.h }, bg);
	for (int i = 0; i < v->box_lines; i++)
		draw_text16(&bc, 16, 16 + i * 32, v->box_text[i], RGB(0xe8, 0xea, 0xf0), bg);
	if (v->box_tex) gpu_texture_update(v->box_tex, bc.w, bc.h, bc.pix);
	else v->box_tex = gpu_texture_new(bc.w, bc.h, bc.pix);
	v->box_tex_dirty = 0;
	free(bc.pix);
}

/* A picture of the whole screen for the Snipping app (capture.c): the background and the scene without the windows of `skip`,
   drawn into a picture off-screen and read back, so what is on the screen is not touched (no pointer: it is a hardware one). */
static int grab_screen(void *ctx, struct wl_client *skip, uint32_t *out, int w, int h)
{
	struct vcomp *v = ctx;
	struct gpu *g = &v->gpu;
	if (w != v->kms.width || h != v->kms.height) return -1;
	unsigned tex = gpu_picture_new(g, w, h);
	if (!tex) return -1;
	int r = -1;
	if (gpu_target_picture(g, tex, (struct rect){ 0, 0, w, h }) == 0) {
		gpu_wallpaper_draw(g, &v->background, (struct rect){ 0, 0, w, h });
		srv_render_capture(v->srv, skip);
		r = gpu_read_picture(g, w, h, out);
	}
	gpu_target_screen(g);
	gpu_texture_free(tex);
	return r;
}

/* Screen recordings (capture.c): the app's buffers are imported as textures and the screen is drawn into them as for
   grab_screen, with the pointer when asked (it is a hardware one, so it is not in the scene). */
struct rec_target { unsigned tex; void *img; int w, h; };

static void *rec_import(void *ctx, int fd, int w, int h, unsigned stride, unsigned offset, uint64_t modifier)
{
	struct vcomp *v = ctx;
	struct rec_target *t = calloc(1, sizeof *t);
	if (!t) return NULL;
	uint32_t off = offset, st = stride;
	t->tex = gpu_dmabuf_import(&v->gpu, w, h, 0x34325258u /* XRGB8888 */, modifier, 1, &fd, &off, &st, &t->img);
	if (!t->tex) { free(t); return NULL; }
	t->w = w; t->h = h;
	return t;
}

static void rec_drop(void *ctx, void *buf)
{
	struct vcomp *v = ctx;
	struct rec_target *t = buf;
	gpu_dmabuf_free(&v->gpu, t->tex, t->img);
	free(t);
}

static int rec_render(void *ctx, void *buf, struct wl_client *skip, int pointer)
{
	struct vcomp *v = ctx;
	struct gpu *g = &v->gpu;
	struct rec_target *t = buf;
	struct rect all = { 0, 0, t->w, t->h };
	if (t->w != v->kms.width || t->h != v->kms.height) return -2;
	if (gpu_target_picture(g, t->tex, all) != 0) { gpu_target_screen(g); return -2; }
	gpu_wallpaper_draw(g, &v->background, all);
	srv_render_capture(v->srv, skip);
	if (pointer) gpu_draw_texture(g, v->cur_tex[v->cur_kind], cursor_box(v), GPU_STRAIGHT, 1.0f);
	int f = gpu_fence(g);
	gpu_target_screen(g);
	return f;
}

static void rec_size(void *ctx, int *w, int *h, int *refresh_mhz)
{
	struct vcomp *v = ctx;
	const struct drm_mode_modeinfo *m = &v->kms.mode;
	*w = v->kms.width;
	*h = v->kms.height;
	long long px = (long long)m->htotal * m->vtotal;            /* the exact rate (120 Hz may be 119.98) */
	*refresh_mhz = px > 0 && m->clock ? (int)((long long)m->clock * 1000000LL / px) : (int)m->vrefresh * 1000;
}

/* As often as the screen shows a new picture: every refresh, every second one in Power Saver. */
static long rec_period_us(void *ctx)
{
	struct vcomp *v = ctx;
	int w, h, mhz;
	rec_size(v, &w, &h, &mhz);
	if (mhz < 1000) mhz = 60000;
	if (v->saver && mhz > 75000) mhz /= 2;
	return 1000000000L / mhz;
}

static const struct srv_recorder recorder = { rec_import, rec_drop, rec_render, rec_size, rec_period_us };

/* A wallpaper file in memory, ready for the graphics card. Reading it needs no card: at start it runs beside gpu_open. */
struct wp_file {
	char path[600], key[600];      /* the key changes when the picture does */
	int smoke;                     /* this one has few colours: packed, it takes half the graphics memory */
	uint32_t *pix;                 /* NULL: it could not be read */
	int w, h;
	struct wp_index ix;
};

static void wp_pack(struct wp_index *ix, const uint32_t *pix, size_t n)
{
	free(ix->index);
	ix->index = malloc(n * 2);
	ix->colors = ix->index ? wp_palette(pix, n, ix->index, ix->palette) : 0;
}

static void *wp_read(void *arg)
{
	struct wp_file *f = arg;
	f->pix = look_picture_read(f->path, &f->w, &f->h);
	if (!f->pix) return NULL;
	size_t n = (size_t)f->w * f->h;
	for (size_t i = 0; i < n; i++) f->pix[i] &= 0xFFFFFF;   /* as draw_fill_picture gives it */
	if (f->smoke) wp_pack(&f->ix, f->pix, n);
	return NULL;
}

static void wp_drop(struct wp_file *f)
{
	free(f->pix);
	free(f->ix.index);
	f->pix = NULL;
	f->ix.index = NULL;
}

/* Which wallpaper the look wants. */
static void wp_which(struct vcomp *v, const struct look *l, struct wp_file *f)
{
	if (!strcmp(l->wallpaper, "picture")) {
		struct stat st;
		snprintf(f->path, sizeof f->path, "%s/wallpaper", v->look_dir);
		if (stat(f->path, &st) == 0) {
			snprintf(f->key, sizeof f->key, "picture %lld.%09ld %lld", (long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec, (long long)st.st_size);
			return;
		}
	}
	int index = look_wallpaper_kind(l->wallpaper);
	const char *id = look_wallpapers[index < 0 ? 0 : index].id;
	snprintf(f->key, sizeof f->key, "%s", id);
	snprintf(f->path, sizeof f->path, LOOK_ART_DIR "/%s", id);
	f->smoke = !strcmp(id, "smoke");
}

/* Slant is sampled at low resolution. Smoke keeps every pixel in a lossless palette texture. Custom pictures keep the original
   RGBA path, including smooth scaling when needed. `ready`: the file read beforehand (at start), or NULL. */
static void bg_make(struct vcomp *v, int force, struct wp_file *ready)
{
	struct look l;
	look_read(v->look_dir, &l);
	if (v->srv) srv_set_look(v->srv, &l);          /* the windows' dots, corners and maximise style */
	struct wp_file now = { 0 }, *f = &now;
	wp_which(v, &l, f);
	const char *key = now.key;
	if (!force && v->background.texture && !strcmp(key, v->wp_key)) return;
	double t0 = mono_us();
	struct gpu_wallpaper bg = { 0 };
	const char *what = key;
	if (ready && !strcmp(ready->key, key)) f = ready;
	else {
		if (ready) wp_drop(ready);             /* (another one was chosen in this very moment) */
		wp_read(f);
	}
	{
		int w = f->w, h = f->h, pw = f->w, ph = f->h;
		uint32_t *fit = f->pix;
		/* Settings cut it for this screen already: then it goes up as it is, without a second copy of 20 MB (review
		   2026-12-06); a picture made for another screen is cut and made smaller here */
		if (fit && !draw_fill_is_same(pw, ph, v->kms.width, v->kms.height)) {
			fit = draw_fill_picture(f->pix, pw, ph, v->kms.width, v->kms.height, &w, &h);
			free(f->pix);
			f->pix = fit;
			if (fit && f->smoke) wp_pack(&f->ix, fit, (size_t)w * h);
		}
		if (fit) {
			/* (packed pictures are drawn point for point: only when the size is the screen's) */
			bg = gpu_wallpaper_new(&v->gpu, w, h, fit, w == v->kms.width && h == v->kms.height ? &f->ix : NULL);
			gpu_log("gpu: wallpaper: a picture of %dx%d, cut and made %dx%d", pw, ph, w, h);
		} else fprintf(stderr, "vcomp: wallpaper not available: using fallback\n");
		wp_drop(f);
		malloc_trim(0);                                /* the 20 MB back to the system at once */
	}
	if (!bg.texture) {
		int div = 8;
		struct canvas bc = { (v->kms.width + div - 1) / div, (v->kms.height + div - 1) / div, NULL };
		bc.pix = calloc((size_t)bc.w * bc.h, 4);
		if (!bc.pix) { fprintf(stderr, "vcomp: out of memory for the wallpaper\n"); return; }
		draw_background_small(&bc, v->kms.width, v->kms.height);
		bg = gpu_wallpaper_new(&v->gpu, bc.w, bc.h, bc.pix, NULL);
		free(bc.pix);
	}
	if (!bg.texture) { fprintf(stderr, "vcomp: could not upload wallpaper\n"); return; }
	gpu_wallpaper_free(&v->background);
	v->background = bg;
	snprintf(v->wp_key, sizeof v->wp_key, "%s", key);
	region_add(&v->dmg, (struct rect){ 0, 0, v->kms.width, v->kms.height });
	v->nhist = 0;                                  /* every buffer must be drawn whole again */
	fprintf(stderr, "vcomp: wallpaper %s, made in %.0f ms\n", what, (mono_us() - t0) / 1000);
}

/* The look's folder changed (Settings wrote it): the wallpaper may be another one now. */
static void look_event(struct vcomp *v)
{
	char buf[4096];
	while (read(v->look_fd, buf, sizeof buf) > 0) {}
	bg_make(v, 0, NULL);
}

/* The wallpaper over the whole screen (cut by the GPU's clip): what is under every window. */
static void draw_bg(void *ctx)
{
	struct vcomp *v = ctx;
	gpu_wallpaper_draw(&v->gpu, &v->background, (struct rect){ 0, 0, v->kms.width, v->kms.height });
}

/* Each part of the frame (frame_clip) is drawn on its own, everything in it from the wallpaper up, cut to that part. */
static void scene(struct vcomp *v)
{
	struct gpu *g = &v->gpu;
	if (v->box.w > 0 && v->box_tex_dirty) gpu_make_box(v);
	struct rect sr = { v->stress_x, v->kms.height / 2 - 100, 200, 200 }, cr = cursor_box(v);
	for (int i = 0; i < v->clips.n; i++) {
		struct rect c = v->clips.r[i];
		gpu_set_clip(g, c.x, c.y, c.w, c.h);
		gpu_begin(g);
		srv_render_frame(v->srv, c, draw_bg, v);
		if (v->box.w > 0 && v->box_tex && !rect_empty(rect_intersect(v->box, c))) gpu_draw_texture(g, v->box_tex, v->box, GPU_OPAQUE, 1.0f);
		if (v->stress && !rect_empty(rect_intersect(sr, c))) gpu_fill(g, sr, 0x4a7ac4, 1.0f);
		if (!v->hwcur && !rect_empty(rect_intersect(cr, c))) gpu_draw_texture(g, v->cur_tex[v->cur_kind], cr, GPU_STRAIGHT, 1.0f);
	}
}

/* Which parts of the screen this frame must draw: what changed now, plus what changed since the buffer being drawn into was
   last shown (its age). Unknown age, or a buffer older than the history: the whole screen. Up to FRAME_BOXES separate parts
   (desktop review item 8, 2026-12-06: they were joined into one box, so the clock in the top right and a caret in the bottom
   left drew nearly the whole screen); more are joined where that adds the least (region_reduce). Each part is drawn on its
   own (scene), so a part costs a pass over the windows: 4 at most. */
#define FRAME_BOXES 4
static void frame_clip(struct vcomp *v)
{
	struct region now = v->dmg, cl;
	for (int i = 0; i < now.n; i++) now.r[i] = rect_clip(now.r[i], v->kms.width, v->kms.height);
	region_clear(&cl);
	for (int i = 0; i < now.n; i++) region_add(&cl, now.r[i]);  /* (drops what lies off the screen) */
	region_reduce(&cl, FRAME_BOXES);
	now = cl;
	int age = gpu_buffer_age(&v->gpu);
	if (age < 1 || age - 1 > v->nhist) { region_clear(&cl); region_add(&cl, (struct rect){ 0, 0, v->kms.width, v->kms.height }); }
	else for (int i = 0; i < age - 1; i++) region_add_region(&cl, &v->hist[i]);
	region_reduce(&cl, FRAME_BOXES);
	srv_panel_clips(v->srv, &cl);
	v->clips = cl;
	memmove(v->hist + 1, v->hist, sizeof v->hist[0] * 3);    /* remember this frame's change for the buffers after it */
	v->hist[0] = now;
	if (v->nhist < 4) v->nhist++;
}

/* Power Saver. A new picture may go out 1.2 refreshes after the last flip landed (10 ms at
   120 Hz): just after the refresh in between has passed, so it lands on the second refresh after the last one and the picture
   has most of a refresh (about 5 ms) to be drawn by the graphics chip. (First try, 1.5 refreshes = 12 ms: the laptop showed
   39.8 frames a second, every third refresh, 2026-11-15: too little time left to draw.) 0: may draw now; else the ms to wait. */
static long pace_wait(struct vcomp *v, long now)
{
	if (!v->saver || v->kms.mode.vrefresh <= 75 || !v->flip_landed_ms) return 0;
	long gap = 1200 / (long)v->kms.mode.vrefresh;            /* 10 ms at 120 Hz */
	long since = now - v->flip_landed_ms;
	return since >= gap || since < 0 ? 0 : gap - since;
}

/* The pace for frame callbacks to apps with nothing new to show: one refresh, or two in Power Saver. */
/* The compositor's side of a frame-watch line (srv_frame_watch): made only when one is written. */
static void watch_state(void *ud, char *out, size_t n)
{
	struct vcomp *v = ud;
	long now = mono_ms();
	snprintf(out, n, "compositor: damage %d, page flip pending %d, last frame shown %ld ms ago, last callbacks %ld ms ago%s",
		 v->dmg.n, v->kms.flip_pending, v->last_shown_ms ? now - v->last_shown_ms : -1, now - v->last_cb_ms,
		 v->present_busy ? ", present busy" : "");
}

static int frame_period_ms(struct vcomp *v)
{
	int hz = v->kms.mode.vrefresh ? (int)v->kms.mode.vrefresh : 60;
	if (v->saver && hz > 75) hz = (hz + 1) / 2;
	return 1000 / hz;
}

static void frame(struct vcomp *v, long now)
{
	if (v->kms.flip_pending) return;
	if (pace_wait(v, now)) return;
	if (v->stress) {
		v->stress_x = (v->stress_x + 40) % (v->kms.width - 200);
		region_add(&v->dmg, (struct rect){ 0, 0, v->kms.width, v->kms.height });
		v->dirty_box = 1;
	}
	if (v->dirty_box && v->test && !v->nobox) refresh_box(v, now);
	if (!v->dmg.n) return;
	double t0 = mono_us();
	frame_clip(v);
	scene(v);
	double t1 = mono_us();
	int r = gpu_present(&v->gpu, &v->kms);
	v->present_busy = r == 1;
	if (r == 1) return;
	double t2 = mono_us();
	v->paint_ms = (t1 - t0) / 1000;
	v->show_ms = (t2 - t1) / 1000;
	if (v->show_ms > v->show_worst_ms) v->show_worst_ms = v->show_ms;
	if (!v->frames) fprintf(stderr, "vcomp: first frame: draw %.1f ms, show %.1f ms (whole screen)\n", v->paint_ms, v->show_ms);
	if (r < 0) { fprintf(stderr, "vcomp: the display went away\n"); v->quit = 1; v->failed = 1; return; }
	if (v->kms.ext.on && gpu_ext_present(&v->gpu, &v->kms) < 0) {   /* the copy (or as soon as its last flip landed) */
		fprintf(stderr, "vcomp: the external screen stopped taking pictures: switched off until it is plugged in again\n");
		ext_stop(v);
	}
	region_clear(&v->dmg);
	srv_record_changed(v->srv, 0);                   /* a recording going on takes a picture in the next round */
	v->last_shown_ms = now;
	v->frames++;
	v->fps_frames++;
	srv_frame_done(v->srv, (uint32_t)now);
	v->last_cb_ms = now;
}

static void srv_damaged(void *ctx, struct rect phys)
{
	struct vcomp *v = ctx;
	region_add(&v->dmg, rect_clip(phys, v->kms.width, v->kms.height));
}

static void srv_changed_hook(void *ctx)
{
	struct vcomp *v = ctx;
	double x, y;
	v->dirty_box = v->test;
	v->changed = 1;
	if (srv_pointer_warped(v->srv, &x, &y)) move_to(v, x, y);
	sync_cursor(v);
}

int main(int argc, char **argv)
{
	struct vcomp *v = calloc(1, sizeof *v);
	v->uev_fd = -1;
	v->look_dir = LOOK_DIR;
	v->look_fd = -1;
	int seconds = 300;
	const char *socket_dir = NULL, *font_dir = NULL;
	int anim_ms = -1;
	const char *power_path = "/run/vpower/desktop";
	unsigned ping_every = 5000, ping_stuck = 5000;
	int shell_uid = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--test")) v->test = 1;
		else if (!strcmp(argv[i], "--gpu")) { /* the GPU is the only way now */ }
		else if (!strcmp(argv[i], "--no-box")) v->nobox = 1;
		else if (!strcmp(argv[i], "--socket-dir") && i + 1 < argc) socket_dir = argv[++i];
		else if (!strcmp(argv[i], "--font-dir") && i + 1 < argc) font_dir = argv[++i];
		else if (!strcmp(argv[i], "--anim-ms") && i + 1 < argc) anim_ms = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--power") && i + 1 < argc) power_path = argv[++i];
		else if (!strcmp(argv[i], "--ping-ms") && i + 2 < argc) { ping_every = (unsigned)atoi(argv[i + 1]); ping_stuck = (unsigned)atoi(argv[i + 2]); i += 2; }
		else if (!strcmp(argv[i], "--shell-uid") && i + 1 < argc) shell_uid = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--trace")) v->trace = 1;
		else if (!strcmp(argv[i], "--scale") && i + 1 < argc) {
			v->scale = atoi(argv[++i]);
			if (v->scale < 1 || v->scale > 4) { fprintf(stderr, "vcomp: scale must be 1 to 4\n"); return 2; }
		}
		else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--look-dir") && i + 1 < argc) v->look_dir = argv[++i];
		else { fprintf(stderr, "usage: vcomp [--test] [--no-box] [--scale N] [--seconds N] [--trace] [--socket-dir DIR] [--font-dir DIR] [--anim-ms N] [--power SOCKET] [--ping-ms EVERY STUCK] [--shell-uid N] [--look-dir DIR]\n"); return 2; }
	}

	sigset_t mask;
	sigemptyset(&mask);
	sigaddset(&mask, SIGTERM); sigaddset(&mask, SIGINT); sigaddset(&mask, SIGUSR1);
	sigprocmask(SIG_BLOCK, &mask, NULL);
	signal(SIGPIPE, SIG_IGN);
	int sfd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

	/* The wallpaper is read while the graphics card starts: together they took 0.18 s, one beside the other 0.11 s. */
	static struct wp_file first;
	pthread_t reader;
	int reading;
	{
		struct look l;
		look_read(v->look_dir, &l);
		wp_which(v, &l, &first);
		reading = !pthread_create(&reader, NULL, wp_read, &first);
	}

	/* With vpower around, the terminal has the screen until vpower gives it to us. */
	link_init(&v->link, power_path);
	v->active = 1;
	if (link_expected(&v->link)) {
		for (long until = mono_ms() + 3000; link_connect(&v->link, "starting") && mono_ms() < until;) usleep(10000);
		/* vpower decides when: after the terminal let go of the screen, or after an unlock. Wait as long as vpower is
		   there (a stopped desktop is started again while the screen is locked). */
		int got = v->link.fd < 0;
		while (!got && v->link.fd >= 0) {
			struct pollfd pf[2] = { { v->link.fd, POLLIN, 0 }, { sfd, POLLIN, 0 } };
			poll(pf, 2, 500);
			if (pf[1].revents) { fprintf(stderr, "vcomp: told to stop before the screen was given over\n"); link_send(&v->link, "bye"); return 0; }
			for (int c; (c = link_next(&v->link)) != LINK_NONE;) if (c == LINK_TAKE) got = 1;
		}
		if (!got || v->link.fd < 0) fprintf(stderr, "vcomp: vpower went away: taking the screen\n");
		else fprintf(stderr, "vcomp: vpower gave the screen over\n");
	}
	/* vpower gives up on a desktop that has not taken the screen after 10 s, from the USB stick after 90 s. */
	if (kms_open(&v->kms, access("/run/live/stick", F_OK) ? 8000 : 40000)) { fprintf(stderr, "vcomp: no display\n"); v->failed = 1; return 1; }
	if (!v->scale) v->scale = scale_for(v->kms.width, v->kms.height, v->kms.mm_w, v->kms.mm_h);
	v->lw = v->kms.width / v->scale;
	v->lh = v->kms.height / v->scale;
	fprintf(stderr, "vcomp: display %s (%s) %dx%d at %u Hz, %dx%d mm, scale %d: the desktop is %dx%d\n", v->kms.path, v->kms.driver,
		v->kms.width, v->kms.height, v->kms.mode.vrefresh, v->kms.mm_w, v->kms.mm_h, v->scale, v->lw, v->lh);

	/* The GPU path comes first and is not optional: with the GPU the pictures below are made, without it there is no desktop. */
	char err[256];
	if (gpu_open(&v->gpu, &v->kms, err, sizeof err)) {
		fprintf(stderr, "vcomp: the GPU path cannot start: %s (see /run/vcomp-gpu.log)\n", err);
		link_send(&v->link, "bye");                  /* an ending on purpose, not a crash */
		kms_close(&v->kms);
		return 1;
	}
	/* the background: the wallpaper of the look (Mountains unless Settings chose another), watched for changes */
	mkdir(v->look_dir, 0755);
	v->look_fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (v->look_fd >= 0 && inotify_add_watch(v->look_fd, v->look_dir, IN_MOVED_TO | IN_CLOSE_WRITE) < 0) {
		fprintf(stderr, "vcomp: cannot watch %s (%s): a new wallpaper shows after a restart\n", v->look_dir, strerror(errno));
		close(v->look_fd);
		v->look_fd = -1;
	}
	if (reading) pthread_join(reader, NULL);
	bg_make(v, 1, reading ? &first : NULL);
	for (int k = 0; k < CUR_COUNT; k++) {
		sprite_cursor(&v->cursors[k], v->scale, k);
		v->cur_tex[k] = gpu_texture_new(v->cursors[k].w, v->cursors[k].h, v->cursors[k].argb);
	}
	gpu_log("gpu: pictures uploaded (wallpaper %s, %d pointer shapes)", v->wp_key, CUR_COUNT);
	v->px = v->lw / 2.0; v->py = v->lh / 2.0;
	v->cursor_rect = cursor_box(v);
	v->hwcur = kms_cursor_init(&v->kms, v->cursors, CUR_COUNT) == 0;
	if (v->hwcur) kms_cursor_move(&v->kms, (int)(v->px * v->scale), (int)(v->py * v->scale));
	v->deadline_ms = mono_ms() + seconds * 1000L;
	v->last_input_ms = mono_ms();
	v->dirty_box = v->test;
	region_add(&v->dmg, (struct rect){ 0, 0, v->kms.width, v->kms.height });
	struct srv_output so = { .width = v->kms.width, .height = v->kms.height, .scale = v->scale,
		.refresh_mhz = (int)v->kms.mode.vrefresh * 1000, .mm_w = v->kms.mm_w, .mm_h = v->kms.mm_h };
	snprintf(so.name, sizeof so.name, "%s", v->kms.conn_name);
	struct srv_hooks hooks = { v, srv_damaged, srv_changed_hook };
	v->srv = srv_create(&so, &hooks, socket_dir, font_dir);
	if (!v->srv) { fprintf(stderr, "vcomp: cannot start the Wayland server\n"); v->failed = 1; gpu_close(&v->gpu, &v->kms, 0); kms_close(&v->kms); return 1; }
	srv_set_gpu(v->srv, &v->gpu);
	{
		struct look l;
		look_read(v->look_dir, &l);
		srv_set_look(v->srv, &l);
	}
	srv_set_grabber(v->srv, grab_screen, v);
	srv_set_recorder(v->srv, &recorder, v);
	if (anim_ms >= 0) srv_set_animation_ms(v->srv, anim_ms);
	srv_set_ping(v->srv, ping_every, ping_stuck);
	srv_set_shell_uid(v->srv, shell_uid);
	fprintf(stderr, "vcomp: Wayland socket %s (in %s)\n", srv_socket_name(v->srv), getenv("XDG_RUNTIME_DIR"));
	if (v->test && !v->nobox) refresh_box(v, mono_ms());
	frame(v, mono_ms());
	fprintf(stderr, "vcomp: first picture shown (%s)\n", mode_name(v));
	v->uev_fd = kms_uevent_open();                /* (before the special rights go) */
	if (v->uev_fd < 0) fprintf(stderr, "vcomp: no device messages (%s): a TV plugged in later is not noticed\n", strerror(errno));

	static const struct input_handlers h = { on_motion, on_motion_abs, on_button, on_scroll, on_pinch_begin, on_pinch, on_pinch_end, on_key, on_devices };
	if (input_open(&v->input, &h, v)) { fprintf(stderr, "vcomp: cannot start libinput\n"); v->failed = 1; srv_destroy(v->srv); gpu_close(&v->gpu, &v->kms, 1); kms_close(&v->kms); return 1; }
	fprintf(stderr, "vcomp: input ready, %d devices\n", v->input.ndev);
	v->changed = 1;
	link_send(&v->link, "taken");
	ext_check(v);                                 /* (a TV that is plugged in: after the pointer works) */
	drop_everything();

	while (!v->quit) {
		long now = mono_ms();
		struct pollfd p[8] = { { v->kms.fd, POLLIN }, { input_fd(&v->input), POLLIN }, { input_watch_fd(&v->input), POLLIN }, { sfd, POLLIN }, { srv_fd(v->srv), POLLIN },
				       { v->link.fd, POLLIN }, { v->uev_fd, POLLIN }, { v->look_fd, POLLIN } };
		/* No wake-ups when nothing is going on: only what is pending sets a time limit. */
		int timeout = (v->dmg.n || v->dirty_box || v->stress) && !v->kms.flip_pending ? (int)pace_wait(v, now) : v->kms.flip_pending ? 100 : -1;
		if (!v->active) timeout = -1;
		long sn = srv_next_ms(v->srv);
		if (sn >= 0 && (timeout < 0 || sn < timeout)) timeout = (int)sn;
		if (v->link.fd < 0 && v->link.path[0] && link_expected(&v->link) && (timeout < 0 || timeout > 2000)) timeout = 2000;   /* vpower back? */
		if (v->test && (timeout < 0 || timeout > 500)) timeout = 500;                       /* the test box shows a clock */
		int frame_ms = frame_period_ms(v);
		if (v->active && (srv_wants_frame(v->srv) || srv_animating(v->srv)) && (timeout < 0 || timeout > frame_ms)) timeout = frame_ms;
		if (v->kms.ext.flip_pending && (timeout < 0 || timeout > 100)) timeout = 100;   /* (its watchdog) */
		poll(p, 8, timeout);
		now = mono_ms();
		link_events(v, now);
		if (p[0].revents && kms_events(&v->kms)) { gpu_flip_landed(&v->gpu); v->flip_landed_ms = now; }
		if (v->kms.ext.landed) { v->kms.ext.landed = 0; gpu_ext_flip_landed(&v->gpu, &v->kms); }
		if (p[6].revents && kms_uevent_drm(v->uev_fd)) plug_check(v);
		if (p[7].revents) look_event(v);            /* (read even without the screen: the event must not stay pending) */
		if (p[1].revents) input_dispatch(&v->input);
		if (p[2].revents) input_watch_dispatch(&v->input);
		if (p[4].revents) srv_dispatch(v->srv, 0);
		if (p[3].revents) {
			struct signalfd_siginfo si;
			while (read(sfd, &si, sizeof si) == sizeof si) {
				if (si.ssi_signo == SIGUSR1) state_line(v, "signal");
				else v->quit = 1;
			}
		}
		if (kms_watchdog(&v->kms, now)) v->dirty_box = v->test;
		if (kms_ext_watchdog(&v->kms, now) && v->active) gpu_ext_present(&v->gpu, &v->kms);
		if (v->test && now >= v->deadline_ms) { fprintf(stderr, "vcomp: test time is over\n"); v->quit = 1; }
		if (now - v->fps_ms >= 1000) {
			v->fps = v->fps_frames * 1000.0 / (now - v->fps_ms);
			v->fps_frames = 0; v->fps_ms = now;
			if (v->test) v->dirty_box = 1;   /* clock and frame rate in the box */
		}
		srv_tick(v->srv);                       /* animations move on (what changed is damaged); the shell hears about the windows */
		if (v->active) frame(v, now);
		if (v->active && !v->dmg.n && !v->kms.flip_pending && srv_wants_frame(v->srv) && now - v->last_cb_ms >= frame_ms) {
			srv_frame_done(v->srv, (uint32_t)now);          /* apps waiting for a frame that has nothing to show */
			v->last_cb_ms = now;
		}
		if (v->active) srv_frame_watch(v->srv, (uint32_t)now, watch_state, v);   /* (srv.c): windows that wait too long for their frame callbacks */
		if (v->trace && v->changed && now - v->last_trace_ms >= 100 && !v->dmg.n && !v->kms.flip_pending) {
			state_line(v, "change");
			v->changed = 0;
			v->last_trace_ms = now;
		}
	}
	if (v->trace) state_line(v, "final");
	fprintf(stderr, "vcomp: bye (%lu frames shown)\n", v->frames);
	if (!v->failed) link_send(&v->link, "bye");                 /* an ending on purpose, not a crash */
	srv_destroy(v->srv);
	input_close(&v->input);
	ext_stop(v);                                     /* the TV goes dark (the laptop keeps its last picture) */
	if (v->uev_fd >= 0) close(v->uev_fd);
	gpu_wallpaper_free(&v->background);
	gpu_close(&v->gpu, &v->kms, v->active);          /* the picture stays on screen for the next program (only if we had the screen) */
	kms_close(&v->kms);
	return v->failed ? 1 : 0;
}
