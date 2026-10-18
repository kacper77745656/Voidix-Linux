/* shelltest: a stand-in for the desktop shell, to test vcomp's side of voidix-shell-v1 (milestone 7, step 6).
   It binds voidix_shell, makes panels (plain coloured rectangles with transparent rounded corners) when it is
   told to, and prints everything the compositor tells it: lines starting with "SHELL:", which the bench reads.
   Commands come as lines on stdin (the bench writes them into a FIFO):

     panel NAME LAYER W H COLOR X Y R   make a panel of logical size W x H, colour rrggbb, corner radius R, at X, Y (not shown yet)
     show NAME EFFECT                  EFFECT: fade, rise or drop
     hide NAME EFFECT
     move NAME X Y ANIMATE             set_position + commit (ANIMATE 0 or 1)
     grab NAME | ungrab NAME
     reserve N                         set_reserved (logical pixels at the bottom)
     activate ID | minimize ID | close ID
     destroy NAME                      destroy the panel and its surface
     quit */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "voidix-shell-v1-client-protocol.h"

#define MAXP 8

struct panel {
	char name[16];
	struct wl_surface *surf;
	struct voidix_panel *p;
	struct wl_buffer *buf;
	int used;
};

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct voidix_shell *shell;
static struct panel panels[MAXP];
static int scale = 1, quit;

static struct panel *by_name(const char *n)
{
	for (int i = 0; i < MAXP; i++) if (panels[i].used && !strcmp(panels[i].name, n)) return &panels[i];
	return NULL;
}

static const char *name_of(struct wl_surface *s)
{
	for (int i = 0; i < MAXP; i++) if (panels[i].used && panels[i].surf == s) return panels[i].name;
	return "?";
}

#define SAY(...) do { printf("SHELL: " __VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

/* ---- voidix_shell events ---------------------------------------------------------------------- */

static void on_output(void *d, struct voidix_shell *s, uint32_t w, uint32_t h, uint32_t sc)
{ (void)d; (void)s; scale = (int)sc; SAY("output %ux%u scale %u", w, h, sc); }
static void on_window(void *d, struct voidix_shell *s, uint32_t id, const char *app, const char *title, uint32_t flags)
{ (void)d; (void)s; SAY("window %u app=\"%s\" title=\"%s\" flags=%u", id, app, title, flags); }
static void on_closed(void *d, struct voidix_shell *s, uint32_t id) { (void)d; (void)s; SAY("closed %u", id); }
static void on_fullscreen(void *d, struct voidix_shell *s, uint32_t a) { (void)d; (void)s; SAY("fullscreen %u", a); }
static void on_super(void *d, struct voidix_shell *s) { (void)d; (void)s; SAY("super"); }
static const struct voidix_shell_listener shell_listener = { on_output, on_window, on_closed, on_fullscreen, on_super };

static void on_dismissed(void *d, struct voidix_panel *p) { (void)p; SAY("dismissed %s", ((struct panel *)d)->name); }
static const struct voidix_panel_listener panel_listener = { on_dismissed };

/* ---- seat -------------------------------------------------------------------------------------- */

static void p_enter(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{ (void)d; (void)p; (void)ser; SAY("ptr enter %s %.0f %.0f", name_of(s), wl_fixed_to_double(x), wl_fixed_to_double(y)); }
static void p_leave(void *d, struct wl_pointer *p, uint32_t ser, struct wl_surface *s) { (void)d; (void)p; (void)ser; SAY("ptr leave %s", name_of(s)); }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; }
static void p_button(void *d, struct wl_pointer *p, uint32_t ser, uint32_t t, uint32_t b, uint32_t st)
{ (void)d; (void)p; (void)ser; (void)t; SAY("ptr button %u %u", b, st); }
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void p_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; }
static void p_axis_source(void *d, struct wl_pointer *p, uint32_t s) { (void)d; (void)p; (void)s; }
static void p_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) { (void)d; (void)p; (void)t; (void)a; }
static void p_axis_discrete(void *d, struct wl_pointer *p, uint32_t a, int32_t v) { (void)d; (void)p; (void)a; (void)v; }
static const struct wl_pointer_listener ptr_listener = { p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_axis_source, p_axis_stop, p_axis_discrete };

static void k_keymap(void *d, struct wl_keyboard *k, uint32_t f, int fd, uint32_t sz) { (void)d; (void)k; (void)f; (void)sz; close(fd); }
static void k_enter(void *d, struct wl_keyboard *k, uint32_t ser, struct wl_surface *s, struct wl_array *keys) { (void)d; (void)k; (void)ser; (void)keys; SAY("kb enter %s", name_of(s)); }
static void k_leave(void *d, struct wl_keyboard *k, uint32_t ser, struct wl_surface *s) { (void)d; (void)k; (void)ser; SAY("kb leave %s", name_of(s)); }
static void k_key(void *d, struct wl_keyboard *k, uint32_t ser, uint32_t t, uint32_t key, uint32_t st) { (void)d; (void)k; (void)ser; (void)t; SAY("key %u %u", key, st); }
static void k_mods(void *d, struct wl_keyboard *k, uint32_t ser, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)ser; (void)a; (void)b; (void)c; (void)g; }
static void k_repeat(void *d, struct wl_keyboard *k, int32_t r, int32_t dl) { (void)d; (void)k; (void)r; (void)dl; }
static const struct wl_keyboard_listener kb_listener = { k_keymap, k_enter, k_leave, k_key, k_mods, k_repeat };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps)
{
	(void)d;
	if (caps & WL_SEAT_CAPABILITY_POINTER) wl_pointer_add_listener(wl_seat_get_pointer(s), &ptr_listener, NULL);
	if (caps & WL_SEAT_CAPABILITY_KEYBOARD) wl_keyboard_add_listener(wl_seat_get_keyboard(s), &kb_listener, NULL);
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	(void)d;
	if (!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "wl_seat")) { seat = wl_registry_bind(r, name, &wl_seat_interface, ver < 5 ? ver : 5); wl_seat_add_listener(seat, &seat_listener, NULL); }
	else if (!strcmp(iface, "voidix_shell")) { shell = wl_registry_bind(r, name, &voidix_shell_interface, 1); voidix_shell_add_listener(shell, &shell_listener, NULL); }
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* ---- panels --------------------------------------------------------------------------------------- */

static struct wl_buffer *make_picture(int w, int h, uint32_t rgb, int radius)
{
	int bw = w * scale, bh = h * scale, R = radius * scale;
	size_t size = (size_t)bw * bh * 4;
	int fd = memfd_create("shelltest", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size)) { perror("memfd"); exit(2); }
	uint32_t *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) { perror("mmap"); exit(2); }
	for (int y = 0; y < bh; y++)
		for (int x = 0; x < bw; x++) {
			int inside = 1;
			int cx = x < R ? R - 1 - x : x >= bw - R ? x - (bw - R) : -1;
			int cy = y < R ? R - 1 - y : y >= bh - R ? y - (bh - R) : -1;
			if (cx >= 0 && cy >= 0 && R > 0) inside = (cx + 0.5) * (cx + 0.5) + (cy + 0.5) * (cy + 0.5) <= (double)R * R;
			p[y * bw + x] = inside ? 0xff000000u | rgb : 0;       /* premultiplied: transparent is all zero */
		}
	munmap(p, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, bw, bh, bw * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return b;
}

static void cmd_panel(char **a, int n)
{
	if (n < 9) return;
	struct panel *p = NULL;
	for (int i = 0; i < MAXP && !p; i++) if (!panels[i].used) p = &panels[i];
	if (!p) return;
	memset(p, 0, sizeof *p);
	snprintf(p->name, sizeof p->name, "%s", a[1]);
	int layer = atoi(a[2]), w = atoi(a[3]), h = atoi(a[4]), x = atoi(a[6]), y = atoi(a[7]), r = atoi(a[8]);
	uint32_t rgb = (uint32_t)strtoul(a[5], NULL, 16);
	p->surf = wl_compositor_create_surface(comp);
	p->p = voidix_shell_get_panel(shell, p->surf, (uint32_t)layer);
	voidix_panel_add_listener(p->p, &panel_listener, p);
	p->buf = make_picture(w, h, rgb, r);
	wl_surface_set_buffer_scale(p->surf, scale);
	voidix_panel_set_position(p->p, x, y, 0);
	wl_surface_attach(p->surf, p->buf, 0, 0);
	wl_surface_damage_buffer(p->surf, 0, 0, w * scale, h * scale);
	wl_surface_commit(p->surf);
	p->used = 1;
	SAY("made %s", p->name);
}

static uint32_t effect(const char *s)
{
	return !strcmp(s, "rise") ? VOIDIX_PANEL_EFFECT_RISE : !strcmp(s, "drop") ? VOIDIX_PANEL_EFFECT_DROP : VOIDIX_PANEL_EFFECT_FADE;
}

static void command(char *line)
{
	char *a[12];
	int n = 0;
	for (char *t = strtok(line, " \t\r\n"); t && n < 12; t = strtok(NULL, " \t\r\n")) a[n++] = t;
	if (!n) return;
	struct panel *p = n > 1 ? by_name(a[1]) : NULL;
	if (!strcmp(a[0], "panel")) cmd_panel(a, n);
	else if (!strcmp(a[0], "show") && p && n > 2) voidix_panel_show(p->p, effect(a[2]));
	else if (!strcmp(a[0], "hide") && p && n > 2) voidix_panel_hide(p->p, effect(a[2]));
	else if (!strcmp(a[0], "move") && p && n > 4) { voidix_panel_set_position(p->p, atoi(a[2]), atoi(a[3]), (uint32_t)atoi(a[4])); wl_surface_commit(p->surf); }
	else if (!strcmp(a[0], "grab") && p) voidix_panel_grab(p->p);
	else if (!strcmp(a[0], "ungrab") && p) voidix_panel_ungrab(p->p);
	else if (!strcmp(a[0], "destroy") && p) { voidix_panel_destroy(p->p); wl_surface_destroy(p->surf); wl_buffer_destroy(p->buf); p->used = 0; }
	else if (!strcmp(a[0], "reserve") && n > 1) voidix_shell_set_reserved(shell, (uint32_t)atoi(a[1]));
	else if (!strcmp(a[0], "activate") && n > 1) voidix_shell_activate_window(shell, (uint32_t)atoi(a[1]));
	else if (!strcmp(a[0], "minimize") && n > 1) voidix_shell_minimize_window(shell, (uint32_t)atoi(a[1]));
	else if (!strcmp(a[0], "close") && n > 1) voidix_shell_close_window(shell, (uint32_t)atoi(a[1]));
	else if (!strcmp(a[0], "quit")) quit = 1;
	else SAY("what? %s", a[0]);
	wl_display_flush(dpy);
}

int main(int argc, char **argv)
{
	const char *fifo = argc > 1 ? argv[1] : NULL;
	if (argc > 3 && !strcmp(argv[2], "--uid")) {            /* run as another user (the server must refuse it) */
		int u = atoi(argv[3]);
		if (setgid((gid_t)u) || setuid((uid_t)u)) { perror("shelltest: setuid"); return 1; }
	}
	dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, "shelltest: no display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !shell) { fprintf(stderr, "shelltest: missing globals\n"); return 1; }
	int cmd_fd = fifo ? open(fifo, O_RDWR) : 0;          /* read-write, so the FIFO never reports end of file */
	char buf[512];
	size_t have = 0;
	if (!wl_display_get_error(dpy)) SAY("ready");
	while (!quit && !wl_display_get_error(dpy)) {
		wl_display_flush(dpy);
		struct pollfd p[2] = { { wl_display_get_fd(dpy), POLLIN }, { cmd_fd, POLLIN } };
		int broken = 0;
		while (wl_display_prepare_read(dpy) != 0)
			if (wl_display_dispatch_pending(dpy) < 0) { broken = 1; break; }
		if (broken) break;
		wl_display_flush(dpy);
		if (poll(p, 2, -1) < 0) { wl_display_cancel_read(dpy); break; }
		if (p[0].revents & POLLIN) { if (wl_display_read_events(dpy) < 0) break; } else wl_display_cancel_read(dpy);
		if (wl_display_dispatch_pending(dpy) < 0) break;
		if (p[1].revents & POLLIN) {
			ssize_t k = read(cmd_fd, buf + have, sizeof buf - 1 - have);
			if (k <= 0) { if (!fifo) break; continue; }
			have += (size_t)k;
			char *nl;
			buf[have] = 0;
			while ((nl = memchr(buf, '\n', have))) {
				*nl = 0;
				command(buf);
				size_t used = (size_t)(nl - buf) + 1;
				memmove(buf, buf + used, have - used);
				have -= used;
				buf[have] = 0;
			}
		}
	}
	int err = wl_display_get_error(dpy);
	if (err) {
		const struct wl_interface *ifc = NULL;
		uint32_t id = 0;
		uint32_t code = wl_display_get_protocol_error(dpy, &ifc, &id);
		SAY("PROTOCOL ERROR %s code %u", ifc ? ifc->name : "?", code);
	}
	SAY("bye");
	return 0;
}
