/* linux-dmabuf: apps draw with the GPU and hand us the finished picture as a dma-buf (a block of GPU memory). We import
   it as an OpenGL texture and draw it straight, with no copy through the CPU. Browsers and GTK apps on Mesa use this.
   Version 4 of the protocol, with "feedback": it tells apps WHICH GPU to draw with (main_device) and the formats and
   layouts (modifiers) it takes, in a shared table. Mesa needs the device to use the GPU at all on Wayland (without it, or
   the old wl_drm protocol, every app fell back to drawing on the CPU: LibreWolf ran "WebRender (Software)" and the laptop
   got hot; found 2026-11-08). Only one-plane 32-bit formats are taken (see gpu_dmabuf_formats). */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "linux-dmabuf-v1-server-protocol.h"
#include <drm/drm_fourcc.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <string.h>
#include <unistd.h>

#define MAX_FORMATS 64

static void dbuf_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct wl_buffer_interface dbuf_buffer_impl = { dbuf_destroy_req };

struct dbuf *dbuf_of(struct wl_resource *buffer)
{
	if (!buffer || !wl_resource_instance_of(buffer, &wl_buffer_interface, &dbuf_buffer_impl)) return NULL;
	return wl_resource_get_user_data(buffer);
}

void dbuf_ref(struct dbuf *d) { d->refs++; }

void dbuf_unref(struct dbuf *d)
{
	if (--d->refs > 0) return;
	if (d->srv->gpu) gpu_dmabuf_free(d->srv->gpu, d->tex, d->image);
	free(d);
}

static void buffer_resource_destroy(struct wl_resource *res)
{
	struct dbuf *d = wl_resource_get_user_data(res);
	d->res = NULL;
	dbuf_unref(d);
}

/* ---- zwp_linux_buffer_params_v1 ------------------------------------------------------------------ */

struct params {
	struct srv *srv;
	struct wl_resource *res;
	int fd[4];
	uint32_t offset[4], stride[4];
	uint64_t modifier;
	int used;                               /* create or create_immed was called */
};

static const struct zwp_linux_buffer_params_v1_interface params_impl;

static void params_close_fds(struct params *p)
{
	for (int i = 0; i < 4; i++) {
		if (p->fd[i] >= 0) close(p->fd[i]);
		p->fd[i] = -1;
	}
}

static void params_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void params_add(struct wl_client *c, struct wl_resource *res, int32_t fd, uint32_t plane, uint32_t offset, uint32_t stride,
                       uint32_t mod_hi, uint32_t mod_lo)
{
	(void)c;
	struct params *p = wl_resource_get_user_data(res);
	if (p->used) { close(fd); wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "the parameters were used already"); return; }
	if (plane >= 4) { close(fd); wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX, "plane %u does not exist", plane); return; }
	if (p->fd[plane] >= 0) { close(fd); wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET, "plane %u was set already", plane); return; }
	p->fd[plane] = fd;
	p->offset[plane] = offset;
	p->stride[plane] = stride;
	p->modifier = ((uint64_t)mod_hi << 32) | mod_lo;
}

static int format_ok(struct srv *s, uint32_t fourcc, uint64_t modifier)
{
	for (int i = 0; i < s->ndfmt; i++)
		if (s->dfmt[i].fourcc == fourcc && s->dfmt[i].modifier == modifier) return 1;
	return 0;
}

/* Makes the buffer. Returns the wl_buffer, or NULL if the import failed (0) or the app was sent an error (-1). */
static struct wl_resource *params_make(struct params *p, struct wl_client *client, uint32_t id, int32_t w, int32_t h, uint32_t fourcc,
                                       uint32_t flags, int *err)
{
	struct srv *s = p->srv;
	*err = 0;
	if (p->used) { wl_resource_post_error(p->res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED, "the parameters were used already"); *err = -1; return NULL; }
	p->used = 1;
	if (p->fd[0] < 0) { wl_resource_post_error(p->res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE, "plane 0 is missing"); *err = -1; goto fail; }
	if (w < 1 || h < 1 || w > SRV_MAX_SIZE || h > SRV_MAX_SIZE) {
		wl_resource_post_error(p->res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_DIMENSIONS, "invalid size %dx%d", w, h);
		*err = -1;
		goto fail;
	}
	if (flags || p->fd[1] >= 0 || p->fd[2] >= 0 || p->fd[3] >= 0 || !s->gpu || !format_ok(s, fourcc, p->modifier)) goto fail;
	void *image = NULL;
	unsigned tex = gpu_dmabuf_import(s->gpu, w, h, fourcc, p->modifier, 1, p->fd, p->offset, p->stride, &image);
	if (!tex) goto fail;
	struct dbuf *d = calloc(1, sizeof *d);
	if (!d) { gpu_dmabuf_free(s->gpu, tex, image); wl_client_post_no_memory(client); *err = -1; goto fail; }
	d->srv = s;
	d->refs = 1;
	d->w = w; d->h = h;
	d->fourcc = fourcc;
	d->modifier = p->modifier;
	d->has_alpha = fourcc == DRM_FORMAT_ARGB8888 || fourcc == DRM_FORMAT_ABGR8888;
	d->tex = tex;
	d->image = image;
	d->res = wl_resource_create(client, &wl_buffer_interface, 1, id);
	if (!d->res) { gpu_dmabuf_free(s->gpu, tex, image); free(d); wl_client_post_no_memory(client); *err = -1; goto fail; }
	wl_resource_set_implementation(d->res, &dbuf_buffer_impl, d, buffer_resource_destroy);
	params_close_fds(p);
	return d->res;
fail:
	params_close_fds(p);
	return NULL;
}

static void params_create(struct wl_client *client, struct wl_resource *res, int32_t w, int32_t h, uint32_t fourcc, uint32_t flags)
{
	struct params *p = wl_resource_get_user_data(res);
	int err;
	struct wl_resource *b = params_make(p, client, 0, w, h, fourcc, flags, &err);
	if (b) zwp_linux_buffer_params_v1_send_created(res, b);
	else if (!err) zwp_linux_buffer_params_v1_send_failed(res);
}

static void params_create_immed(struct wl_client *client, struct wl_resource *res, uint32_t id, int32_t w, int32_t h, uint32_t fourcc, uint32_t flags)
{
	struct params *p = wl_resource_get_user_data(res);
	int err;
	struct wl_resource *b = params_make(p, client, id, w, h, fourcc, flags, &err);
	if (!b && !err) wl_resource_post_error(res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER, "the picture could not be imported");
}

static const struct zwp_linux_buffer_params_v1_interface params_impl = {
	.destroy = params_destroy_req,
	.add = params_add,
	.create = params_create,
	.create_immed = params_create_immed,
};

static void params_resource_destroy(struct wl_resource *res)
{
	struct params *p = wl_resource_get_user_data(res);
	params_close_fds(p);
	free(p);
}

/* ---- zwp_linux_dmabuf_v1 ------------------------------------------------------------------------- */

static void dmabuf_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }

static void dmabuf_create_params(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct params *p = calloc(1, sizeof *p);
	if (!p) { wl_client_post_no_memory(client); return; }
	for (int i = 0; i < 4; i++) p->fd[i] = -1;
	p->srv = wl_resource_get_user_data(res);
	p->res = wl_resource_create(client, &zwp_linux_buffer_params_v1_interface, wl_resource_get_version(res), id);
	if (!p->res) { free(p); wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(p->res, &params_impl, p, params_resource_destroy);
}

/* ---- feedback (version 4) ------------------------------------------------------------------------- */

static int table_fd = -1;                       /* the format table: ndfmt entries of { u32 format, u32 0, u64 modifier } */
static size_t table_size;
static unsigned long long gpu_dev;              /* the GPU's device number */

static void feedback_destroy_req(struct wl_client *c, struct wl_resource *r) { (void)c; wl_resource_destroy(r); }
static const struct zwp_linux_dmabuf_feedback_v1_interface feedback_impl = { feedback_destroy_req };

/* One feedback object, sent in full at once: the table, the GPU, one tranche with every format and layout, done. The same
   for every surface (one screen, one GPU). */
static void send_feedback(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	struct srv *s = wl_resource_get_user_data(res);
	struct wl_resource *f = wl_resource_create(client, &zwp_linux_dmabuf_feedback_v1_interface, wl_resource_get_version(res), id);
	if (!f) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(f, &feedback_impl, NULL, NULL);
	struct wl_array dev, idx;
	wl_array_init(&dev);
	wl_array_init(&idx);
	dev_t d = (dev_t)gpu_dev;
	void *p = wl_array_add(&dev, sizeof d);
	if (p) memcpy(p, &d, sizeof d);
	for (int i = 0; i < s->ndfmt; i++) {
		uint16_t *k = wl_array_add(&idx, sizeof *k);
		if (k) *k = (uint16_t)i;
	}
	zwp_linux_dmabuf_feedback_v1_send_format_table(f, table_fd, (uint32_t)table_size);
	zwp_linux_dmabuf_feedback_v1_send_main_device(f, &dev);
	zwp_linux_dmabuf_feedback_v1_send_tranche_target_device(f, &dev);
	zwp_linux_dmabuf_feedback_v1_send_tranche_flags(f, 0);
	zwp_linux_dmabuf_feedback_v1_send_tranche_formats(f, &idx);
	zwp_linux_dmabuf_feedback_v1_send_tranche_done(f);
	zwp_linux_dmabuf_feedback_v1_send_done(f);
	wl_array_release(&dev);
	wl_array_release(&idx);
}

static void dmabuf_get_default_feedback(struct wl_client *client, struct wl_resource *res, uint32_t id)
{
	send_feedback(client, res, id);
}

static void dmabuf_get_surface_feedback(struct wl_client *client, struct wl_resource *res, uint32_t id, struct wl_resource *surface)
{
	(void)surface;
	send_feedback(client, res, id);
}

/* The format table lives in a sealed memory file that every app maps read-only. */
static int make_table(struct srv *s)
{
	struct entry { uint32_t format, pad; uint64_t modifier; };
	table_size = (size_t)s->ndfmt * sizeof(struct entry);
	int fd = memfd_create("vcomp-dmabuf-formats", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	if (fd < 0) return -1;
	struct entry *e = calloc((size_t)s->ndfmt, sizeof *e);
	if (!e) { close(fd); return -1; }
	for (int i = 0; i < s->ndfmt; i++) { e[i].format = s->dfmt[i].fourcc; e[i].modifier = s->dfmt[i].modifier; }
	ssize_t w = write(fd, e, table_size);
	free(e);
	if (w != (ssize_t)table_size) { close(fd); return -1; }
	fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
	table_fd = fd;
	return 0;
}

static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl = {
	.destroy = dmabuf_destroy_req,
	.create_params = dmabuf_create_params,
	.get_default_feedback = dmabuf_get_default_feedback,
	.get_surface_feedback = dmabuf_get_surface_feedback,
};

static void dmabuf_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	uint32_t top = table_fd >= 0 ? 4 : 3;
	if (version > top) version = top;
	struct wl_resource *r = wl_resource_create(client, &zwp_linux_dmabuf_v1_interface, version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &dmabuf_impl, s, NULL);
	if (version >= 4) return;                 /* version 4: the formats come through feedback only (the protocol says so) */
	uint32_t last = 0;
	for (int i = 0; i < s->ndfmt; i++) {
		uint32_t f = s->dfmt[i].fourcc;
		if (f != last) { zwp_linux_dmabuf_v1_send_format(r, f); last = f; }
	}
	if (version >= 3)
		for (int i = 0; i < s->ndfmt; i++)
			zwp_linux_dmabuf_v1_send_modifier(r, s->dfmt[i].fourcc, (uint32_t)(s->dfmt[i].modifier >> 32), (uint32_t)(s->dfmt[i].modifier & 0xffffffffu));
}

/* Called when the GPU is ready (srv_set_gpu): offers the global if the GPU can import pictures. */
int dmabuf_init(struct srv *s)
{
	/* Off switch for trouble: with this file, apps get no GPU buffers (they draw on the CPU, as before 0.16). */
	if (access("/etc/voidix/vcomp-no-dmabuf", F_OK) == 0) { gpu_log("gpu: dmabuf switched off (/etc/voidix/vcomp-no-dmabuf)"); return 0; }
	struct gpu_dmabuf_fmt *f = calloc(MAX_FORMATS, sizeof *f);
	if (!f) return -1;
	int n = gpu_dmabuf_formats(s->gpu, f, MAX_FORMATS);
	if (n <= 0) { free(f); return 0; }
	s->dfmt = f;
	s->ndfmt = n;
	gpu_log("gpu: %d dmabuf format/layout pairs offered to apps", n);
	int v = 3;
	if (gpu_device_id(s->gpu, &gpu_dev) == 0 && make_table(s) == 0) {
		v = 4;
		gpu_log("gpu: dmabuf feedback on (device %u:%u): apps' Mesa can find the GPU", (unsigned)(gpu_dev >> 8 & 0xfff), (unsigned)(gpu_dev & 0xff));
	} else gpu_log("gpu: dmabuf feedback OFF (no device number or format table): apps' Mesa cannot find the GPU");
	s->dmabuf_global = wl_global_create(s->display, &zwp_linux_dmabuf_v1_interface, v, s, dmabuf_bind);
	return s->dmabuf_global ? 0 : -1;
}
