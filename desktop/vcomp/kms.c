/* The screen through raw DRM/KMS calls. See kms.h. */
#define _GNU_SOURCE
#include "kms.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do r = ioctl(fd, req, arg); while (r == -1 && (errno == EINTR || errno == EAGAIN));
	return r;
}

static long mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void driver_name(int fd, char *out, size_t n)
{
	struct drm_version v = { 0 };
	char name[32] = "";
	v.name = name;
	v.name_len = sizeof name - 1;
	if (xioctl(fd, DRM_IOCTL_VERSION, &v) == 0) snprintf(out, n, "%s", name);
	else snprintf(out, n, "?");
}

/* Pick a connected output (the built-in panel first) and its mode and CRTC. */
static int pick_output(struct kms *k)
{
	struct drm_mode_card_res res = { 0 };
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return -1;
	if (!res.count_connectors || !res.count_crtcs) return -1;
	uint32_t *conns = calloc(res.count_connectors, 4), *crtcs = calloc(res.count_crtcs, 4);
	uint32_t *encs = calloc(res.count_encoders ? res.count_encoders : 1, 4);
	uint32_t *fbs = calloc(res.count_fbs ? res.count_fbs : 1, 4);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.encoder_id_ptr = (uintptr_t)encs;
	res.fb_id_ptr = (uintptr_t)fbs;
	int ok = -1;
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) goto out;
	for (int pass = 0; pass < 2 && ok; pass++) {
		for (uint32_t i = 0; i < res.count_connectors && ok; i++) {
			struct drm_mode_get_connector c = { .connector_id = conns[i] };
			if (xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
			if (c.connection != 1 || !c.count_modes) continue;
			int internal = c.connector_type == DRM_MODE_CONNECTOR_eDP ||
				c.connector_type == DRM_MODE_CONNECTOR_LVDS ||
				c.connector_type == DRM_MODE_CONNECTOR_DSI;
			if (pass == 0 && !internal) continue;
			struct drm_mode_modeinfo *modes = calloc(c.count_modes, sizeof *modes);
			uint32_t *cencs = calloc(c.count_encoders ? c.count_encoders : 1, 4);
			uint32_t nm = c.count_modes, ne = c.count_encoders;
			c.modes_ptr = (uintptr_t)modes;
			c.encoders_ptr = (uintptr_t)cencs;
			c.count_props = 0;
			c.props_ptr = c.prop_values_ptr = 0;
			if (xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.count_modes > nm || c.count_encoders > ne) {
				free(modes); free(cencs); continue;
			}
			struct drm_mode_modeinfo *m = &modes[0];
			for (uint32_t j = 0; j < c.count_modes; j++)
				if (modes[j].type & DRM_MODE_TYPE_PREFERRED) { m = &modes[j]; break; }
			uint32_t crtc = 0;
			if (c.encoder_id) {
				struct drm_mode_get_encoder e = { .encoder_id = c.encoder_id };
				if (!xioctl(k->fd, DRM_IOCTL_MODE_GETENCODER, &e)) crtc = e.crtc_id;
			}
			for (uint32_t j = 0; !crtc && j < c.count_encoders; j++) {
				struct drm_mode_get_encoder e = { .encoder_id = cencs[j] };
				if (xioctl(k->fd, DRM_IOCTL_MODE_GETENCODER, &e)) continue;
				for (uint32_t q = 0; q < res.count_crtcs; q++)
					if (e.possible_crtcs & (1u << q)) { crtc = crtcs[q]; break; }
			}
			if (crtc) {
				k->mode = *m;
				k->crtc_id = crtc;
				k->conn_id = c.connector_id;
				k->mm_w = c.mm_width;
				k->mm_h = c.mm_height;
				static const char *const names[] = { "Unknown", "VGA", "DVI-I", "DVI-D", "DVI-A", "Composite", "SVIDEO", "LVDS",
					"Component", "DIN", "DP", "HDMI-A", "HDMI-B", "TV", "eDP", "Virtual", "DSI", "DPI", "Writeback", "SPI", "USB" };
				snprintf(k->conn_name, sizeof k->conn_name, "%s-%u",
					c.connector_type < sizeof names / sizeof *names ? names[c.connector_type] : "Unknown", c.connector_type_id);
				ok = 0;
			}
			free(modes); free(cencs);
		}
	}
out:
	free(conns); free(crtcs); free(encs); free(fbs);
	return ok;
}

static int make_buffer(struct kms *k, struct kbuf *b)
{
	struct drm_mode_create_dumb cd = { .width = k->width, .height = k->height, .bpp = 32 };
	if (xioctl(k->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) return -1;
	b->handle = cd.handle;
	b->pitch = cd.pitch;
	b->size = cd.size;
	struct drm_mode_fb_cmd fb = { .width = k->width, .height = k->height, .pitch = b->pitch,
		.bpp = 32, .depth = 24, .handle = b->handle };
	if (xioctl(k->fd, DRM_IOCTL_MODE_ADDFB, &fb)) return -1;
	b->fb_id = fb.fb_id;
	struct drm_mode_map_dumb md = { .handle = b->handle };
	if (xioctl(k->fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) return -1;
	b->map = mmap(NULL, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, k->fd, md.offset);
	if (b->map == MAP_FAILED) { b->map = NULL; return -1; }
	b->full = 1;
	return 0;
}

static void free_buffer(struct kms *k, struct kbuf *b, int keep_image)
{
	if (b->map) munmap(b->map, b->size);
	if (b->fb_id) {
		if (keep_image) {
			struct drm_mode_closefb cf = { .fb_id = b->fb_id };
			if (xioctl(k->fd, DRM_IOCTL_MODE_CLOSEFB, &cf)) xioctl(k->fd, DRM_IOCTL_MODE_RMFB, &b->fb_id);
		} else {
			xioctl(k->fd, DRM_IOCTL_MODE_RMFB, &b->fb_id);
		}
	}
	if (b->handle) {
		struct drm_mode_destroy_dumb dd = { .handle = b->handle };
		xioctl(k->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
	}
	memset(b, 0, sizeof *b);
}

void kms_close(struct kms *k, int keep_image)
{
	if (k->fd <= 0) return;
	/* The buffer on screen stays (CLOSEFB) so the next program sees the
	   last picture; the other one can go. */
	for (int i = 0; i < 2; i++)
		free_buffer(k, &k->buf[i], keep_image && k->modeset_done && i == k->shown);
	xioctl(k->fd, DRM_IOCTL_DROP_MASTER, NULL);
	close(k->fd);
	memset(k, 0, sizeof *k);
	k->fd = -1;
}

static int try_card(struct kms *k, const char *path, int want_real)
{
	int fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0) return -1;
	char drv[32];
	driver_name(fd, drv, sizeof drv);
	int is_fw = !strcmp(drv, "simpledrm") || !strcmp(drv, "efidrm");
	if (want_real && is_fw) { close(fd); return -1; }
	memset(k, 0, sizeof *k);
	k->fd = fd;
	snprintf(k->driver, sizeof k->driver, "%s", drv);
	snprintf(k->path, sizeof k->path, "%s", path);
	xioctl(fd, DRM_IOCTL_SET_MASTER, NULL);
	if (pick_output(k)) goto fail;
	k->width = k->mode.hdisplay;
	k->height = k->mode.vdisplay;
	if (make_buffer(k, &k->buf[0]) || make_buffer(k, &k->buf[1])) goto fail;
	return 0;
fail:
	k->modeset_done = 0;
	kms_close(k, 0);
	return -1;
}

static int scan(struct kms *k, int want_real)
{
	for (int i = 0; i < 8; i++) {
		char p[32];
		snprintf(p, sizeof p, "/dev/dri/card%d", i);
		if (access(p, F_OK)) continue;
		if (try_card(k, p, want_real) == 0) return 0;
	}
	return -1;
}

int kms_open(struct kms *k, int wait_ms)
{
	for (int waited = 0;; waited += 20) {
		if (scan(k, 1) == 0 || scan(k, 0) == 0) return 0;
		if (waited >= wait_ms) return -1;
		struct timespec t = { 0, 20 * 1000000L };
		nanosleep(&t, NULL);
	}
}

static void copy_rect(const struct kms *k, struct kbuf *b, const uint32_t *pix, struct rect r)
{
	r = rect_clip(r, k->width, k->height);
	for (int y = r.y; y < r.y + r.h; y++)
		memcpy(b->map + (size_t)y * b->pitch + (size_t)r.x * 4,
		       pix + (size_t)y * k->width + r.x, (size_t)r.w * 4);
}

/* Bring buffer b up to date with the shadow: everything if it never got a
   picture, else what it lacks plus the new damage. */
static void fill_buffer(struct kms *k, struct kbuf *b, const uint32_t *pix, const struct region *damage, struct region *copied)
{
	region_clear(copied);
	if (b->full) {
		region_add(copied, (struct rect){ 0, 0, k->width, k->height });
	} else {
		region_add_region(copied, &b->stale);
		region_add_region(copied, damage);
	}
	for (int i = 0; i < copied->n; i++) copy_rect(k, b, pix, copied->r[i]);
	b->full = 0;
	region_clear(&b->stale);
}

static int set_crtc(struct kms *k, int which)
{
	struct drm_mode_crtc sc = { .crtc_id = k->crtc_id, .fb_id = k->buf[which].fb_id,
		.set_connectors_ptr = (uintptr_t)&k->conn_id, .count_connectors = 1,
		.mode = k->mode, .mode_valid = 1 };
	return xioctl(k->fd, DRM_IOCTL_MODE_SETCRTC, &sc);
}

static void dirty(struct kms *k, int which, const struct region *r)
{
	struct drm_clip_rect clips[REGION_MAX];
	for (int i = 0; i < r->n; i++) {
		struct rect a = rect_clip(r->r[i], k->width, k->height);
		clips[i] = (struct drm_clip_rect){ a.x, a.y, a.x + a.w, a.y + a.h };
	}
	struct drm_mode_fb_dirty_cmd d = { .fb_id = k->buf[which].fb_id, .num_clips = r->n, .clips_ptr = (uintptr_t)clips };
	xioctl(k->fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

int kms_present(struct kms *k, const uint32_t *pix, const struct region *damage)
{
	if (k->flip_pending) return 1;
	struct region copied;

	if (!k->modeset_done) {                      /* the first picture */
		fill_buffer(k, &k->buf[0], pix, damage, &copied);
		if (set_crtc(k, 0)) { fprintf(stderr, "vcomp: setting the video mode failed: %s\n", strerror(errno)); return -1; }
		k->modeset_done = 1;
		k->shown = 0;
		region_add(&k->buf[1].stale, (struct rect){ 0, 0, k->width, k->height });
		k->flips++;
		return 0;
	}

	if (!k->blit_mode) {
		int t = !k->shown;
		struct kbuf *o = &k->buf[k->shown];
		fill_buffer(k, &k->buf[t], pix, damage, &copied);
		struct drm_mode_crtc_page_flip pf = { .crtc_id = k->crtc_id, .fb_id = k->buf[t].fb_id,
			.flags = DRM_MODE_PAGE_FLIP_EVENT, .user_data = 1 };
		if (xioctl(k->fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf) == 0) {
			k->flip_pending = 1;
			k->target = t;
			k->flip_sent_ms = mono_ms();
			region_add_region(&o->stale, damage);   /* the shown one lacks this frame */
			return 0;
		}
		if (errno == ENODEV) return -1;
		fprintf(stderr, "vcomp: page flip failed (%s); copying straight into the shown buffer instead\n", strerror(errno));
		k->blit_mode = 1;
		/* buffer t now holds the new picture but is not shown; make the shown one complete. */
		k->buf[t].full = 1;
		o->full = 1;
	}

	struct kbuf *b = &k->buf[k->shown];
	fill_buffer(k, b, pix, damage, &copied);
	dirty(k, k->shown, &copied);
	k->flips++;
	return 0;
}

int kms_present_fb(struct kms *k, uint32_t fb_id)
{
	if (k->flip_pending) return 1;
	k->gpu_mode = 1;
	struct drm_mode_crtc sc = { .crtc_id = k->crtc_id, .fb_id = fb_id,
		.set_connectors_ptr = (uintptr_t)&k->conn_id, .count_connectors = 1,
		.mode = k->mode, .mode_valid = 1 };
	if (!k->modeset_done) {                      /* the first picture (or the first after the screen came back) */
		if (xioctl(k->fd, DRM_IOCTL_MODE_SETCRTC, &sc)) { fprintf(stderr, "vcomp: setting the video mode failed: %s\n", strerror(errno)); return -1; }
		k->modeset_done = 1;
		k->flips++;
		return 0;
	}
	struct drm_mode_crtc_page_flip pf = { .crtc_id = k->crtc_id, .fb_id = fb_id, .flags = DRM_MODE_PAGE_FLIP_EVENT, .user_data = 1 };
	if (xioctl(k->fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf) == 0) {
		k->flip_pending = 1;
		k->flip_sent_ms = mono_ms();
		return 0;
	}
	if (errno == ENODEV) return -1;
	fprintf(stderr, "vcomp: page flip failed (%s); setting the video mode for every frame instead\n", strerror(errno));
	if (xioctl(k->fd, DRM_IOCTL_MODE_SETCRTC, &sc)) return -1;
	k->blit_mode = 1;
	k->flips++;
	return 0;
}

void kms_release(struct kms *k)
{
	if (k->fd <= 0) return;
	k->flip_pending = 0;                         /* a flip still on its way is of no interest any more */
	xioctl(k->fd, DRM_IOCTL_DROP_MASTER, NULL);
}

int kms_take(struct kms *k)
{
	if (k->fd <= 0) return -1;
	if (xioctl(k->fd, DRM_IOCTL_SET_MASTER, NULL)) return -1;
	/* The other program set its own video mode and picture: start again from the whole picture. */
	k->modeset_done = 0;
	k->flip_pending = 0;
	k->shown = 0;
	k->blit_mode = 0;
	k->buf[0].full = k->buf[1].full = 1;
	region_clear(&k->buf[0].stale);
	region_clear(&k->buf[1].stale);
	return 0;
}

int kms_events(struct kms *k)
{
	char buf[1024];
	int landed = 0;
	for (;;) {
		ssize_t n = read(k->fd, buf, sizeof buf);
		if (n <= 0) break;
		for (ssize_t off = 0; off + (ssize_t)sizeof(struct drm_event) <= n;) {
			struct drm_event *e = (struct drm_event *)(buf + off);
			if (e->length < sizeof *e) break;
			if (e->type == DRM_EVENT_FLIP_COMPLETE && k->flip_pending) {
				k->flip_pending = 0;
				k->shown = k->target;
				k->flips++;
				landed = 1;
			}
			off += e->length;
		}
	}
	return landed;
}

int kms_watchdog(struct kms *k, long now_ms)
{
	if (!k->flip_pending || now_ms - k->flip_sent_ms < 1000) return 0;
	if (k->gpu_mode) {                           /* the next frame sets the video mode again, which needs no flip event */
		fprintf(stderr, "vcomp: a page flip did not complete within a second; setting the video mode again\n");
		k->flip_pending = 0;
		k->modeset_done = 0;
		return 1;
	}
	fprintf(stderr, "vcomp: a page flip did not complete within a second; copying straight into the shown buffer from now on\n");
	k->blit_mode = 1;
	k->flip_pending = 0;
	/* We cannot know which buffer is on screen now: set one explicitly. */
	k->buf[0].full = k->buf[1].full = 1;
	set_crtc(k, k->shown);
	return 1;
}
