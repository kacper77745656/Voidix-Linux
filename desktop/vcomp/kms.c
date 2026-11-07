/* The screen through raw DRM/KMS calls. See kms.h. */
#define _GNU_SOURCE
#include "kms.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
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

void kms_close(struct kms *k)
{
	if (k->fd <= 0) return;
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
	return 0;
fail:
	k->modeset_done = 0;
	kms_close(k);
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

int kms_present_fb(struct kms *k, uint32_t fb_id)
{
	if (k->flip_pending) return 1;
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
	k->blit_mode = 0;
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
	fprintf(stderr, "vcomp: a page flip did not complete within a second; setting the video mode again\n");
	k->flip_pending = 0;                         /* the next frame sets the video mode again, which needs no flip event */
	k->modeset_done = 0;
	return 1;
}
