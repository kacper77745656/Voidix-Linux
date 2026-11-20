/* (2026-11-20) The external screen's KMS part of vcomp (desktop/vcomp/kms.c: kms_ext_*, the flip events, the second
 * hardware pointer, the device messages) on a real kernel: this program is /init of a test boot file whose kernel has VKMS
 * (the kernel's virtual display driver). It builds, through configfs, a display with two outputs: connector0 (the
 * "laptop", connected) and connector1 (the "external screen", disconnected at first), each with its own CRTC, primary plane
 * and cursor plane; then plugs connector1 in and out by writing its status, which makes the kernel send the same "drm"
 * uevent a real HDMI plug does. Results go to the serial console as "ok"/"FAIL" lines and a last "RESULT" line; then the
 * machine powers off. The GPU part (the copy drawn by EGL) cannot run here: VKMS has no GPU, and Voidix's Mesa has only
 * the Intel driver. */
#define _GNU_SOURCE
#include "kms.h"
#include "draw.h"
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int pass, fail;
static void check(int ok, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	printf("%s ", ok ? "ok  " : "FAIL");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
	fflush(stdout);
	if (ok) pass++; else fail++;
}

static void put(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0 || write(fd, val, strlen(val)) < 0) printf("note: writing %s to %s: %s\n", val, path, strerror(errno));
	if (fd >= 0) close(fd);
}

#define V "/sys/kernel/config/vkms/mirror"
static void build_vkms(void)
{
	static const char *dirs[] = { V, V "/planes/p0", V "/planes/p1", V "/planes/p2", V "/planes/p3", V "/crtcs/c0", V "/crtcs/c1",
		V "/encoders/e0", V "/encoders/e1", V "/connectors/k0", V "/connectors/k1" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++)
		if (mkdir(dirs[i], 0755) && errno != EEXIST) printf("note: mkdir %s: %s\n", dirs[i], strerror(errno));
	put(V "/planes/p0/type", "1"); put(V "/planes/p1/type", "2");   /* primary and cursor for c0, the same for c1 */
	put(V "/planes/p2/type", "1"); put(V "/planes/p3/type", "2");
	static const char *links[][2] = {
		{ V "/crtcs/c0", V "/planes/p0/possible_crtcs/c0" }, { V "/crtcs/c0", V "/planes/p1/possible_crtcs/c0" },
		{ V "/crtcs/c1", V "/planes/p2/possible_crtcs/c1" }, { V "/crtcs/c1", V "/planes/p3/possible_crtcs/c1" },
		{ V "/crtcs/c0", V "/encoders/e0/possible_crtcs/c0" }, { V "/crtcs/c1", V "/encoders/e1/possible_crtcs/c1" },
		{ V "/crtcs/c0", V "/encoders/e1/possible_crtcs/c0" },  /* (e1 may use either CRTC: the code must pick the free one) */
		{ V "/encoders/e0", V "/connectors/k0/possible_encoders/e0" }, { V "/encoders/e1", V "/connectors/k1/possible_encoders/e1" } };
	for (size_t i = 0; i < sizeof links / sizeof *links; i++)
		if (symlink(links[i][0], links[i][1])) printf("note: link %s: %s\n", links[i][1], strerror(errno));
	put(V "/connectors/k0/status", "1");
	put(V "/connectors/k1/status", "2");
	put(V "/enabled", "1");
}

struct dumb { uint32_t handle, fb, pitch; uint64_t size; uint32_t *map; };
static int dumb_make(int fd, int w, int h, uint32_t color, struct dumb *d)
{
	struct drm_mode_create_dumb cd = { .width = (uint32_t)w, .height = (uint32_t)h, .bpp = 32 };
	if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) return -1;
	d->handle = cd.handle; d->pitch = cd.pitch; d->size = cd.size;
	struct drm_mode_map_dumb md = { .handle = cd.handle };
	if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) return -1;
	d->map = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
	if (d->map == MAP_FAILED) return -1;
	for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) d->map[(size_t)y * (cd.pitch / 4) + x] = color;
	struct drm_mode_fb_cmd2 c = { .width = (uint32_t)w, .height = (uint32_t)h, .pixel_format = 0x34325258 /* XR24 */ };
	c.handles[0] = cd.handle; c.pitches[0] = cd.pitch;
	if (ioctl(fd, DRM_IOCTL_MODE_ADDFB2, &c)) return -1;
	d->fb = c.fb_id;
	return 0;
}

static int crtc_fb(int fd, uint32_t crtc)
{
	struct drm_mode_crtc c = { .crtc_id = crtc };
	if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c)) return -1;
	return c.mode_valid ? (int)c.fb_id : 0;
}

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000L; }

/* Wait up to ms for a "drm" device message. */
static int wait_uevent(int ufd, int ms)
{
	long end = now_ms() + ms;
	while (now_ms() < end) {
		struct pollfd p = { ufd, POLLIN, 0 };
		if (poll(&p, 1, (int)(end - now_ms())) > 0 && kms_uevent_drm(ufd)) return 1;
	}
	return 0;
}

/* Flip both outputs n times between two buffers each, as vcomp does: each output flips again when its own flip landed. */
static void flip_both(struct kms *k, struct dumb *l, struct dumb *e, int n, int *lands_l, int *lands_e, int *cross)
{
	int sent_l = 0, sent_e = 0;
	*lands_l = *lands_e = *cross = 0;
	long end = now_ms() + 5000;
	while ((*lands_l < n || *lands_e < n) && now_ms() < end) {
		if (!k->flip_pending && sent_l < n && kms_present_fb(k, l[(sent_l + 1) & 1].fb) == 0) sent_l++;
		if (!k->ext.flip_pending && sent_e < n && kms_ext_present_fb(k, e[(sent_e + 1) & 1].fb) == 0) sent_e++;
		struct pollfd p = { k->fd, POLLIN, 0 };
		if (poll(&p, 1, 100) <= 0) continue;
		int ext_before = k->ext.flip_pending;
		int landed = kms_events(k);
		if (landed) (*lands_l)++;
		if (k->ext.landed) { k->ext.landed = 0; (*lands_e)++; if (!ext_before) (*cross)++; }
		if (landed && k->flip_pending) (*cross)++;
	}
}

int main(void)
{
	mount("proc", "/proc", "proc", 0, NULL);
	mount("sysfs", "/sys", "sysfs", 0, NULL);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("configfs", "/sys/kernel/config", "configfs", 0, NULL);
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("mirror test: start\n");
	build_vkms();

	struct kms k;
	memset(&k, 0, sizeof k);
	check(kms_open(&k, 5000) == 0, "the display opens (%s, %s)", k.path, k.driver);
	check(!strncmp(k.conn_name, "Virtual", 7), "the laptop output is %s, CRTC %u, %dx%d", k.conn_name, k.crtc_id, k.width, k.height);
	int ufd = kms_uevent_open();
	check(ufd >= 0, "the device-message socket opens");

	check(kms_ext_probe(&k) == 0 && !k.ext.on, "with nothing plugged in: no external screen");

	/* plug in */
	put(V "/connectors/k1/status", "1");
	check(wait_uevent(ufd, 3000), "plugging in sends a drm device message");
	int r = kms_ext_probe(&k);
	check(r == 1 && k.ext.on, "the probe finds the external screen (%d)", r);
	check(k.ext.crtc_id && k.ext.crtc_id != k.crtc_id, "it gets its own CRTC (%u; the laptop's is %u)", k.ext.crtc_id, k.crtc_id);
	check(k.ext.conn_id != k.conn_id && !strncmp(k.ext.conn_name, "Virtual", 7), "and its own connector (%s)", k.ext.conn_name);
	check(k.ext.width == 1024 && k.ext.height == 768, "at its preferred mode (%dx%d at %u Hz)", k.ext.width, k.ext.height, k.ext.mode.vrefresh);
	check(kms_ext_probe(&k) == 0, "probing again changes nothing");

	struct dumb l[2], e[2];
	int ok = !dumb_make(k.fd, k.width, k.height, 0x00ff0000, &l[0]) && !dumb_make(k.fd, k.width, k.height, 0x00ff8000, &l[1]) &&
	         !dumb_make(k.fd, k.ext.width, k.ext.height, 0x000000ff, &e[0]) && !dumb_make(k.fd, k.ext.width, k.ext.height, 0x0000ff00, &e[1]);
	check(ok, "test pictures made");
	check(kms_present_fb(&k, l[0].fb) == 0 && crtc_fb(k.fd, k.crtc_id) == (int)l[0].fb, "the laptop shows its first picture (mode set)");
	check(kms_ext_present_fb(&k, e[0].fb) == 0 && crtc_fb(k.fd, k.ext.crtc_id) == (int)e[0].fb, "the external screen shows its first picture (mode set)");
	check(crtc_fb(k.fd, k.crtc_id) == (int)l[0].fb, "the laptop still shows its own picture");

	int ll, le, cross;
	flip_both(&k, l, e, 20, &ll, &le, &cross);
	check(ll == 20 && le == 20, "20 page flips on each output, each landing reported for its own output (laptop %d, external %d)", ll, le);
	check(cross == 0, "no landing reported for the wrong output (%d)", cross);
	check(k.ext.flips >= 21 && k.flips >= 21, "flip counters: laptop %lu, external %lu", k.flips, k.ext.flips);

	/* the two hardware pointers */
	struct sprite sp[2];
	for (int i = 0; i < 2; i++) {
		sp[i].w = sp[i].h = 24 + 8 * i; sp[i].hot_x = sp[i].hot_y = i * 4;
		sp[i].argb = calloc((size_t)sp[i].w * sp[i].h, 4);
		for (int j = 0; j < sp[i].w * sp[i].h; j++) sp[i].argb[j] = 0xffffffff;
	}
	check(kms_cursor_init(&k, sp, 2) == 0, "the laptop's hardware pointer");
	int ci = kms_ext_cursor_init(&k, sp, 2);
	check(ci == 0 && k.ext.cur.ok, "the external screen's own hardware pointer (%dx%d)", k.ext.cur.size, k.ext.cur.size);
	kms_ext_cursor_move(&k, 500, 300);
	kms_ext_cursor_shape(&k, 1);
	kms_ext_cursor_show(&k, 0);
	kms_ext_cursor_show(&k, 1);
	check(k.ext.cur.kind == 1 && k.ext.cur.x == 500 && k.ext.cur.y == 300 && !k.ext.cur.hidden, "moved, shape changed, hidden and shown again");
	check(k.cur.kind == 0, "the laptop's pointer keeps its own shape");

	/* switched off (the lock screen): the output must go dark */
	kms_ext_off(&k);
	check(!k.ext.on && crtc_fb(k.fd, k.ext.crtc_id ? k.ext.crtc_id : 0) <= 0, "switched off: forgotten");
	{   /* the CRTC it used: find the one that is not the laptop's and check it shows nothing */
		struct drm_mode_card_res res = { 0 };
		uint32_t crtcs[8] = { 0 };
		ioctl(k.fd, DRM_IOCTL_MODE_GETRESOURCES, &res);
		if (res.count_crtcs <= 8) { res.crtc_id_ptr = (uintptr_t)crtcs; res.count_connectors = res.count_encoders = res.count_fbs = 0; ioctl(k.fd, DRM_IOCTL_MODE_GETRESOURCES, &res); }
		int dark = 1;
		for (uint32_t i = 0; i < res.count_crtcs && i < 8; i++) if (crtcs[i] != k.crtc_id && crtc_fb(k.fd, crtcs[i]) != 0) dark = 0;
		check(dark, "the external CRTC shows nothing after switching off");
	}
	check(crtc_fb(k.fd, k.crtc_id) > 0, "the laptop still shows a picture");

	/* back on, then unplugged */
	check(kms_ext_probe(&k) == 1 && kms_ext_present_fb(&k, e[1].fb) == 0, "found again and shown again");
	uint32_t was = k.ext.crtc_id;
	put(V "/connectors/k1/status", "2");
	check(wait_uevent(ufd, 3000), "unplugging sends a drm device message");
	check(kms_ext_probe(&k) == -1 && !k.ext.on, "the probe reports it gone");
	check(crtc_fb(k.fd, was) == 0, "its CRTC is switched off");
	check(crtc_fb(k.fd, k.crtc_id) > 0, "the laptop is untouched");

	/* a plug while the screen is handed over is found when it comes back */
	kms_release(&k);
	put(V "/connectors/k1/status", "1");
	wait_uevent(ufd, 3000);
	check(kms_take(&k) == 0, "the screen taken back");
	check(kms_ext_probe(&k) == 1, "the screen plugged in meanwhile is found");

	printf("RESULT pass=%d fail=%d\n", pass, fail);
	fflush(stdout);
	sync();
	reboot(RB_POWER_OFF);
	return 0;
}
