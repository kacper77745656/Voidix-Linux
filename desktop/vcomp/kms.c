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
#include <sys/mman.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include "draw.h"

static void cursor_apply(struct kms *k);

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

static int is_internal(uint32_t type)
{
	return type == DRM_MODE_CONNECTOR_eDP || type == DRM_MODE_CONNECTOR_LVDS || type == DRM_MODE_CONNECTOR_DSI;
}

/* Pick a connected output and its mode and CRTC: the built-in panel first, then any that is connected, last one that cannot
   tell (3: some old VGA and DVI outputs). */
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
	for (int pass = 0; pass < 3 && ok; pass++) {
		for (uint32_t i = 0; i < res.count_connectors && ok; i++) {
			struct drm_mode_get_connector c = { .connector_id = conns[i] };
			if (xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
			if (c.connection != (pass == 2 ? 3 : 1) || !c.count_modes) continue;
			int internal = is_internal(c.connector_type);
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
				k->internal = internal;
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
	kms_cursor_free(k);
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
		if (scan(k, 1) == 0) return 0;
		/* The firmware's screen is there from the start, but nothing can be drawn on it: only when no other came. (Until
		   2026-12-25 it was taken at once: on a PC whose driver was still loading the desktop then ended.) */
		if (waited >= wait_ms) return scan(k, 0);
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
		cursor_apply(k);                             /* the pointer again, after the screen was someone else's */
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
	if (k->cur.ok && !k->cur.hidden) {           /* the pointer must not stay on the terminal's screen */
		struct drm_mode_cursor2 c = { .flags = DRM_MODE_CURSOR_BO, .crtc_id = k->crtc_id };
		xioctl(k->fd, DRM_IOCTL_MODE_CURSOR2, &c);
	}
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

int kms_replugged(struct kms *k)
{
	if (k->fd <= 0 || k->internal) return 0;
	struct drm_mode_get_connector c = { .connector_id = k->conn_id };      /* (no room for modes: the kernel looks again) */
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) return 0;
	int gone = c.connection == 2, back = k->unplugged && !gone;
	if (gone && !k->unplugged) fprintf(stderr, "vcomp: %s: the screen is off or unplugged\n", k->conn_name);
	k->unplugged = gone;
	if (!back) return 0;
	fprintf(stderr, "vcomp: %s: the screen is back: setting the video mode again\n", k->conn_name);
	k->modeset_done = 0;
	k->flip_pending = 0;
	k->blit_mode = 0;
	return 1;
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
			if (e->type == DRM_EVENT_FLIP_COMPLETE && e->length >= sizeof(struct drm_event_vblank)) {
				const struct drm_event_vblank *vb = (const struct drm_event_vblank *)e;
				if (vb->user_data == 2) {                        /* the external screen's (kms_ext_present_fb) */
					if (k->ext.flip_pending) { k->ext.flip_pending = 0; k->ext.flips++; k->ext.landed = 1; }
				} else if (k->flip_pending) {
					k->flip_pending = 0;
					k->flips++;
					landed = 1;
				}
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

/* ---- the hardware pointer ------------------------------------------------------------------------------------------------ */

static void cur_apply(int fd, uint32_t crtc, struct kcur *c)
{
	if (!c->ok || !crtc) return;
	int i = c->kind;
	struct drm_mode_cursor2 a = { .flags = DRM_MODE_CURSOR_BO, .crtc_id = crtc,
		.width = c->hidden ? 0 : (uint32_t)c->size, .height = c->hidden ? 0 : (uint32_t)c->size,
		.handle = c->hidden ? 0 : c->handle[i], .hot_x = c->hot_x[i], .hot_y = c->hot_y[i] };
	if (xioctl(fd, DRM_IOCTL_MODE_CURSOR2, &a)) fprintf(stderr, "vcomp: the hardware pointer: %s\n", strerror(errno));
	if (!c->hidden) {
		struct drm_mode_cursor m = { .flags = DRM_MODE_CURSOR_MOVE, .crtc_id = crtc, .x = c->x - c->hot_x[i], .y = c->y - c->hot_y[i] };
		xioctl(fd, DRM_IOCTL_MODE_CURSOR, &m);
	}
}

static void cur_free(int fd, uint32_t crtc, struct kcur *c)
{
	if (fd > 0 && c->n && crtc) {
		struct drm_mode_cursor2 a = { .flags = DRM_MODE_CURSOR_BO, .crtc_id = crtc };
		xioctl(fd, DRM_IOCTL_MODE_CURSOR2, &a);
	}
	for (int i = 0; i < c->n; i++) {
		struct drm_mode_destroy_dumb dd = { .handle = c->handle[i] };
		if (c->handle[i]) xioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
		c->handle[i] = 0;
	}
	c->n = 0;
	c->ok = 0;
}

/* One buffer per shape, then the first shape on `crtc`. 0 if the display shows it. */
static int cur_make(int fd, uint32_t crtc, struct kcur *c, const struct sprite *shapes, int n, const char *where)
{
	c->ok = 0;
	if (n < 1 || n > 8 || access("/etc/voidix/vcomp-no-hwcursor", F_OK) == 0) return -1;
	int need = 0;
	for (int i = 0; i < n; i++) { if (shapes[i].w > need) need = shapes[i].w; if (shapes[i].h > need) need = shapes[i].h; }
	struct drm_get_cap cw = { .capability = DRM_CAP_CURSOR_WIDTH }, ch = { .capability = DRM_CAP_CURSOR_HEIGHT };
	uint64_t maxw = xioctl(fd, DRM_IOCTL_GET_CAP, &cw) ? 64 : cw.value, maxh = xioctl(fd, DRM_IOCTL_GET_CAP, &ch) ? 64 : ch.value;
	int size = 0;
	for (int s = 64; s <= 256; s *= 2) if (s >= need && (uint64_t)s <= maxw && (uint64_t)s <= maxh) { size = s; break; }
	if (!size) { fprintf(stderr, "vcomp: the hardware pointer cannot be %dx%d on %s (largest %llux%llu): drawn instead\n", need, need, where,
	                     (unsigned long long)maxw, (unsigned long long)maxh); return -1; }
	c->size = size;
	for (int i = 0; i < n; i++) {
		struct drm_mode_create_dumb cd = { .width = (uint32_t)size, .height = (uint32_t)size, .bpp = 32 };
		if (xioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) goto fail;
		c->handle[i] = cd.handle;
		c->n = i + 1;
		struct drm_mode_map_dumb md = { .handle = cd.handle };
		if (xioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) goto fail;
		uint8_t *map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
		if (map == MAP_FAILED) goto fail;
		memset(map, 0, cd.size);
		const struct sprite *sp = &shapes[i];
		for (int y = 0; y < sp->h && y < size; y++) {
			uint32_t *row = (uint32_t *)(map + (size_t)y * cd.pitch);
			for (int x = 0; x < sp->w && x < size; x++) {
				uint32_t p = sp->argb[(size_t)y * sp->w + x], a = p >> 24;   /* the display wants premultiplied alpha */
				uint32_t r = ((p >> 16) & 255) * a / 255, g = ((p >> 8) & 255) * a / 255, b = (p & 255) * a / 255;
				row[x] = a << 24 | r << 16 | g << 8 | b;
			}
		}
		munmap(map, cd.size);
		c->hot_x[i] = sp->hot_x;
		c->hot_y[i] = sp->hot_y;
	}
	c->ok = 1;
	c->kind = 0;
	c->hidden = 0;
	struct drm_mode_cursor2 a = { .flags = DRM_MODE_CURSOR_BO, .crtc_id = crtc, .width = (uint32_t)size, .height = (uint32_t)size,
		.handle = c->handle[0], .hot_x = c->hot_x[0], .hot_y = c->hot_y[0] };
	if (xioctl(fd, DRM_IOCTL_MODE_CURSOR2, &a)) { fprintf(stderr, "vcomp: %s refuses a hardware pointer (%s): drawn instead\n", where, strerror(errno)); goto fail; }
	fprintf(stderr, "vcomp: hardware pointer on %s (%dx%d, %d shapes)\n", where, size, size, n);
	return 0;
fail:
	c->ok = 0;
	cur_free(fd, crtc, c);
	return -1;
}

static void cur_move(int fd, uint32_t crtc, struct kcur *c, int x, int y)
{
	c->x = x;
	c->y = y;
	if (!c->ok || c->hidden || !crtc) return;
	int i = c->kind;
	struct drm_mode_cursor m = { .flags = DRM_MODE_CURSOR_MOVE, .crtc_id = crtc, .x = x - c->hot_x[i], .y = y - c->hot_y[i] };
	xioctl(fd, DRM_IOCTL_MODE_CURSOR, &m);
}

static void cursor_apply(struct kms *k) { cur_apply(k->fd, k->crtc_id, &k->cur); }
int kms_cursor_init(struct kms *k, const struct sprite *shapes, int n) { return cur_make(k->fd, k->crtc_id, &k->cur, shapes, n, k->conn_name); }
void kms_cursor_move(struct kms *k, int x, int y) { cur_move(k->fd, k->crtc_id, &k->cur, x, y); }
void kms_cursor_shape(struct kms *k, int kind)
{
	if (kind < 0 || kind >= k->cur.n || kind == k->cur.kind) return;
	k->cur.kind = kind;
	cursor_apply(k);
}
void kms_cursor_show(struct kms *k, int on)
{
	if (!k->cur.ok || k->cur.hidden == !on) return;
	k->cur.hidden = !on;
	cursor_apply(k);
}
void kms_cursor_free(struct kms *k) { cur_free(k->fd, k->crtc_id, &k->cur); }

/* ---- the external screen (mirrored) --------------------------------------------------------------------------------------- */

static void conn_name(char *out, size_t n, uint32_t type, uint32_t type_id)
{
	static const char *const names[] = { "Unknown", "VGA", "DVI-I", "DVI-D", "DVI-A", "Composite", "SVIDEO", "LVDS",
		"Component", "DIN", "DP", "HDMI-A", "HDMI-B", "TV", "eDP", "Virtual", "DSI", "DPI", "Writeback", "SPI", "USB" };
	snprintf(out, n, "%s-%u", type < sizeof names / sizeof *names ? names[type] : "Unknown", type_id);
}

/* What a probe found: the first connected screen that is not the laptop's own (its connector), its best mode and a CRTC
   other than the laptop's. */
struct found { uint32_t conn, crtc; struct drm_mode_modeinfo mode; int mm_w, mm_h; char name[32]; };

static int find_external(struct kms *k, struct found *f)
{
	struct drm_mode_card_res res = { 0 };
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) || !res.count_connectors || !res.count_crtcs) return -1;
	uint32_t *conns = calloc(res.count_connectors, 4), *crtcs = calloc(res.count_crtcs, 4);
	uint32_t *encs = calloc(res.count_encoders ? res.count_encoders : 1, 4), *fbs = calloc(res.count_fbs ? res.count_fbs : 1, 4);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.encoder_id_ptr = (uintptr_t)encs;
	res.fb_id_ptr = (uintptr_t)fbs;
	int ok = -1;
	if (!conns || !crtcs || !encs || !fbs || xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) goto out;
	for (uint32_t i = 0; i < res.count_connectors && ok; i++) {
		if (conns[i] == k->conn_id) continue;
		struct drm_mode_get_connector c = { .connector_id = conns[i] };
		if (xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;      /* (this call also makes the kernel look again) */
		if (c.connection != 1 || !c.count_modes || is_internal(c.connector_type)) continue;
		struct drm_mode_modeinfo *modes = calloc(c.count_modes, sizeof *modes);
		uint32_t *cencs = calloc(c.count_encoders ? c.count_encoders : 1, 4);
		uint32_t nm = c.count_modes, ne = c.count_encoders;
		c.modes_ptr = (uintptr_t)modes;
		c.encoders_ptr = (uintptr_t)cencs;
		c.count_props = 0;
		c.props_ptr = c.prop_values_ptr = 0;
		if (!modes || !cencs || xioctl(k->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.count_modes > nm || c.count_encoders > ne || !c.count_modes) {
			free(modes); free(cencs); continue;
		}
		struct drm_mode_modeinfo *m = &modes[0];                   /* the screen's own best mode */
		for (uint32_t j = 0; j < c.count_modes; j++)
			if (modes[j].type & DRM_MODE_TYPE_PREFERRED) { m = &modes[j]; break; }
		uint32_t crtc = 0;
		if (c.encoder_id) {                                         /* the CRTC the firmware or the last user wired it to */
			struct drm_mode_get_encoder e = { .encoder_id = c.encoder_id };
			if (!xioctl(k->fd, DRM_IOCTL_MODE_GETENCODER, &e) && e.crtc_id != k->crtc_id) crtc = e.crtc_id;
		}
		for (uint32_t j = 0; !crtc && j < c.count_encoders; j++) {
			struct drm_mode_get_encoder e = { .encoder_id = cencs[j] };
			if (xioctl(k->fd, DRM_IOCTL_MODE_GETENCODER, &e)) continue;
			for (uint32_t q = 0; q < res.count_crtcs; q++)
				if ((e.possible_crtcs & (1u << q)) && crtcs[q] != k->crtc_id) { crtc = crtcs[q]; break; }
		}
		if (crtc) {
			f->conn = c.connector_id;
			f->crtc = crtc;
			f->mode = *m;
			f->mm_w = c.mm_width;
			f->mm_h = c.mm_height;
			conn_name(f->name, sizeof f->name, c.connector_type, c.connector_type_id);
			ok = 0;
		}
		free(modes); free(cencs);
	}
out:
	free(conns); free(crtcs); free(encs); free(fbs);
	return ok;
}

static void ext_disable(struct kms *k)
{
	struct kms_ext *x = &k->ext;
	if (!x->crtc_id) return;
	cur_free(k->fd, x->crtc_id, &x->cur);
	struct drm_mode_crtc sc = { .crtc_id = x->crtc_id };          /* no framebuffer, no connectors: the output is off */
	if (xioctl(k->fd, DRM_IOCTL_MODE_SETCRTC, &sc)) fprintf(stderr, "vcomp: switching %s off failed: %s\n", x->conn_name, strerror(errno));
}

int kms_ext_probe(struct kms *k)
{
	struct kms_ext *x = &k->ext;
	struct found f;
	memset(&f, 0, sizeof f);
	int have = find_external(k, &f) == 0;
	if (x->on && have && f.conn == x->conn_id && f.crtc == x->crtc_id && !memcmp(&f.mode, &x->mode, sizeof f.mode)) return 0;
	int was = x->on;
	if (was) {
		fprintf(stderr, "vcomp: external screen %s %s\n", x->conn_name, have ? "changed" : "unplugged");
		ext_disable(k);
		memset(x, 0, sizeof *x);
	}
	if (!have) return was ? -1 : 0;
	x->on = 1;
	x->conn_id = f.conn;
	x->crtc_id = f.crtc;
	x->mode = f.mode;
	x->width = f.mode.hdisplay;
	x->height = f.mode.vdisplay;
	x->mm_w = f.mm_w;
	x->mm_h = f.mm_h;
	snprintf(x->conn_name, sizeof x->conn_name, "%s", f.name);
	fprintf(stderr, "vcomp: external screen %s: %dx%d at %u Hz (%s), mirrored\n", x->conn_name, x->width, x->height, f.mode.vrefresh, f.mode.name);
	return 1;
}

int kms_ext_present_fb(struct kms *k, uint32_t fb_id)
{
	struct kms_ext *x = &k->ext;
	if (!x->on) return -1;
	if (x->flip_pending) return 1;
	if (!x->modeset_done) {
		struct drm_mode_crtc sc = { .crtc_id = x->crtc_id, .fb_id = fb_id, .set_connectors_ptr = (uintptr_t)&x->conn_id,
			.count_connectors = 1, .mode = x->mode, .mode_valid = 1 };
		if (xioctl(k->fd, DRM_IOCTL_MODE_SETCRTC, &sc)) {
			fprintf(stderr, "vcomp: setting %s's video mode failed: %s\n", x->conn_name, strerror(errno));
			return -1;
		}
		x->modeset_done = 1;
		cur_apply(k->fd, x->crtc_id, &x->cur);
		x->flips++;
		return 0;
	}
	struct drm_mode_crtc_page_flip pf = { .crtc_id = x->crtc_id, .fb_id = fb_id, .flags = DRM_MODE_PAGE_FLIP_EVENT, .user_data = 2 };
	if (xioctl(k->fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf) == 0) {
		x->flip_pending = 1;
		x->flip_sent_ms = mono_ms();
		return 0;
	}
	if (errno == ENODEV) return -1;
	x->modeset_done = 0;                                           /* (a mode set needs no flip: try that next time) */
	return -1;
}

void kms_ext_off(struct kms *k)
{
	struct kms_ext *x = &k->ext;
	if (!x->on) return;
	ext_disable(k);
	fprintf(stderr, "vcomp: external screen %s switched off\n", x->conn_name);
	memset(x, 0, sizeof *x);
}

int kms_ext_watchdog(struct kms *k, long now_ms)
{
	struct kms_ext *x = &k->ext;
	if (!x->on || !x->flip_pending || now_ms - x->flip_sent_ms < 1000) return 0;
	fprintf(stderr, "vcomp: a page flip on %s did not complete within a second; setting its video mode again\n", x->conn_name);
	x->flip_pending = 0;
	x->modeset_done = 0;
	return 1;
}

int kms_ext_cursor_init(struct kms *k, const struct sprite *shapes, int n)
{
	if (!k->ext.on) return -1;
	return cur_make(k->fd, k->ext.crtc_id, &k->ext.cur, shapes, n, k->ext.conn_name);
}
void kms_ext_cursor_move(struct kms *k, int x, int y) { if (k->ext.on) cur_move(k->fd, k->ext.crtc_id, &k->ext.cur, x, y); }
void kms_ext_cursor_shape(struct kms *k, int kind)
{
	struct kcur *c = &k->ext.cur;
	if (!k->ext.on || kind < 0 || kind >= c->n || kind == c->kind) return;
	c->kind = kind;
	if (k->ext.modeset_done) cur_apply(k->fd, k->ext.crtc_id, c);
}
void kms_ext_cursor_show(struct kms *k, int on)
{
	struct kcur *c = &k->ext.cur;
	if (!k->ext.on || !c->ok || c->hidden == !on) return;
	c->hidden = !on;
	if (k->ext.modeset_done) cur_apply(k->fd, k->ext.crtc_id, c);
}
void kms_ext_cursor_free(struct kms *k) { if (k->ext.on) cur_free(k->fd, k->ext.crtc_id, &k->ext.cur); }

/* ---- device messages ------------------------------------------------------------------------------------------------------- */

int kms_uevent_open(void)
{
	int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (fd < 0) return -1;
	struct sockaddr_nl a = { .nl_family = AF_NETLINK, .nl_groups = 1 };   /* group 1: the kernel's own messages */
	if (bind(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); return -1; }
	return fd;
}

int kms_uevent_drm(int fd)
{
	int drm = 0;
	char buf[4096];
	for (;;) {
		struct sockaddr_nl from;
		socklen_t fl = sizeof from;
		ssize_t n = recvfrom(fd, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &fl);
		if (n <= 0) break;
		if (from.nl_pid != 0) continue;                             /* only the kernel's own (not a program pretending) */
		buf[n] = 0;
		for (ssize_t i = 0; i < n; i += (ssize_t)strlen(buf + i) + 1)   /* "ACTION@path\0KEY=value\0..." */
			if (!strcmp(buf + i, "SUBSYSTEM=drm")) drm = 1;
	}
	return drm;
}

/* ---- the layouts the screen's main plane takes (2026-11-23, tiled screen buffers) ----------------------------------------- */

#define PLANE_TYPE_PRIMARY 1          /* the plane property "type": 0 overlay, 1 primary, 2 cursor (the kernel's enum) */

/* A plane's property by name: its value (for IN_FORMATS the number of the blob that holds the list). 0 if found. */
int kms_in_formats(const uint8_t *data, size_t len, uint32_t fourcc, uint64_t *out, int max)
{
	if (len < sizeof(struct drm_format_modifier_blob)) return -1;
	struct drm_format_modifier_blob h;
	memcpy(&h, data, sizeof h);
	if ((uint64_t)h.formats_offset + (uint64_t)h.count_formats * 4 > len ||
	    (uint64_t)h.modifiers_offset + (uint64_t)h.count_modifiers * sizeof(struct drm_format_modifier) > len) return -1;
	int fi = -1, n = 0;
	for (uint32_t f = 0; f < h.count_formats && fi < 0; f++) {
		uint32_t v;
		memcpy(&v, data + h.formats_offset + 4 * (size_t)f, 4);
		if (v == fourcc) fi = (int)f;
	}
	if (fi < 0) return 0;
	for (uint32_t m = 0; m < h.count_modifiers && n < max; m++) {
		struct drm_format_modifier dm;
		memcpy(&dm, data + h.modifiers_offset + sizeof dm * (size_t)m, sizeof dm);
		if ((uint64_t)fi < dm.offset || (uint64_t)fi >= (uint64_t)dm.offset + 64) continue;
		if (dm.formats & (1ull << ((uint64_t)fi - dm.offset))) out[n++] = dm.modifier;
	}
	return n;
}

static int plane_prop(int fd, uint32_t plane, const char *name, uint64_t *val)
{
	struct drm_mode_obj_get_properties op = { .obj_id = plane, .obj_type = DRM_MODE_OBJECT_PLANE };
	if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) || !op.count_props || op.count_props > 64) return -1;
	uint32_t ids[64];
	uint64_t vals[64];
	op.props_ptr = (uint64_t)(uintptr_t)ids;
	op.prop_values_ptr = (uint64_t)(uintptr_t)vals;
	if (xioctl(fd, DRM_IOCTL_MODE_OBJ_GETPROPERTIES, &op) || op.count_props > 64) return -1;
	for (uint32_t i = 0; i < op.count_props; i++) {
		struct drm_mode_get_property gp = { .prop_id = ids[i] };
		if (xioctl(fd, DRM_IOCTL_MODE_GETPROPERTY, &gp)) continue;
		gp.name[DRM_PROP_NAME_LEN - 1] = 0;
		if (!strcmp(gp.name, name)) { *val = vals[i]; return 0; }
	}
	return -1;
}

int kms_plane_modifiers(struct kms *k, uint32_t fourcc, uint64_t *out, int max)
{
	int n = -1;
	struct drm_set_client_cap cap = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
	if (xioctl(k->fd, DRM_IOCTL_SET_CLIENT_CAP, &cap)) return -1;
	/* which CRTC ours is in the card's list (planes name the CRTCs they can serve by that place) */
	struct drm_mode_card_res res = { 0 };
	uint32_t crtcs[32];
	int idx = -1;
	if (!xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &res) && res.count_crtcs > 0 && res.count_crtcs <= 32) {
		struct drm_mode_card_res r2 = { 0 };
		r2.crtc_id_ptr = (uint64_t)(uintptr_t)crtcs;
		r2.count_crtcs = res.count_crtcs;
		if (!xioctl(k->fd, DRM_IOCTL_MODE_GETRESOURCES, &r2))
			for (uint32_t i = 0; i < r2.count_crtcs && i < 32; i++) if (crtcs[i] == k->crtc_id) idx = (int)i;
	}
	struct drm_mode_get_plane_res pr = { 0 };
	uint32_t planes[64];
	if (idx < 0 || xioctl(k->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) || !pr.count_planes || pr.count_planes > 64) goto out;
	pr.plane_id_ptr = (uint64_t)(uintptr_t)planes;
	if (xioctl(k->fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr) || pr.count_planes > 64) goto out;
	for (uint32_t i = 0; i < pr.count_planes && n < 0; i++) {
		struct drm_mode_get_plane gp = { .plane_id = planes[i] };
		if (xioctl(k->fd, DRM_IOCTL_MODE_GETPLANE, &gp) || !(gp.possible_crtcs & (1u << idx))) continue;
		uint64_t type = 0, blob = 0;
		if (plane_prop(k->fd, planes[i], "type", &type) || type != PLANE_TYPE_PRIMARY) continue;
		if (plane_prop(k->fd, planes[i], "IN_FORMATS", &blob) || !blob) { n = -1; break; }
		struct drm_mode_get_blob gb = { .blob_id = (uint32_t)blob };
		if (xioctl(k->fd, DRM_IOCTL_MODE_GETPROPBLOB, &gb) || gb.length < sizeof(struct drm_format_modifier_blob) || gb.length > (1u << 20)) break;
		uint8_t *data = malloc(gb.length);
		if (!data) break;
		gb.data = (uint64_t)(uintptr_t)data;
		if (!xioctl(k->fd, DRM_IOCTL_MODE_GETPROPBLOB, &gb)) n = kms_in_formats(data, gb.length, fourcc, out, max);
		free(data);
	}
out:
	cap.value = 0;                               /* back as it was: the rest of vcomp uses the old calls */
	xioctl(k->fd, DRM_IOCTL_SET_CLIENT_CAP, &cap);
	return n;
}
