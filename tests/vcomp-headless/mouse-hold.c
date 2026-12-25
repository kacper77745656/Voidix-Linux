/* A window that takes the mouse as a game does (tests/vcomp-headless/mouse-hold.sh). usage: mouse-hold lock|confine|hint */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"
#include "relative-pointer-unstable-v1-client-protocol.h"
#include "pointer-constraints-unstable-v1-client-protocol.h"
#define W 400
#define H 300
static struct wl_compositor *comp; static struct wl_shm *shm; static struct wl_seat *seat; static struct xdg_wm_base *wm;
static struct zwp_relative_pointer_manager_v1 *rm; static struct zwp_pointer_constraints_v1 *pc;
static struct wl_surface *sf; static struct wl_pointer *ptr; static struct zwp_locked_pointer_v1 *lk;
static double sx, sy, ux; static int moves, frames_open, hint;
static void sum(const char *why) { printf("%s: moved %.0f,%.0f plain %.0f, %d places, open %d\n", why, sx, sy, ux, moves, frames_open); fflush(stdout); }
static void ping(void *d, struct xdg_wm_base *b, uint32_t s) { (void)d; xdg_wm_base_pong(b, s); }
static const struct xdg_wm_base_listener wml = { ping };
static void conf(void *d, struct xdg_surface *x, uint32_t s) { (void)d; xdg_surface_ack_configure(x, s); }
static const struct xdg_surface_listener xl = { conf };
static void tconf(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *a) { (void)d; (void)t; (void)w; (void)h; (void)a; }
static void tclose(void *d, struct xdg_toplevel *t) { (void)d; (void)t; exit(0); }
static const struct xdg_toplevel_listener tl = { .configure = tconf, .close = tclose };
static void rel(void *d, struct zwp_relative_pointer_v1 *r, uint32_t hi, uint32_t lo, wl_fixed_t x, wl_fixed_t y, wl_fixed_t x2, wl_fixed_t y2)
{
	(void)d; (void)r; (void)hi; (void)lo; (void)y2;
	sx += wl_fixed_to_double(x); sy += wl_fixed_to_double(y); ux += wl_fixed_to_double(x2); frames_open = 1;
	if (hint && lk) {                                      /* our own pointer is at 50,60: the real one goes on from there */
		zwp_locked_pointer_v1_set_cursor_position_hint(lk, wl_fixed_from_int(50), wl_fixed_from_int(60));
		wl_surface_commit(sf);
		zwp_locked_pointer_v1_destroy(lk); lk = NULL;
		puts("gave it back"); fflush(stdout);
	}
}
static const struct zwp_relative_pointer_v1_listener rl = { rel };
static void p_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)f; (void)x; (void)y; wl_pointer_set_cursor(p, s, NULL, 0, 0); }
static void p_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *f) { (void)d; (void)p; (void)s; (void)f; sum("left"); }
static void p_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; moves++; }
static void p_button(void *d, struct wl_pointer *p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { (void)d; (void)p; (void)s; (void)t; (void)b; if (st) sum("click"); }
static void p_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; (void)v; }
static void p_frame(void *d, struct wl_pointer *p) { (void)d; (void)p; frames_open = 0; }
static const struct wl_pointer_listener pl = { .enter = p_enter, .leave = p_leave, .motion = p_motion, .button = p_button, .axis = p_axis, .frame = p_frame };
static void locked(void *d, struct zwp_locked_pointer_v1 *l) { (void)d; (void)l; puts("locked"); fflush(stdout); }
static void unlocked(void *d, struct zwp_locked_pointer_v1 *l) { (void)d; (void)l; sum("unlocked"); }
static const struct zwp_locked_pointer_v1_listener ll = { locked, unlocked };
static void confined(void *d, struct zwp_confined_pointer_v1 *l) { (void)d; (void)l; puts("confined"); fflush(stdout); }
static void unconfined(void *d, struct zwp_confined_pointer_v1 *l) { (void)d; (void)l; puts("unconfined"); fflush(stdout); }
static const struct zwp_confined_pointer_v1_listener cl = { confined, unconfined };
static void add(void *d, struct wl_registry *r, uint32_t n, const char *i, uint32_t v)
{
	(void)d; (void)v;
#define B(var, type, ver) else if (!strcmp(i, type##_interface.name)) var = wl_registry_bind(r, n, &type##_interface, ver)
	if (0) {} B(comp, wl_compositor, 4); B(shm, wl_shm, 1); B(seat, wl_seat, 5); B(wm, xdg_wm_base, 1);
	B(rm, zwp_relative_pointer_manager_v1, 1); B(pc, zwp_pointer_constraints_v1, 1);
}
static void del(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener regl = { add, del };
int main(int c, char **v)
{
	const char *mode = c > 1 ? v[1] : "lock";
	struct wl_display *dpy = wl_display_connect(NULL);
	if (!dpy) return 1;
	wl_registry_add_listener(wl_display_get_registry(dpy), &regl, NULL);
	wl_display_roundtrip(dpy);
	if (!rm || !pc) { puts("vcomp does not offer it"); return 1; }
	xdg_wm_base_add_listener(wm, &wml, NULL);
	sf = wl_compositor_create_surface(comp);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, sf);
	xdg_surface_add_listener(xs, &xl, NULL);
	struct xdg_toplevel *t = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(t, &tl, NULL);
	xdg_toplevel_set_title(t, "game");
	wl_surface_commit(sf);
	wl_display_roundtrip(dpy);
	int fd = memfd_create("p", 0);
	if (ftruncate(fd, W * H * 4)) return 1;
	uint32_t *p = mmap(NULL, W * H * 4, PROT_WRITE, MAP_SHARED, fd, 0);
	for (int i = 0; i < W * H; i++) p[i] = 0xff305070;
	wl_surface_attach(sf, wl_shm_pool_create_buffer(wl_shm_create_pool(shm, fd, W * H * 4), 0, W, H, W * 4, WL_SHM_FORMAT_XRGB8888), 0, 0);
	wl_surface_damage(sf, 0, 0, W, H);
	wl_surface_commit(sf);
	ptr = wl_seat_get_pointer(seat);
	wl_pointer_add_listener(ptr, &pl, NULL);
	zwp_relative_pointer_v1_add_listener(zwp_relative_pointer_manager_v1_get_relative_pointer(rm, ptr), &rl, NULL);
	hint = !strcmp(mode, "hint");
	if (!strcmp(mode, "confine")) {
		struct wl_region *r = wl_compositor_create_region(comp);   /* the left 300 of the 400 */
		wl_region_add(r, 0, 0, 300, H);
		zwp_confined_pointer_v1_add_listener(zwp_pointer_constraints_v1_confine_pointer(pc, sf, ptr, r, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT), &cl, NULL);
	} else {
		lk = zwp_pointer_constraints_v1_lock_pointer(pc, sf, ptr, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
		zwp_locked_pointer_v1_add_listener(lk, &ll, NULL);
	}
	if (!strcmp(mode, "twice")) zwp_pointer_constraints_v1_lock_pointer(pc, sf, ptr, NULL, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
	while (wl_display_dispatch(dpy) >= 0) {}
	printf("ended: error %d\n", (int)wl_display_get_protocol_error(dpy, NULL, NULL));
	return 0;
}
