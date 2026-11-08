/* linux-dmabuf: apps draw with the GPU and hand us the finished picture as a dma-buf (a block of GPU memory). We import
   it as an OpenGL texture and draw it straight, with no copy through the CPU. Browsers and GTK apps on Mesa use this.
   Version 3 of the protocol: we list the formats and layouts (modifiers) the GPU takes (no "feedback" objects). Only
   one-plane 32-bit formats are taken (see gpu_dmabuf_formats). */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "linux-dmabuf-v1-server-protocol.h"
#include <drm/drm_fourcc.h>
#include <stdlib.h>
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

static const struct zwp_linux_dmabuf_v1_interface dmabuf_impl = {
	.destroy = dmabuf_destroy_req,
	.create_params = dmabuf_create_params,
};

static void dmabuf_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct srv *s = data;
	if (version > 3) version = 3;
	struct wl_resource *r = wl_resource_create(client, &zwp_linux_dmabuf_v1_interface, version, id);
	if (!r) { wl_client_post_no_memory(client); return; }
	wl_resource_set_implementation(r, &dmabuf_impl, s, NULL);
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
	struct gpu_dmabuf_fmt *f = calloc(MAX_FORMATS, sizeof *f);
	if (!f) return -1;
	int n = gpu_dmabuf_formats(s->gpu, f, MAX_FORMATS);
	if (n <= 0) { free(f); return 0; }
	s->dfmt = f;
	s->ndfmt = n;
	gpu_log("gpu: %d dmabuf format/layout pairs offered to apps", n);
	s->dmabuf_global = wl_global_create(s->display, &zwp_linux_dmabuf_v1_interface, 3, s, dmabuf_bind);
	return s->dmabuf_global ? 0 : -1;
}
