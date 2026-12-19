#define _GNU_SOURCE
#include <wayland-client.h>
#include "xdg-client.h"
#include "dmabuf-client.h"
#include "viewport-client.h"
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct zwp_linux_dmabuf_v1 *dmabuf;
static struct wp_viewporter *viewporter;
static int configured;

static void global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
	(void)data;
	if (!strcmp(interface, "wl_compositor")) compositor = wl_registry_bind(registry, name, &wl_compositor_interface, version < 4 ? version : 4);
	else if (!strcmp(interface, "wl_shm")) shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	else if (!strcmp(interface, "xdg_wm_base")) wm = wl_registry_bind(registry, name, &xdg_wm_base_interface, 1);
	else if (!strcmp(interface, "zwp_linux_dmabuf_v1")) dmabuf = wl_registry_bind(registry, name, &zwp_linux_dmabuf_v1_interface, 3);
	else if (!strcmp(interface, "wp_viewporter")) viewporter = wl_registry_bind(registry, name, &wp_viewporter_interface, 1);
}
static void removed(void *data, struct wl_registry *registry, uint32_t name) { (void)data; (void)registry; (void)name; }
static const struct wl_registry_listener registry_listener = { global, removed };
static void ping(void *data, struct xdg_wm_base *base, uint32_t serial) { (void)data; xdg_wm_base_pong(base, serial); }
static const struct xdg_wm_base_listener wm_listener = { ping };
static void configure(void *data, struct xdg_surface *surface, uint32_t serial)
{
	(void)data;
	xdg_surface_ack_configure(surface, serial);
	configured = 1;
}
static const struct xdg_surface_listener surface_listener = { configure };

static struct wl_buffer *make_buffer(int width, int height)
{
	int fd = memfd_create("dmabuf-test", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, width * height * 4) == 0);
	struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(dmabuf);
	zwp_linux_buffer_params_v1_add(params, fd, 0, 0, width * 4, 0, 0);
	struct wl_buffer *buffer = zwp_linux_buffer_params_v1_create_immed(params, width, height, 0x34325258, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	close(fd);
	return buffer;
}

int main(void)
{
	struct wl_display *display = wl_display_connect(NULL);
	assert(display);
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	assert(wl_display_roundtrip(display) >= 0 && compositor && wm && dmabuf && viewporter);
	xdg_wm_base_add_listener(wm, &wm_listener, NULL);
	struct wl_surface *surface = wl_compositor_create_surface(compositor);
	struct xdg_surface *xdg = xdg_wm_base_get_xdg_surface(wm, surface);
	xdg_surface_add_listener(xdg, &surface_listener, NULL);
	struct xdg_toplevel *toplevel = xdg_surface_get_toplevel(xdg);
	xdg_toplevel_set_title(toplevel, "dmabuf damage test");
	wl_surface_commit(surface);
	while (!configured) assert(wl_display_dispatch(display) >= 0);
	struct wl_buffer *a = make_buffer(600, 400);
	struct wl_buffer *b = make_buffer(600, 400);
	wl_surface_attach(surface, a, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, 600, 400);
	wl_surface_commit(surface);
	assert(wl_display_roundtrip(display) >= 0);
	usleep(1000000);
	wl_surface_attach(surface, b, 0, 0);
	wl_surface_damage_buffer(surface, 100, 100, 16, 16);
	wl_surface_commit(surface);
	assert(wl_display_roundtrip(display) >= 0);
	usleep(1000000);
	wl_surface_attach(surface, a, 0, 0);
	wl_surface_damage(surface, 150, 120, 12, 8);
	wl_surface_commit(surface);
	assert(wl_display_roundtrip(display) >= 0);
	usleep(1000000);
	struct wl_buffer *resized = make_buffer(400, 300);
	wl_surface_attach(surface, resized, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, 16, 16);
	wl_surface_commit(surface);
	assert(wl_display_roundtrip(display) >= 0);
	usleep(1000000);
	struct wp_viewport *viewport = wp_viewporter_get_viewport(viewporter, surface);
	wp_viewport_set_source(viewport, wl_fixed_from_int(50), wl_fixed_from_int(50), wl_fixed_from_int(200), wl_fixed_from_int(100));
	wp_viewport_set_destination(viewport, 400, 200);
	wl_surface_commit(surface);
	assert(wl_display_roundtrip(display) >= 0);
	usleep(1000000);
	wl_surface_attach(surface, resized, 0, 0);
	wl_surface_damage_buffer(surface, 60, 60, 16, 16);
	wl_surface_commit(surface);
	assert(wl_display_roundtrip(display) >= 0);
	usleep(1000000);
	/* A software client switches between two 2x pictures with scale 1 and
	   a viewport. Damage is in the 400x200 destination's coordinates. */
	assert(shm);
	int bytes = 800 * 400 * 4;
	int fd = memfd_create("viewport-test", MFD_CLOEXEC);
	assert(fd >= 0 && ftruncate(fd, 2 * bytes) == 0);
	uint32_t *pixels = mmap(NULL, 2 * bytes, PROT_WRITE, MAP_SHARED, fd, 0);
	assert(pixels != MAP_FAILED);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, 2 * bytes);
	wp_viewport_set_source(viewport, -256, -256, -256, -256);
	for (int frame = 0; frame < 2; frame++) {
		for (int i = 0; i < 800 * 400; i++)
			pixels[frame * 800 * 400 + i] = frame ? 0xff3ac481 : 0xff111111;
		struct wl_buffer *picture = wl_shm_pool_create_buffer(pool, frame * bytes,
			800, 400, 3200, WL_SHM_FORMAT_XRGB8888);
		wl_surface_attach(surface, picture, 0, 0);
		wl_surface_damage(surface, 0, 0, 400, 200);
		wl_surface_commit(surface);
		assert(wl_display_roundtrip(display) >= 0);
	}
	munmap(pixels, 2 * bytes);
	close(fd);
	usleep(1000000);
	wl_display_disconnect(display);
	return 0;
}
