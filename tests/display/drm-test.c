/* Test helper for the display bench (milestone 7, step 2). No libdrm: the
   same raw kernel calls the compositor will use.

     drm-test pattern [WIDTHxHEIGHT]   draw the known test pattern on the
                                       first connected screen and hold it
     drm-test events SECONDS           count what keyboards and mice send

   The pattern is defined once, in pixel() below, and again in
   tests/display/bench.py; the bench compares a QEMU screenshot of the
   screen with it pixel for pixel. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>

/* ---- the pattern ------------------------------------------------------ */

static uint32_t rgb(int r, int g, int b) { return (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b; }

/* Top quarter: eight colour bars. Second quarter: grey ramp left to right.
   Third quarter: green ramp left to right. Last quarter: blue ramp top to
   bottom. A 2-pixel white frame, and a 64-pixel square in each corner
   (red, green, blue, white) inside it. */
static uint32_t pixel(int x, int y, int w, int h)
{
	static const uint32_t bars[8] = { 0xffffff, 0xffff00, 0x00ffff, 0x00ff00, 0xff00ff, 0xff0000, 0x0000ff, 0x000000 };
	if (x < 2 || y < 2 || x >= w - 2 || y >= h - 2) return 0xffffff;
	int right = x >= w - 2 - 64, bottom = y >= h - 2 - 64;
	if (x < 2 + 64 && y < 2 + 64) return 0xff0000;
	if (right && y < 2 + 64) return 0x00ff00;
	if (x < 2 + 64 && bottom) return 0x0000ff;
	if (right && bottom) return 0xffffff;
	int band = y * 4 / h;
	if (band == 0) return bars[x * 8 / w];
	if (band == 1) { int v = x * 255 / (w - 1); return rgb(v, v, v); }
	if (band == 2) return rgb(0, x * 255 / (w - 1), 0);
	int v = (y - h * 3 / 4) * 255 / (h - h * 3 / 4 - 1);
	return rgb(0, 0, v);
}

/* ---- raw DRM ---------------------------------------------------------- */

static void die(const char *what)
{
	fprintf(stderr, "drm-test: %s: %s\n", what, strerror(errno));
	exit(1);
}

static void *grow(void *p, size_t n) { return n ? calloc(n, 8) : p; }

static int show_pattern(const char *want)
{
	int fd = -1;
	char path[32];
	for (int i = 0; i < 4 && fd < 0; i++) {
		snprintf(path, sizeof path, "/dev/dri/card%d", i);
		fd = open(path, O_RDWR | O_CLOEXEC);
	}
	if (fd < 0) die("open /dev/dri/card*");
	ioctl(fd, DRM_IOCTL_SET_MASTER, 0); /* fails harmlessly if we already are */

	struct drm_mode_card_res res = { 0 };
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) die("GETRESOURCES");
	uint32_t *crtcs = grow(NULL, res.count_crtcs), *encs = grow(NULL, res.count_encoders);
	uint32_t *conns = grow(NULL, res.count_connectors), *fbs = grow(NULL, res.count_fbs);
	res.crtc_id_ptr = (uintptr_t)crtcs; res.encoder_id_ptr = (uintptr_t)encs;
	res.connector_id_ptr = (uintptr_t)conns; res.fb_id_ptr = (uintptr_t)fbs;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res)) die("GETRESOURCES (arrays)");
	printf("DRM %s: %u crtcs, %u encoders, %u connectors\n", path, res.count_crtcs, res.count_encoders, res.count_connectors);

	for (uint32_t c = 0; c < res.count_connectors; c++) {
		struct drm_mode_get_connector gc = { .connector_id = conns[c] };
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &gc)) die("GETCONNECTOR");
		if (gc.connection != 1 || !gc.count_modes) continue; /* 1 = connected */
		struct drm_mode_modeinfo *modes = calloc(gc.count_modes, sizeof *modes);
		gc.modes_ptr = (uintptr_t)modes;
		gc.count_props = gc.count_encoders = 0;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &gc)) die("GETCONNECTOR (modes)");
		struct drm_mode_modeinfo *mode = &modes[0]; /* the first mode is the preferred one */
		if (want) {
			int found = 0;
			for (uint32_t m = 0; m < gc.count_modes; m++) {
				char name[32];
				snprintf(name, sizeof name, "%dx%d", modes[m].hdisplay, modes[m].vdisplay);
				if (!strcmp(name, want)) { mode = &modes[m]; found = 1; break; }
			}
			if (!found) { fprintf(stderr, "drm-test: no %s mode (%u modes offered)\n", want, gc.count_modes); return 1; }
		}
		int w = mode->hdisplay, h = mode->vdisplay;

		/* Find a CRTC: the one already attached, else the first the encoder can use. */
		uint32_t crtc = 0;
		struct drm_mode_get_encoder ge = { .encoder_id = gc.encoder_id };
		if (gc.encoder_id && !ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &ge)) crtc = ge.crtc_id;
		for (uint32_t e = 0; !crtc && e < res.count_encoders; e++) {
			ge = (struct drm_mode_get_encoder){ .encoder_id = encs[e] };
			if (ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &ge)) continue;
			for (uint32_t i = 0; i < res.count_crtcs; i++)
				if (ge.possible_crtcs & (1u << i)) { crtc = crtcs[i]; break; }
		}
		if (!crtc) { fprintf(stderr, "drm-test: no CRTC for connector %u\n", conns[c]); return 1; }

		struct drm_mode_create_dumb cd = { .width = w, .height = h, .bpp = 32 };
		if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cd)) die("CREATE_DUMB");
		struct drm_mode_fb_cmd fb = { .width = w, .height = h, .pitch = cd.pitch, .bpp = 32, .depth = 24, .handle = cd.handle };
		if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb)) die("ADDFB");
		struct drm_mode_map_dumb md = { .handle = cd.handle };
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) die("MAP_DUMB");
		uint8_t *mem = mmap(NULL, cd.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, md.offset);
		if (mem == MAP_FAILED) die("mmap");
		for (int y = 0; y < h; y++) {
			uint32_t *row = (uint32_t *)(mem + (size_t)y * cd.pitch);
			for (int x = 0; x < w; x++) row[x] = pixel(x, y, w, h);
		}
		uint32_t connector = conns[c];
		struct drm_mode_crtc sc = { .crtc_id = crtc, .fb_id = fb.fb_id, .set_connectors_ptr = (uintptr_t)&connector,
		                            .count_connectors = 1, .mode_valid = 1, .mode = *mode };
		if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc)) die("SETCRTC");
		printf("PATTERN %dx%d pitch %u (of %u modes offered)\n", w, h, cd.pitch, gc.count_modes);
		fflush(stdout);
		for (;;) pause(); /* hold the screen until the bench ends the test */
	}
	fprintf(stderr, "drm-test: no connected screen\n");
	return 1;
}

/* ---- input events ------------------------------------------------------ */

static void count_events(int seconds)
{
	int fds[32], n = 0;
	char names[32][64];
	DIR *d = opendir("/dev/input");
	struct dirent *e;
	while (d && (e = readdir(d)) && n < 32) {
		if (strncmp(e->d_name, "event", 5)) continue;
		char path[300];
		snprintf(path, sizeof path, "/dev/input/%s", e->d_name);
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0) continue;
		strcpy(names[n], "?");
		ioctl(fd, EVIOCGNAME(sizeof names[n]), names[n]);
		printf("DEVICE %s %s\n", path, names[n]);
		fds[n++] = fd;
	}
	if (d) closedir(d);
	printf("EVENTS listening for up to %d s (Esc ends it)\n", seconds);
	fflush(stdout);

	long relx = 0, rely = 0, press = 0, release = 0, wheel = 0;
	char keys[256] = "";
	struct pollfd pf[32];
	for (int i = 0; i < n; i++) pf[i] = (struct pollfd){ .fd = fds[i], .events = POLLIN };
	time_t end = time(NULL) + seconds;
	int done = 0;
	while (!done && time(NULL) < end && n) {
		if (poll(pf, n, 500) <= 0) continue;
		for (int i = 0; i < n; i++) {
			struct input_event ev;
			while (read(fds[i], &ev, sizeof ev) == sizeof ev) {
				if (ev.type == EV_REL && ev.code == REL_X) relx += ev.value;
				else if (ev.type == EV_REL && ev.code == REL_Y) rely += ev.value;
				else if (ev.type == EV_REL && ev.code == REL_WHEEL) wheel += ev.value;
				else if (ev.type == EV_KEY && ev.code == BTN_LEFT) { if (ev.value == 1) press++; else if (ev.value == 0) release++; }
				else if (ev.type == EV_KEY && ev.code < BTN_MISC && ev.value == 1) {
					if (ev.code == KEY_ESC) done = 1;
					else if (strlen(keys) < sizeof keys - 8) sprintf(keys + strlen(keys), "%s%d", *keys ? "," : "", ev.code);
				}
			}
		}
	}
	printf("SUM relx=%ld rely=%ld left_press=%ld left_release=%ld wheel=%ld keys=%s\n", relx, rely, press, release, wheel, keys);
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "pattern")) return show_pattern(argc >= 3 ? argv[2] : NULL);
	if (argc >= 3 && !strcmp(argv[1], "events")) { count_events(atoi(argv[2])); return 0; }
	fprintf(stderr, "usage: drm-test pattern [WIDTHxHEIGHT] | events SECONDS\n");
	return 2;
}
