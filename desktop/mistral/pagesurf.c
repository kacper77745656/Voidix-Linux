/* See pagesurf.h. */
#define _GNU_SOURCE
#include "pagesurf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "linux-dmabuf-v1-client-protocol.h"
#include "viewporter-client-protocol.h"

static struct vwin *win;
static struct wl_display *dpy;
static struct wl_registry *reg;
static struct wl_compositor *comp;
static struct wl_subcompositor *subcomp;
static struct wl_shm *shm;
static struct wp_viewporter *viewporter;
static struct zwp_linux_dmabuf_v1 *dmabuf;
static struct zwp_linux_dmabuf_feedback_v1 *feedback;
static struct ps_format *formats;
static int nformats;
static dev_t device;
static void *table;                             /* the feedback's format table: 16 bytes per entry */
static size_t table_size;

struct pagesurf {
	struct wl_surface *surf;
	struct wl_subsurface *sub;
	struct wp_viewport *vp;
	struct wl_callback *frame;
	void (*presented)(void *ud);
	void *ud;
	int shown, has_buffer;
};

struct bufinfo { void (*released)(void *ud); void *ud; };

/* ---- the compositor's GPU picture formats ------------------------------------------------------------------------------- */

static void fb_done(void *d, struct zwp_linux_dmabuf_feedback_v1 *f) { (void)d; (void)f; }
static void fb_table(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, int32_t fd, uint32_t size)
{
	(void)d; (void)f;
	if (table) munmap(table, table_size);
	table = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	table_size = size;
	if (table == MAP_FAILED) { table = NULL; table_size = 0; }
	close(fd);
}
static void fb_main_device(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *dev)
{
	(void)d; (void)f;
	if (dev->size == sizeof(dev_t)) memcpy(&device, dev->data, sizeof device);
}
static void fb_tranche_done(void *d, struct zwp_linux_dmabuf_feedback_v1 *f) { (void)d; (void)f; }
static void fb_tranche_device(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *dev) { (void)d; (void)f; (void)dev; }
static void fb_tranche_formats(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, struct wl_array *idx)
{
	(void)d; (void)f;
	if (!table) return;
	size_t n = idx->size / sizeof(uint16_t), entries = table_size / 16;
	const uint16_t *ix = idx->data;
	struct ps_format *nf = realloc(formats, ((size_t)nformats + n) * sizeof *nf);
	if (!nf) return;
	formats = nf;
	for (size_t i = 0; i < n; i++) {
		if (ix[i] >= entries) continue;
		const unsigned char *e = (const unsigned char *)table + (size_t)ix[i] * 16;
		memcpy(&formats[nformats].fourcc, e, 4);
		memcpy(&formats[nformats].modifier, e + 8, 8);
		nformats++;
	}
}
static void fb_tranche_flags(void *d, struct zwp_linux_dmabuf_feedback_v1 *f, uint32_t flags) { (void)d; (void)f; (void)flags; }
static const struct zwp_linux_dmabuf_feedback_v1_listener fb_listener = { fb_done, fb_table, fb_main_device, fb_tranche_done,
	fb_tranche_device, fb_tranche_formats, fb_tranche_flags };

const struct ps_format *ps_formats(int *n) { *n = nformats; return formats; }
dev_t ps_device(void) { return device; }

/* ---- start and end ------------------------------------------------------------------------------------------------------ */

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t version)
{
	(void)data;
	if (!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, name, &wl_compositor_interface, version < 4 ? version : 4);
	else if (!strcmp(iface, "wl_subcompositor")) subcomp = wl_registry_bind(r, name, &wl_subcompositor_interface, 1);
	else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "wp_viewporter")) viewporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
	else if (!strcmp(iface, "zwp_linux_dmabuf_v1") && version >= 4) dmabuf = wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, 4);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int ps_init(struct vwin *w)
{
	win = w;
	dpy = vwin_display(w);
	reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !subcomp || !shm || !viewporter) {
		fprintf(stderr, "mistral: the compositor lacks something a page needs (subsurfaces or viewporter)\n");
		return -1;
	}
	if (dmabuf) {
		feedback = zwp_linux_dmabuf_v1_get_default_feedback(dmabuf);
		zwp_linux_dmabuf_feedback_v1_add_listener(feedback, &fb_listener, NULL);
		wl_display_roundtrip(dpy);
	}
	return 0;
}

void ps_exit(void)
{
	if (table) munmap(table, table_size);
	free(formats);
	table = NULL; formats = NULL; nformats = 0;
	struct wl_proxy *rest[] = { (struct wl_proxy *)feedback, (struct wl_proxy *)dmabuf, (struct wl_proxy *)viewporter, (struct wl_proxy *)shm,
		(struct wl_proxy *)subcomp, (struct wl_proxy *)comp, (struct wl_proxy *)reg };
	for (size_t i = 0; i < sizeof rest / sizeof rest[0]; i++) if (rest[i]) wl_proxy_destroy(rest[i]);
	feedback = NULL; dmabuf = NULL; viewporter = NULL; shm = NULL; subcomp = NULL; comp = NULL; reg = NULL;
}

/* ---- one page's surface -------------------------------------------------------------------------------------------------- */

struct pagesurf *ps_new(void (*presented)(void *ud), void *ud)
{
	struct pagesurf *ps = calloc(1, sizeof *ps);
	if (!ps) return NULL;
	ps->presented = presented; ps->ud = ud;
	ps->surf = wl_compositor_create_surface(comp);
	ps->sub = wl_subcompositor_get_subsurface(subcomp, ps->surf, vwin_surface(win));
	/* Its pictures show when they are committed, not only together with the window's next picture. */
	wl_subsurface_set_desync(ps->sub);
	ps->vp = wp_viewporter_get_viewport(viewporter, ps->surf);
	struct wl_region *none = wl_compositor_create_region(comp);       /* no input of its own: the window gets it all */
	wl_surface_set_input_region(ps->surf, none);
	wl_region_destroy(none);
	ps->shown = 1;
	return ps;
}

void ps_free(struct pagesurf *ps)
{
	if (!ps) return;
	if (ps->frame) wl_callback_destroy(ps->frame);
	wp_viewport_destroy(ps->vp);
	wl_subsurface_destroy(ps->sub);
	wl_surface_destroy(ps->surf);
	wl_surface_commit(vwin_surface(win));
	free(ps);
}

/* The place and the size on screen. The picture is stretched to this size whatever its own size is (while the window is
   being resized the engine's pictures arrive a moment late), so the page never hangs over the window's edge. */
void ps_place(struct pagesurf *ps, int x, int y, int w, int h, int scale)
{
	if (scale < 1) scale = 1;
	if (w < scale || h < scale) return;
	wl_subsurface_set_position(ps->sub, x / scale, y / scale);
	wp_viewport_set_destination(ps->vp, w / scale, h / scale);
	if (ps->has_buffer && ps->shown) wl_surface_commit(ps->surf);
	wl_surface_commit(vwin_surface(win));              /* a child's position takes effect with its parent's commit */
}

void ps_show(struct pagesurf *ps, int on)
{
	ps->shown = on;
	if (!on && ps->has_buffer) {
		wl_surface_attach(ps->surf, NULL, 0, 0);
		wl_surface_commit(ps->surf);
		ps->has_buffer = 0;
		if (ps->frame) { wl_callback_destroy(ps->frame); ps->frame = NULL; }
	}
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t t)
{
	struct pagesurf *ps = data;
	(void)t;
	wl_callback_destroy(cb);
	if (ps->frame == cb) ps->frame = NULL;
	if (ps->presented) ps->presented(ps->ud);
}
static const struct wl_callback_listener frame_listener = { frame_done };

void ps_present(struct pagesurf *ps, struct wl_buffer *b, const int *damage, int n)
{
	if (!ps->shown) {                                  /* a hidden page: nothing is shown, the engine is told at once */
		if (ps->presented) ps->presented(ps->ud);
		return;
	}
	wl_surface_attach(ps->surf, b, 0, 0);
	if (n > 0) for (int i = 0; i < n; i++) wl_surface_damage_buffer(ps->surf, damage[4 * i], damage[4 * i + 1], damage[4 * i + 2], damage[4 * i + 3]);
	else wl_surface_damage_buffer(ps->surf, 0, 0, INT32_MAX, INT32_MAX);
	if (ps->frame) wl_callback_destroy(ps->frame);
	ps->frame = wl_surface_frame(ps->surf);
	wl_callback_add_listener(ps->frame, &frame_listener, ps);
	wl_surface_commit(ps->surf);
	ps->has_buffer = 1;
	wl_display_flush(dpy);
}

/* ---- buffers --------------------------------------------------------------------------------------------------------------- */

static void buf_release(void *data, struct wl_buffer *b)
{
	struct bufinfo *bi = data;
	(void)b;
	if (bi->released) bi->released(bi->ud);
}
static const struct wl_buffer_listener buf_listener = { buf_release };

static struct wl_buffer *with_info(struct wl_buffer *b, void (*released)(void *ud), void *ud)
{
	if (!b) return NULL;
	struct bufinfo *bi = calloc(1, sizeof *bi);
	if (!bi) { wl_buffer_destroy(b); return NULL; }
	bi->released = released; bi->ud = ud;
	wl_buffer_add_listener(b, &buf_listener, bi);
	return b;
}

struct wl_buffer *ps_buffer_dmabuf(int w, int h, uint32_t fourcc, uint64_t modifier, int nplanes, const int *fds,
                                   const uint32_t *offsets, const uint32_t *strides, void (*released)(void *ud), void *ud)
{
	if (!dmabuf) return NULL;
	struct zwp_linux_buffer_params_v1 *params = zwp_linux_dmabuf_v1_create_params(dmabuf);
	for (int i = 0; i < nplanes; i++)
		zwp_linux_buffer_params_v1_add(params, fds[i], (uint32_t)i, offsets[i], strides[i], (uint32_t)(modifier >> 32), (uint32_t)(modifier & 0xffffffffu));
	struct wl_buffer *b = zwp_linux_buffer_params_v1_create_immed(params, w, h, fourcc, 0);
	zwp_linux_buffer_params_v1_destroy(params);
	return with_info(b, released, ud);
}

struct wl_buffer *ps_buffer_shm(const void *pixels, int w, int h, int stride, void (*released)(void *ud), void *ud)
{
	size_t size = (size_t)stride * (size_t)h;
	int fd = memfd_create("mistral-page", MFD_CLOEXEC);
	if (fd < 0) return NULL;
	if (ftruncate(fd, (off_t)size) < 0) { close(fd); return NULL; }
	void *map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) { close(fd); return NULL; }
	memcpy(map, pixels, size);
	munmap(map, size);
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	return with_info(b, released, ud);
}

void ps_buffer_free(struct wl_buffer *b)
{
	if (!b) return;
	free(wl_buffer_get_user_data(b));
	wl_buffer_destroy(b);
}
