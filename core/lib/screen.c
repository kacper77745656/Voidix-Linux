/* DRM dumb-buffer display, written against the kernel's own interface
   (no libdrm). See screen.h. */
#define _GNU_SOURCE
#include "screen.h"
#include "font.h"
#include <dirent.h>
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

static void driver_name(int fd, char *out, size_t n)
{
	struct drm_version v = { 0 };
	char name[32] = "";
	v.name = name;
	v.name_len = sizeof name - 1;
	if (xioctl(fd, DRM_IOCTL_VERSION, &v) == 0) snprintf(out, n, "%s", name);
	else snprintf(out, n, "?");
}

/* Pick a connected output and set up a buffer on it. */
static int setup(struct screen *s)
{
	struct drm_mode_card_res res = { 0 };
	if (xioctl(s->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) return -1;
	if (!res.count_connectors || !res.count_crtcs) return -1;
	uint32_t *conns = calloc(res.count_connectors, 4), *crtcs = calloc(res.count_crtcs, 4);
	uint32_t *encs = calloc(res.count_encoders ? res.count_encoders : 1, 4);
	uint32_t *fbs = calloc(res.count_fbs ? res.count_fbs : 1, 4);
	res.connector_id_ptr = (uintptr_t)conns;
	res.crtc_id_ptr = (uintptr_t)crtcs;
	res.encoder_id_ptr = (uintptr_t)encs;
	res.fb_id_ptr = (uintptr_t)fbs;
	int ok = -1;
	if (xioctl(s->fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) goto out;

	/* Prefer the built-in panel (eDP / LVDS / DSI), then anything connected. */
	for (int pass = 0; pass < 2 && ok; pass++) {
		for (uint32_t i = 0; i < res.count_connectors && ok; i++) {
			struct drm_mode_get_connector c = { .connector_id = conns[i] };
			if (xioctl(s->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c)) continue;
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
			if (xioctl(s->fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.count_modes > nm || c.count_encoders > ne) {
				free(modes); free(cencs); continue;
			}
			/* Preferred (native) mode, else the first. */
			struct drm_mode_modeinfo *m = &modes[0];
			for (uint32_t k = 0; k < c.count_modes; k++)
				if (modes[k].type & DRM_MODE_TYPE_PREFERRED) { m = &modes[k]; break; }
			/* CRTC: the one already driving this output, else a free one. */
			uint32_t crtc = 0;
			if (c.encoder_id) {
				struct drm_mode_get_encoder e = { .encoder_id = c.encoder_id };
				if (!xioctl(s->fd, DRM_IOCTL_MODE_GETENCODER, &e)) crtc = e.crtc_id;
			}
			for (uint32_t k = 0; !crtc && k < c.count_encoders; k++) {
				struct drm_mode_get_encoder e = { .encoder_id = cencs[k] };
				if (xioctl(s->fd, DRM_IOCTL_MODE_GETENCODER, &e)) continue;
				for (uint32_t j = 0; j < res.count_crtcs; j++)
					if (e.possible_crtcs & (1u << j)) { crtc = crtcs[j]; break; }
			}
			if (crtc) {
				s->mode = *m;
				s->crtc_id = crtc;
				s->conn_id = c.connector_id;
				ok = 0;
			}
			free(modes); free(cencs);
		}
	}
	if (ok) goto out;
	ok = -1;
	s->width = s->mode.hdisplay;
	s->height = s->mode.vdisplay;

	struct drm_mode_create_dumb cd = { .width = s->width, .height = s->height, .bpp = 32 };
	if (xioctl(s->fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) goto out;
	s->handle = cd.handle;
	s->pitch = cd.pitch;
	s->map_size = cd.size;
	struct drm_mode_fb_cmd fb = { .width = s->width, .height = s->height, .pitch = s->pitch,
		.bpp = 32, .depth = 24, .handle = s->handle };
	if (xioctl(s->fd, DRM_IOCTL_MODE_ADDFB, &fb)) goto out;
	s->fb_id = fb.fb_id;
	struct drm_mode_map_dumb md = { .handle = s->handle };
	if (xioctl(s->fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) goto out;
	s->map = mmap(NULL, s->map_size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, md.offset);
	if (s->map == MAP_FAILED) { s->map = NULL; goto out; }
	/* Keep the large CPU shadow in its own mapping so it is returned as
	 * soon as the rescue display is hidden, regardless of allocator state. */
	s->pix = mmap(NULL, (size_t)s->width * s->height * 4, PROT_READ | PROT_WRITE,
	              MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (s->pix == MAP_FAILED) { s->pix = NULL; goto out; }
	struct drm_mode_crtc sc = { .crtc_id = s->crtc_id, .fb_id = s->fb_id,
		.set_connectors_ptr = (uintptr_t)&s->conn_id, .count_connectors = 1,
		.mode = s->mode, .mode_valid = 1 };
	if (xioctl(s->fd, DRM_IOCTL_MODE_SETCRTC, &sc)) goto out;
	ok = 0;
out:
	free(conns); free(crtcs); free(encs); free(fbs);
	return ok;
}

static int try_card(struct screen *s, const char *path, int want_real)
{
	int fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0) return -1;
	char drv[32];
	driver_name(fd, drv, sizeof drv);
	int is_fw = strcmp(drv, "simpledrm") == 0 || strcmp(drv, "efidrm") == 0;
	if (want_real && is_fw) { close(fd); return -1; }
	memset(s, 0, sizeof *s);
	s->fd = fd;
	snprintf(s->driver, sizeof s->driver, "%s", drv);
	snprintf(s->path, sizeof s->path, "%s", path);
	xioctl(fd, DRM_IOCTL_SET_MASTER, NULL);
	if (setup(s)) { screen_close(s, 0); return -1; }
	return 0;
}

static int scan(struct screen *s, int want_real)
{
	for (int i = 0; i < 8; i++) {
		char p[32];
		snprintf(p, sizeof p, "/dev/dri/card%d", i);
		if (access(p, F_OK)) continue;
		if (try_card(s, p, want_real) == 0) return 0;
	}
	return -1;
}

int screen_open(struct screen *s, int wait_ms)
{
	for (int waited = 0;; waited += 20) {
		if (scan(s, 1) == 0 || scan(s, 0) == 0) {
			s->dx0 = 0; s->dy0 = 0; s->dx1 = s->width; s->dy1 = s->height;
			return 0;
		}
		if (waited >= wait_ms) return -1;
		struct timespec t = { 0, 20 * 1000000L };
		nanosleep(&t, NULL);
	}
}

int screen_upgrade_ready(const struct screen *s)
{
	if (strcmp(s->driver, "simpledrm") && strcmp(s->driver, "efidrm")) return 0;
	for (int i = 0; i < 8; i++) {
		char p[32];
		snprintf(p, sizeof p, "/dev/dri/card%d", i);
		if (!strcmp(p, s->path) || access(p, F_OK)) continue;
		int fd = open(p, O_RDWR | O_CLOEXEC);
		if (fd < 0) continue;
		char drv[32];
		driver_name(fd, drv, sizeof drv);
		close(fd);
		if (strcmp(drv, "simpledrm") && strcmp(drv, "efidrm")) return 1;
	}
	/* The firmware screen disappears when a GPU driver takes over. */
	return access(s->path, F_OK) != 0;
}

void screen_close(struct screen *s, int keep_image)
{
	if (s->fd <= 0 && !s->map && !s->pix) return;
	if (s->map) munmap(s->map, s->map_size);
	if (s->pix) munmap(s->pix, (size_t)s->width * s->height * 4);
	if (s->fb_id) {
		if (keep_image) {
			struct drm_mode_closefb cf = { .fb_id = s->fb_id };
			if (xioctl(s->fd, DRM_IOCTL_MODE_CLOSEFB, &cf)) keep_image = 0;
		}
		if (!keep_image) xioctl(s->fd, DRM_IOCTL_MODE_RMFB, &s->fb_id);
	}
	if (s->handle) {
		struct drm_mode_destroy_dumb dd = { .handle = s->handle };
		xioctl(s->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dd);
	}
	xioctl(s->fd, DRM_IOCTL_DROP_MASTER, NULL);
	close(s->fd);
	memset(s, 0, sizeof *s);
	s->fd = -1;
}

void screen_damage(struct screen *s, int x, int y, int w, int h)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > (int)s->width) w = s->width - x;
	if (y + h > (int)s->height) h = s->height - y;
	if (w <= 0 || h <= 0) return;
	if (s->dx1 == 0) { s->dx0 = x; s->dy0 = y; s->dx1 = x + w; s->dy1 = y + h; return; }
	if (x < s->dx0) s->dx0 = x;
	if (y < s->dy0) s->dy0 = y;
	if (x + w > s->dx1) s->dx1 = x + w;
	if (y + h > s->dy1) s->dy1 = y + h;
}

int screen_flush(struct screen *s)
{
	if (!s->map || s->dx1 == 0) return 0;
	size_t bytes = (size_t)(s->dx1 - s->dx0) * 4;
	for (int y = s->dy0; y < s->dy1; y++)
		memcpy((char *)s->map + (size_t)y * s->pitch + (size_t)s->dx0 * 4,
		       s->pix + (size_t)y * s->width + s->dx0, bytes);
	/* Tell the driver what changed: needed for the firmware screen
	   (simpledrm copies on demand) and for panels in self-refresh (PSR). */
	struct drm_clip_rect clip = { s->dx0, s->dy0, s->dx1, s->dy1 };
	struct drm_mode_fb_dirty_cmd d = { .fb_id = s->fb_id, .num_clips = 1, .clips_ptr = (uintptr_t)&clip };
	s->dx1 = 0;
	if (ioctl(s->fd, DRM_IOCTL_MODE_DIRTYFB, &d) && (errno == ENODEV || errno == EIO)) return -1;
	return 0;
}

void fill_rect(struct screen *s, int x, int y, int w, int h, uint32_t c)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > (int)s->width) w = s->width - x;
	if (y + h > (int)s->height) h = s->height - y;
	if (w <= 0 || h <= 0) return;
	for (int j = 0; j < h; j++) {
		uint32_t *row = s->pix + (size_t)(y + j) * s->width + x;
		for (int i = 0; i < w; i++) row[i] = c;
	}
	screen_damage(s, x, y, w, h);
}

/* Anti-aliased filled circle (4x4 supersampling at the edge). */
void fill_circle(struct screen *s, int cx, int cy, int r, uint32_t c)
{
	for (int y = cy - r - 1; y <= cy + r + 1; y++) {
		if (y < 0 || y >= (int)s->height) continue;
		for (int x = cx - r - 1; x <= cx + r + 1; x++) {
			if (x < 0 || x >= (int)s->width) continue;
			int cover = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					float fx = x + (sx + 0.5f) / 4 - cx - 0.5f, fy = y + (sy + 0.5f) / 4 - cy - 0.5f;
					if (fx * fx + fy * fy <= (float)r * r) cover++;
				}
			if (!cover) continue;
			uint32_t *p = s->pix + (size_t)y * s->width + x;
			if (cover == 16) { *p = c; continue; }
			uint32_t b = *p, out = 0;
			for (int sh = 0; sh <= 16; sh += 8) {
				uint32_t a = (c >> sh) & 255, bb = (b >> sh) & 255;
				out |= ((a * cover + bb * (16 - cover)) / 16) << sh;
			}
			*p = out;
		}
	}
	screen_damage(s, cx - r - 1, cy - r - 1, 2 * r + 3, 2 * r + 3);
}

const uint16_t *font_glyph(uint32_t cp)
{
	unsigned lo = 0, hi = font_count;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (font_codepoints[mid] == cp) return font_bitmaps[mid];
		if (font_codepoints[mid] < cp) lo = mid + 1; else hi = mid;
	}
	return cp == '?' ? font_bitmaps[0] : font_glyph('?');
}

void draw_glyph(struct screen *s, int x, int y, uint32_t cp, uint32_t fg, uint32_t bg, int bold)
{
	if (x < 0 || y < 0 || x + FONT_W > (int)s->width || y + FONT_H > (int)s->height) return;
	const uint16_t *g = font_glyph(cp);
	for (int r = 0; r < FONT_H; r++) {
		uint32_t *row = s->pix + (size_t)(y + r) * s->width + x;
		unsigned bits = g[r];
		if (bold) bits |= bits >> 1;
		for (int i = 0; i < FONT_W; i++) {
			if (bits & (0x8000u >> i)) row[i] = fg;
			else if (bg != NO_BG) row[i] = bg;
		}
	}
	screen_damage(s, x, y, FONT_W, FONT_H);
}

int utf8_decode(const char *p, uint32_t *cp)
{
	const unsigned char *u = (const unsigned char *)p;
	if (u[0] < 0x80) { *cp = u[0]; return 1; }
	int n = u[0] >= 0xf0 ? 4 : u[0] >= 0xe0 ? 3 : u[0] >= 0xc0 ? 2 : 0;
	if (!n) { *cp = 0xfffd; return 1; }
	uint32_t c = u[0] & (0x7f >> n);
	for (int i = 1; i < n; i++) {
		if ((u[i] & 0xc0) != 0x80) { *cp = 0xfffd; return i; }
		c = (c << 6) | (u[i] & 0x3f);
	}
	*cp = c;
	return n;
}

int text_width(const char *t)
{
	int w = 0;
	uint32_t cp;
	while (*t) { t += utf8_decode(t, &cp); w += FONT_W; }
	return w;
}

int draw_text(struct screen *s, int x, int y, const char *t, uint32_t fg, uint32_t bg)
{
	int x0 = x;
	uint32_t cp;
	while (*t) {
		t += utf8_decode(t, &cp);
		draw_glyph(s, x, y, cp, fg, bg, 0);
		x += FONT_W;
	}
	return x - x0;
}

/* One quiet outline on the first paint. Only the dots and status change on input. */
static void draw_lock(struct screen *s, int x, int y, int unit, uint32_t ink, uint32_t bg)
{
	/* Cut the bottom half of the shackle into two vertical sides. */
	int r = 5 * unit;
	fill_circle(s, x, y - 3 * unit, r, ink);
	fill_circle(s, x, y - 3 * unit, r - unit, bg);
	fill_rect(s, x - r - 1, y - 3 * unit, 2 * r + 3, r + 2, bg);
	for (int side = -1; side <= 1; side += 2) {
		int edge = x + side * r;
		fill_rect(s, side < 0 ? edge : edge - unit + 1, y - 3 * unit, unit, 3 * unit, ink);
	}
	/* Rounded body, hollow except for a short keyhole. */
	for (int inset = 0; inset <= unit; inset += unit) {
		uint32_t colour = inset ? bg : ink;
		int corner = 2 * unit - inset;
		fill_rect(s, x - 6 * unit, y + inset, 12 * unit + 1, 12 * unit + 1 - 2 * inset, colour);
		fill_rect(s, x - 8 * unit + inset, y + 2 * unit, 16 * unit + 1 - 2 * inset, 8 * unit + 1, colour);
		for (int side = -1; side <= 1; side += 2) {
			fill_circle(s, x + side * 6 * unit, y + 2 * unit, corner, colour);
			fill_circle(s, x + side * 6 * unit, y + 10 * unit, corner, colour);
		}
	}
	fill_circle(s, x, y + 5 * unit, unit, ink);
	fill_rect(s, x - unit / 2, y + 5 * unit, unit, 3 * unit, ink);
}

void draw_unlock(struct screen *screen, const char *input, unsigned length, int busy, int caps,
                 const char *message, int offset, int full)
{
	const uint32_t background = 0x08090b, accent = 0x91afd1, muted = 0xa2a9b3;
	int centre = screen->width / 2, mid = screen->height / 2;
	int unit = (screen->height + 300) / 600;
	if (unit < 2) unit = 2;
	int radius = 2 * unit, spacing = 5 * radius, count = 0;
	for (unsigned pos = 0; pos < length && count < 24; pos++)
		if (((unsigned char)input[pos] & 0xc0) != 0x80) count++;
	int row = mid + 20 * unit, status = row + 8 * unit;
	if (full) {
		fill_rect(screen, 0, 0, screen->width, screen->height, background);
		draw_lock(screen, centre, mid - 2 * unit, unit, muted, background);
	} else {
		int top = row - radius - 1;
		fill_rect(screen, 0, top, screen->width, status + 3 * FONT_H - top, background);
	}
	for (int index = 0; index < count; index++)
		fill_circle(screen, centre + offset + (2 * index + 1 - count) * spacing / 2,
		            row, radius, busy ? 0x52657c : accent);
	if (message) {
		draw_text(screen, centre - text_width(message) / 2, status, message, muted, NO_BG);
		status += FONT_H + FONT_H / 2;
	}
	if (caps) draw_text(screen, centre - text_width("Caps Lock") / 2, status, "Caps Lock", accent, NO_BG);
}
