/* Screen Recorder (milestone 9b "Snipping", renamed and given recording 2026-12-19): pictures, videos and sound of the screen.
 * One of Voidix's own apps, so it is trusted and runs as root (it saves into the Gallery folder). Its app id is still
 * "snipping" (the compositor's and vaudio's trust, its control group and the Windows + Shift + S start go by it).
 * The compositor is the only program that can capture the screen, so this app asks it over the private protocol
 * voidix-capture-v1 (only this app may). Three pages:
 *   - Screenshot: Windows + Shift + S: the compositor takes a picture the moment the keys are pressed, starts this app (or
 *     tells it, if it runs), and the app shows that frozen picture dimmed on a fullscreen window; drag a box (Esc cancels) and
 *     the part inside is saved as a PNG and copied to the clipboard, and the box flashes. Or from the window: Area (the same,
 *     with the picture taken now) or Full screen, with an optional delay of 3, 5 or 10 seconds.
 *   - Record screen: the whole screen at its own resolution and refresh rate (2880 x 1800 at 120 Hz on the laptop), each
 *     time it changes (a variable frame rate: nothing is drawn twice). The compositor draws the screen into buffers this app
 *     made on the graphics chip; the chip's own encoder makes H.264 of them (rec_video.c, our headers rec_h264.c), and the
 *     sound playing goes in as lossless FLAC (rec_flac.c), both in an MP4 file (rec_mp4.c). Optional: the sound, the pointer.
 *   - Audio Recorder: the sound playing (every app, what the speakers get: vaudio's mix, rec_sound.c) as an uncompressed
 *     WAV file, 48000 Hz stereo, with 16-, 24- or 32-bit PCM. No microphone.
 * The window itself is never in a picture or a video. Pictures go to ~/Gallery/Pictures/Screenshots as "Screenshot N.png",
 * videos to ~/Gallery/Videos/Recordings as "Recording N.mp4", sound to ~/Gallery/Audio/Recordings as "Recording N.wav" (the
 * next number after the highest there). Closing the window (or the app being stopped) ends a recording and keeps it.
 *
 *   vsnip [--secs N]       (for tests: VSNIP_HOME, VSNIP_DEBUG)
 */
#define _GNU_SOURCE
#include "vui.h"
#include "voidix-capture-v1-client-protocol.h"
#include "rec_flac.h"
#include "rec_mp4.h"
#include "rec_sound.h"
#include "rec_video.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/signalfd.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-client.h>
#include "vk_z.h"
#include "vk_page.h"
#include <stddef.h>
#include <immintrin.h>

enum { K_FULL, K_AREA };                      /* what a picture is for */
enum { M_MENU, M_WAIT, M_ASK, M_AREA };       /* the window: the buttons; counting down; waiting for the picture; choosing an area */
enum { P_SHOT, P_VIDEO, P_SOUND };            /* the window's pages */

static struct vwin *win;
static struct vui ui;
static int dbg;
static long long quit_at;
static char *home = vk_nothing;             /* (a vk_set text of the size it needs, 2026-12-06) */

static struct wl_display *dpy;
static struct voidix_capture *cap;
static int started_area;                      /* the compositor said "area" at the start (Windows + Shift + S) */
static int key_only;                          /* started by the keys with no window of its own: quit after the snip */
static int mode = M_MENU;
static int page = P_SHOT;
static int pending_kind;                      /* K_*: what the picture being waited for is for */
static int delay_secs;
static long long fire_at;
static char status[300];
static int status_err;

/* the picture */
static struct {
	const uint32_t *px;                       /* mapped from the compositor's memory file: B, G, R, X */
	size_t map_size;
	int w, h, scale;
	int stride;                               /* in pixels */
} pic;
static int pic_number;                        /* another one for each picture */
static uint32_t *view_base;                   /* the picture at the window's size (the picture itself if it is the same) */
static int view_w, view_h, view_owned;

/* the selection (window pixels) */
static int sel_a_x, sel_a_y, sel_b_x, sel_b_y, dragging, have_sel, ptr_x = -1, ptr_y = -1;

static void say(int err, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(int err, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(status, sizeof status, fmt, ap);
	va_end(ap);
	status_err = err;
	if (dbg) fprintf(stderr, "vsnip: %s\n", status);
}

static void rearm(void);
static struct wl_output *output;                    /* the screen: its mode for the Record screen page */
static const struct wl_output_listener out_listener;
static void request_picture(int kind, int frozen);
static void finish_area(int saved);

/* ---- the picture ------------------------------------------------------------------------------------------------------- */

static void drop_views(void)
{
	if (view_owned) free(view_base);
	view_base = NULL;
	view_w = view_h = view_owned = 0;
}

static void drop_picture(void)
{
	drop_views();
	if (pic.px) munmap((void *)pic.px, pic.map_size);
	memset(&pic, 0, sizeof pic);
}

/* The picture at the size of the window, built when the window's size is known. */
static int ensure_views(int W, int H)
{
	if (view_base && view_w == W && view_h == H) return 0;
	drop_views();
	if (!pic.px || W < 1 || H < 1) return -1;
	size_t n = (size_t)W * (size_t)H;
	if (pic.w == W && pic.h == H && pic.stride == W) {
		view_base = (uint32_t *)pic.px;
		view_owned = 0;
	} else {
		view_base = malloc(n * 4);
		if (!view_base) return -1;
		view_owned = 1;
		int *xs = malloc((size_t)W * sizeof *xs);
		if (!xs) { free(view_base); view_base = NULL; view_owned = 0; return -1; }
		for (int x = 0; x < W; x++) xs[x] = (int)((long long)x * pic.w / W);
		for (int y = 0; y < H; y++) {
			const uint32_t *src = pic.px + (size_t)((long long)y * pic.h / H) * (size_t)pic.stride;
			uint32_t *dst = view_base + (size_t)y * W;
			for (int x = 0; x < W; x++) dst[x] = src[xs[x]];
		}
		free(xs);
	}
	view_w = W; view_h = H;
	return 0;
}

/* ---- saving ------------------------------------------------------------------------------------------------------------ */

static void put32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

static size_t chunk(unsigned char *out, const char type[4], const unsigned char *data, size_t n)
{
	put32(out, (uint32_t)n);
	memcpy(out + 4, type, 4);
	if (n) memcpy(out + 8, data, n);
	put32(out + 8 + n, vk_crc32(0, out + 4, n + 4));
	return n + 12;
}

/* n pixels as red, green, blue. */
static void rgb_row(unsigned char *to, const uint32_t *px, int n)
{
	int x = 0;
#ifdef __SSSE3__
	const __m128i order = _mm_setr_epi8(2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, -1, -1, -1, -1);
	for (; x + 6 <= n; x += 4) _mm_storeu_si128((__m128i *)(void *)(to + 3 * x), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(const void *)(px + x)), order));
#endif
	for (; x < n; x++) {
		uint32_t p = px[x];
		to[3 * x] = (unsigned char)(p >> 16); to[3 * x + 1] = (unsigned char)(p >> 8); to[3 * x + 2] = (unsigned char)p;
	}
}

static void minus(unsigned char *to, const unsigned char *a, const unsigned char *b, size_t n)
{
	size_t i = 0;
	for (; i + 16 <= n; i += 16)
		_mm_storeu_si128((__m128i *)(void *)(to + i), _mm_sub_epi8(_mm_loadu_si128((const __m128i *)(const void *)(a + i)), _mm_loadu_si128((const __m128i *)(const void *)(b + i))));
	for (; i < n; i++) to[i] = (unsigned char)(a[i] - b[i]);
}

/* How far a row's bytes are from 0 all together: as they are, less the pixel on the left, less the row above. */
static void filter_sums(const unsigned char *cur, const unsigned char *prev, size_t n, long *s0, long *s1, long *s2)
{
	const __m128i zero = _mm_setzero_si128();
	__m128i t0 = zero, t1 = zero, t2 = zero;
	size_t i = 0;
	for (; i + 16 <= n; i += 16) {
		__m128i v = _mm_loadu_si128((const __m128i *)(const void *)(cur + i));
		__m128i a = _mm_sub_epi8(v, _mm_loadu_si128((const __m128i *)(const void *)(cur + i - 3)));
		__m128i b = _mm_sub_epi8(v, _mm_loadu_si128((const __m128i *)(const void *)(prev + i)));
		t0 = _mm_add_epi64(t0, _mm_sad_epu8(_mm_min_epu8(v, _mm_sub_epi8(zero, v)), zero));
		t1 = _mm_add_epi64(t1, _mm_sad_epu8(_mm_min_epu8(a, _mm_sub_epi8(zero, a)), zero));
		t2 = _mm_add_epi64(t2, _mm_sad_epu8(_mm_min_epu8(b, _mm_sub_epi8(zero, b)), zero));
	}
	long v[2];
	_mm_storeu_si128((__m128i *)(void *)v, t0); *s0 = v[0] + v[1];
	_mm_storeu_si128((__m128i *)(void *)v, t1); *s1 = v[0] + v[1];
	_mm_storeu_si128((__m128i *)(void *)v, t2); *s2 = v[0] + v[1];
	for (; i < n; i++) {
		*s0 += abs((int8_t)cur[i]);
		*s1 += abs((int8_t)(cur[i] - cur[(ptrdiff_t)i - 3]));
		*s2 += abs((int8_t)(cur[i] - prev[i]));
	}
}

/* A PNG (RGB, 8 bits) of the part x, y, w, h of the picture. malloc'd, *size bytes; NULL if it fails. */
static unsigned char *make_png(int x0, int y0, int w, int h, size_t *size)
{
	size_t row = (size_t)w * 3;
	size_t rawn = (row + 1) * (size_t)h;
	unsigned char *raw = malloc(rawn), *lines = calloc(2, row + 32), *cur = lines, *prev = lines ? lines + row + 32 : NULL;
	if (!raw || !lines) { free(raw); free(lines); return NULL; }
	cur += 16; prev += 16;                                      /* (the pixel left of the first one is black) */
	for (int y = 0; y < h; y++) {
		rgb_row(cur, pic.px + (size_t)(y0 + y) * (size_t)pic.stride + (size_t)x0, w);
		long s0, s1, s2;
		filter_sums(cur, prev, row, &s0, &s1, &s2);
		unsigned char *o = raw + (size_t)y * (row + 1);
		if (s0 <= s1 && s0 <= s2) { o[0] = 0; memcpy(o + 1, cur, row); }
		else if (s1 <= s2) { o[0] = 1; minus(o + 1, cur, cur - 3, row); }
		else { o[0] = 2; minus(o + 1, cur, prev, row); }
		unsigned char *t = cur; cur = prev; prev = t;
	}
	free(lines);
	size_t zn;
	unsigned char *z = vk_deflate(raw, rawn, &zn, 1);
	free(raw);
	if (!z) return NULL;
	unsigned char *png = malloc(8 + 25 + 12 + zn + 12);
	if (!png) { free(z); return NULL; }
	memcpy(png, "\x89PNG\r\n\x1a\n", 8);
	size_t n = 8;
	unsigned char ihdr[13];
	put32(ihdr, (uint32_t)w); put32(ihdr + 4, (uint32_t)h);
	ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
	n += chunk(png + n, "IHDR", ihdr, 13);
	n += chunk(png + n, "IDAT", z, zn);
	n += chunk(png + n, "IEND", NULL, 0);
	free(z);
	*size = n;
	return png;
}

static int mkdirs(const char *path)
{
	char p[PATH_MAX];
	snprintf(p, sizeof p, "%s", path);
	for (char *c = p + 1; *c; c++) {
		if (*c != '/') continue;
		*c = 0;
		if (mkdir(p, 0755) && errno != EEXIST) return -1;
		*c = '/';
	}
	return mkdir(p, 0755) && errno != EEXIST ? -1 : 0;
}

/* Write the PNG as the next "Screenshot N.png" in the Screenshots folder. Returns 0 and the file's name, or -1 (errno). */
static int write_screenshot(const unsigned char *png, size_t n, char *name, size_t namelen)
{
	char dir[PATH_MAX];
	snprintf(dir, sizeof dir, "%.3900s/Gallery/Pictures/Screenshots", home);
	if (mkdirs(dir)) return -1;
	int max = 0;
	DIR *d = opendir(dir);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) {
			int num = 0, used = 0;
			if (sscanf(e->d_name, "Screenshot %d.png%n", &num, &used) == 1 && used && !e->d_name[used] && num > max && num < 100000000) max = num;
		}
		closedir(d);
	}
	for (int num = max + 1; num < max + 1000; num++) {
		char path[PATH_MAX];
		snprintf(name, namelen, "Screenshot %d.png", num);
		snprintf(path, sizeof path, "%.4000s/%.60s", dir, name);
		int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
		if (fd < 0) { if (errno == EEXIST) continue; return -1; }
		size_t off = 0;
		while (off < n) {
			ssize_t r = write(fd, png + off, n - off);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) { int e = errno ? errno : EIO; close(fd); unlink(path); errno = e; return -1; }
			off += (size_t)r;
		}
		if (fsync(fd) && errno != EINVAL) { int e = errno; close(fd); unlink(path); errno = e; return -1; }
		close(fd);
		return 0;
	}
	errno = EEXIST;
	return -1;
}

static void to_clipboard(const unsigned char *png, size_t n)
{
	int fd = memfd_create("vsnip-png", MFD_CLOEXEC);
	if (fd < 0) return;
	size_t off = 0;
	while (off < n) {
		ssize_t r = write(fd, png + off, n - off);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) { close(fd); return; }
		off += (size_t)r;
	}
	voidix_capture_set_clipboard(cap, fd, (uint32_t)n);
	wl_display_flush(dpy);
	close(fd);                                            /* the request carries its own copy of the descriptor */
}

/* Save and copy the part of the picture x, y, w, h (picture pixels) and flash it. Returns 0 on success. */
static int take(int x, int y, int w, int h)
{
	if (!pic.px || w < 1 || h < 1 || x < 0 || y < 0 || x + w > pic.w || y + h > pic.h) { say(1, "That area is not on the screen."); return -1; }
	size_t n = 0;
	unsigned char *png = make_png(x, y, w, h, &n);
	if (!png) { say(1, "Could not make the picture (out of memory)."); return -1; }
	char name[64];
	if (write_screenshot(png, n, name, sizeof name)) {
		say(1, "Could not save the picture: %s.", strerror(errno));
		free(png);
		return -1;
	}
	if (n <= (64u << 20)) to_clipboard(png, n);
	int sc = pic.scale > 0 ? pic.scale : 1;
	voidix_capture_flash(cap, x / sc, y / sc, (w + sc - 1) / sc + 1, (h + sc - 1) / sc + 1);
	wl_display_flush(dpy);
	free(png);
	say(0, "Saved \"%s\" in Screenshots, and copied it.", name);
	return 0;
}

/* ---- pictures from the compositor ---------------------------------------------------------------------------------------- */

static void frame_ready(void *data, struct voidix_capture_frame *f, int32_t fd, uint32_t w, uint32_t h, uint32_t stride, uint32_t scale)
{
	int kind = (int)(intptr_t)data;
	voidix_capture_frame_destroy(f);
	struct stat st;
	size_t size = (size_t)stride * h;
	if (w < 1 || h < 1 || w > 16384 || h > 16384 || stride < w * 4 || stride % 4 || fstat(fd, &st) || (size_t)st.st_size < size) {
		close(fd);
		say(1, "The compositor sent a damaged picture.");
		if (mode == M_ASK) mode = M_MENU;
		if (key_only) vwin_quit(win);
		return;
	}
	void *m = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) { say(1, "Could not read the picture."); if (mode == M_ASK) mode = M_MENU; return; }
	drop_picture();
	pic_number++;
	pic.px = m; pic.map_size = size; pic.w = (int)w; pic.h = (int)h; pic.scale = (int)(scale ? scale : 1); pic.stride = (int)(stride / 4);
	if (dbg) fprintf(stderr, "vsnip: picture %ux%u scale %u (for %s)\n", w, h, scale, kind == K_AREA ? "an area" : "the whole screen");
	if (!win) return;                                      /* before the window exists (the start by the keys): the window shows it */
	if (kind == K_FULL) {
		take(0, 0, pic.w, pic.h);
		drop_picture();
		mode = M_MENU;
		if (key_only) vwin_quit(win);
	} else {
		mode = M_AREA;
		have_sel = dragging = 0;
		vwin_set_fullscreen(win, 1);
	}
	vwin_redraw(win);
}

static void frame_failed(void *data, struct voidix_capture_frame *f, const char *reason)
{
	(void)data;
	voidix_capture_frame_destroy(f);
	say(1, "No picture: %s.", reason);
	if (mode == M_ASK) mode = M_MENU;
	if (win) { if (key_only) vwin_quit(win); vwin_redraw(win); }
}

static const struct voidix_capture_frame_listener frame_listener = { frame_ready, frame_failed };

static void request_picture(int kind, int frozen)
{
	struct voidix_capture_frame *f = frozen ? voidix_capture_frozen(cap) : voidix_capture_screen(cap);
	voidix_capture_frame_add_listener(f, &frame_listener, (void *)(intptr_t)kind);
	pending_kind = kind;
	wl_display_flush(dpy);
}

static void on_start(void *data, struct voidix_capture *c, uint32_t m)
{
	(void)data; (void)c;
	if (dbg) fprintf(stderr, "vsnip: start %u\n", m);
	if (m != VOIDIX_CAPTURE_MODE_AREA) return;
	if (!win) { started_area = 1; return; }                /* during the start-up: prepare() takes it from here */
	if (mode == M_AREA || mode == M_ASK) return;           /* already choosing */
	mode = M_ASK;
	request_picture(K_AREA, 1);                            /* the picture taken when the keys went down */
}

static const struct voidix_capture_listener cap_listener = { on_start };

static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version)
{
	(void)data;
	if (!strcmp(iface, "voidix_capture") && !cap) {
		cap = wl_registry_bind(reg, name, &voidix_capture_interface, version < 2 ? version : 2);   /* 2: recording */
		voidix_capture_add_listener(cap, &cap_listener, NULL);
	} else if (!strcmp(iface, "wl_output") && !output) {
		output = wl_registry_bind(reg, name, &wl_output_interface, 1);
		wl_output_add_listener(output, &out_listener, NULL);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

/* Called by vwin_create after the compositor is reached, before the window is made: bind the capture protocol, hear why we were
   started, and (by the keys) get the frozen picture before anything is shown. Non-zero: the window starts fullscreen. */
static int prepare(struct wl_display *d, void *ud)
{
	(void)ud;
	dpy = d;
	struct wl_registry *reg = wl_display_get_registry(d);
	wl_registry_add_listener(reg, &reg_listener, NULL);
	wl_display_roundtrip(d);
	if (!cap) { fprintf(stderr, "vsnip: the compositor has no screen pictures for this app\n"); return 0; }
	wl_display_roundtrip(d);                               /* the start event */
	if (!started_area) return 0;
	request_picture(K_AREA, 1);
	wl_display_roundtrip(d);                               /* the picture (or "failed") */
	if (!pic.px) { started_area = 0; return 0; }
	key_only = 1;
	mode = M_AREA;
	return 1;
}

/* ---- recording ----------------------------------------------------------------------------------------------------------- */

#define REC_BUFFERS 4                         /* the compositor draws into one while the GPU encodes another */

static int out_w, out_h, out_mhz;             /* the screen's mode (wl_output), shown before a recording starts */
static int want_sound = 1, want_pointer = 1;  /* the Record screen page's switches */
static char rec_msg[300];                     /* the last recording's outcome (each page has its own) */
static int rec_msg_err, rec_msg_page = -1;

static void rec_say(int pg, int err, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void rec_say(int pg, int err, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(rec_msg, sizeof rec_msg, fmt, ap);
	va_end(ap);
	rec_msg_err = err;
	rec_msg_page = pg;
	if (dbg) fprintf(stderr, "vsnip: %s\n", rec_msg);
}

/* The screen video. */
static struct {
	int on;                                   /* 1 waiting for the size, 2 recording */
	struct voidix_capture_recording *r;
	struct rv *enc;
	struct mp4 mp;
	int mp_open;
	int w, h, mhz;
	long long t0;                             /* the start (CLOCK_MONOTONIC ns): the video's time 0 */
	int sound;                                /* the sound is being recorded */
	struct rs rs;
	struct flac fl;
	uint32_t nblk;                            /* sound frames waiting in blk for a whole FLAC frame */
	unsigned long pictures;
	int failed;
	char why[200];
	char name[64];
} vr;
static int16_t vr_blk[FLAC_BLOCK * 2];
static uint8_t vr_frame[FLAC_MAX_FRAME];

/* The sound recording. */
static struct {
	int on;
	struct rs rs;
	struct wav wav;
	char name[64];
} ar;

static int recording(void) { return vr.on || ar.on; }
static long long rec_started(void) { return vr.on ? vr.t0 : ar.on ? ar.rs.t0 : 0; }

static void home_dir_of(char *dir, size_t n, const char *where) { snprintf(dir, n, "%.3900s/Gallery/%s/Recordings", home, where); }

static void size_text(char *out, size_t n, uint64_t bytes)
{
	if (bytes < 1000000) snprintf(out, n, "%llu kB", (unsigned long long)(bytes / 1000));
	else if (bytes < 10000000000ull) snprintf(out, n, "%.1f MB", bytes / 1e6);
	else snprintf(out, n, "%.2f GB", bytes / 1e9);
}

static void time_text(char *out, size_t n, long long ns)
{
	long long s = ns / 1000000000LL;
	if (s < 0) s = 0;
	if (s >= 3600) snprintf(out, n, "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
	else snprintf(out, n, "%lld:%02lld", s / 60, s % 60);
}

/* -- the video's sound: whole FLAC frames into the MP4 file -- */

static void vr_flac_block(void)
{
	if (!vr.nblk) return;
	size_t len = flac_frame(&vr.fl, vr_blk, vr.nblk, vr_frame);
	mp4_audio(&vr.mp, vr_frame, len, vr.nblk);
	vr.nblk = 0;
}

static void vr_sound(void *ud, const int16_t *frames, uint32_t n)
{
	(void)ud;
	while (n) {
		uint32_t k = FLAC_BLOCK - vr.nblk < n ? FLAC_BLOCK - vr.nblk : n;
		memcpy(vr_blk + 2 * vr.nblk, frames, (size_t)k * 4);
		vr.nblk += k; frames += 2 * k; n -= k;
		if (vr.nblk == FLAC_BLOCK) vr_flac_block();
	}
}

static void vr_sound_ready(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)fd; (void)ud;
	if (vr.sound <= 0) return;
	if (rs_take(&vr.rs, vr_sound, NULL) < 0) {             /* vaudio has gone: the rest is silence */
		vwin_unwatch_fd(win, vr.rs.fd);
		rs_close(&vr.rs);
		vr.sound = -1;
	}
}

static void vr_picture(void *ud, const uint8_t *data, size_t len, int idr, uint64_t t_us)
{
	(void)ud;
	mp4_video(&vr.mp, data, len, idr, t_us);
	vr.pictures++;
}

/* Ends the screen recording and keeps the file (if it has a picture). why: the reason it ended early, or NULL. */
static void vr_stop(const char *why)
{
	if (!vr.on) return;
	long long end = rs_now_ns();
	if (vr.enc) {
		rv_finish(vr.enc, vr_picture, NULL);
	}
	if (vr.r) { voidix_capture_recording_destroy(vr.r); vr.r = NULL; wl_display_flush(dpy); }
	if (vr.enc) { rv_close(vr.enc); vr.enc = NULL; }
	if (vr.sound > 0) {
		if (rs_take(&vr.rs, vr_sound, NULL) < 0 && !why) why = "the sound service ended";
		rs_pad_to(&vr.rs, end, vr_sound, NULL);
		vwin_unwatch_fd(win, vr.rs.fd);
		rs_close(&vr.rs);
	} else if (vr.sound < 0) {                                 /* (vaudio went away during the recording) */
		uint64_t want = (uint64_t)((end - vr.t0) / 1000) * RS_RATE / 1000000;
		uint64_t have = vr.fl.samples + vr.nblk;
		static const int16_t zero[2 * 1024];
		while (have < want) { uint32_t k = want - have > 1024 ? 1024 : (uint32_t)(want - have); vr_sound(NULL, zero, k); have += k; }
	}
	char dir[PATH_MAX], path[PATH_MAX];
	home_dir_of(dir, sizeof dir, "Videos");
	snprintf(path, sizeof path, "%.4000s/%.60s", dir, vr.name);
	if (vr.mp_open) {
		uint8_t si[34];
		if (vr.sound) { vr_flac_block(); flac_streaminfo(&vr.fl, si); }
		uint64_t bytes = mp4_bytes(&vr.mp);
		int e = mp4_end(&vr.mp, (uint64_t)((end - vr.t0) / 1000), si);
		vr.mp_open = 0;
		char sz[32], len[32];
		size_text(sz, sizeof sz, bytes);
		time_text(len, sizeof len, end - vr.t0);
		if (!vr.pictures) { unlink(path); rec_say(P_VIDEO, 1, "Nothing was recorded%s%s.", why ? ": " : "", why ? why : ""); }
		else if (e) rec_say(P_VIDEO, 1, "Could not finish \"%s\": %s.", vr.name, strerror(-e));
		else if (why) rec_say(P_VIDEO, 1, "Stopped (%s). Saved \"%s\" in Videos, %s, %s.", why, vr.name, len, sz);
		else if (vr.sound < 0 || vr.rs.lost) rec_say(P_VIDEO, 1, "Some audio was lost. Saved %s in Videos.", vr.name);
		else rec_say(P_VIDEO, 0, "Saved \"%s\" in Videos, %s, %s.", vr.name, len, sz);
	}
	if (dbg) fprintf(stderr, "vsnip: screen recording ended: %lu pictures\n", vr.pictures);
	memset(&vr, 0, sizeof vr);
	if (win) { rearm(); vwin_redraw(win); }
}

static void vr_size(void *data, struct voidix_capture_recording *r, uint32_t w, uint32_t h, uint32_t refresh)
{
	(void)data; (void)r;
	if (vr.on != 1) return;
	double fps = refresh ? refresh / 1000.0 : 60;
	struct rv_buffer b[REC_BUFFERS];
	vr.enc = rv_open((int)w, (int)h, fps, REC_BUFFERS, b, vr.why, sizeof vr.why);
	if (!vr.enc) { char why[200]; snprintf(why, sizeof why, "%s", vr.why); vr_stop(why); return; }
	if (dbg) fprintf(stderr, "vsnip: recording %ux%u at %.3f Hz with %s\n", w, h, fps, rv_driver(vr.enc));
	for (int i = 0; i < REC_BUFFERS; i++) {
		voidix_capture_recording_add_buffer(vr.r, b[i].fd, b[i].stride, b[i].offset, (uint32_t)(b[i].modifier >> 32), (uint32_t)b[i].modifier);
		close(b[i].fd);
	}
	wl_display_flush(dpy);
	vr.w = (int)w; vr.h = (int)h; vr.mhz = (int)refresh;
	vr.mp.width = (int)w; vr.mp.height = (int)h;
	vr.on = 2;
	vwin_redraw(win);
}

static void vr_frame_ready(void *data, struct voidix_capture_recording *r, uint32_t index, uint32_t hi, uint32_t lo)
{
	(void)data; (void)r;
	if (vr.on != 2) return;
	long long t = (long long)(((uint64_t)hi << 32 | lo) * 1000) - vr.t0;
	int freed = rv_frame(vr.enc, (int)index, t > 0 ? (uint64_t)t / 1000 : 0, vr_picture, NULL);
	if (freed == -2) { vr_stop("the graphics chip's encoder failed"); return; }
	if (freed >= 0) { voidix_capture_recording_release(vr.r, (uint32_t)freed); wl_display_flush(dpy); }
}

static void vr_stopped(void *data, struct voidix_capture_recording *r, const char *reason)
{
	(void)data; (void)r;
	char why[200];
	snprintf(why, sizeof why, "%s", reason);
	vr_stop(why);
}

static const struct voidix_capture_recording_listener vr_listener = { vr_size, vr_frame_ready, vr_stopped };

static void vr_start(void)
{
	if (recording()) return;
	if (wl_proxy_get_version((struct wl_proxy *)cap) < 2) { rec_say(P_VIDEO, 1, "This compositor cannot record the screen."); return; }
	char dir[PATH_MAX];
	home_dir_of(dir, sizeof dir, "Videos");
	memset(&vr, 0, sizeof vr);
	int fd = rec_new_file(dir, "Recording", "mp4", vr.name, sizeof vr.name);
	if (fd < 0) { rec_say(P_VIDEO, 1, "Could not make the file: %s.", strerror(errno)); return; }
	vr.t0 = rs_now_ns();
	if (want_sound) {
		int e = rs_open(&vr.rs, vr.t0);
		if (!e && vwin_watch_fd(win, vr.rs.fd, vr_sound_ready, NULL)) { rs_close(&vr.rs); e = -EMFILE; }
		if (!e) { vr.sound = 1; flac_init(&vr.fl); }
		else if (dbg) fprintf(stderr, "vsnip: no sound for the video: %s\n", strerror(-e));
	}
	if (mp4_begin(&vr.mp, fd, 0, 0, vr.sound)) { close(fd); if (vr.sound) { vwin_unwatch_fd(win, vr.rs.fd); rs_close(&vr.rs); } rec_say(P_VIDEO, 1, "Out of memory."); return; }
	vr.mp_open = 1;
	vr.on = 1;
	vr.r = voidix_capture_record(cap, want_pointer ? 1 : 0);
	voidix_capture_recording_add_listener(vr.r, &vr_listener, NULL);
	wl_display_flush(dpy);
	rec_msg_page = -1;
	if (want_sound && !vr.sound) rec_say(P_VIDEO, 1, "Recording without sound (the sound service is not there).");
	rearm();
}

/* -- the sound recording: a WAV file -- */

static void ar_stop(const char *why);
static int audio_precision = 1; /* 24-bit WAV by default */
static const unsigned audio_bits[] = { 16, 24, 32 };

static void ar_ready(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)fd; (void)ud;
	if (!ar.on) return;
	if (rs_take32(&ar.rs, wav_put32, &ar.wav) < 0) ar_stop("the sound service ended");
	else if (ar.wav.err) ar_stop(NULL);
}

static void ar_stop(const char *why)
{
	if (!ar.on) return;
	long long end = rs_now_ns(), t0 = ar.rs.t0;
	if (rs_take32(&ar.rs, wav_put32, &ar.wav) < 0) why = "the sound service ended";
	rs_pad_to32(&ar.rs, end, wav_put32, &ar.wav);
	vwin_unwatch_fd(win, ar.rs.fd);
	rs_close(&ar.rs);
	uint64_t bytes = ar.wav.bytes + 80;
	int e = wav_end(&ar.wav);
	char sz[32], len[32];
	size_text(sz, sizeof sz, bytes);
	time_text(len, sizeof len, end - t0);
	if (e) rec_say(P_SOUND, 1, "Could not finish \"%s\": %s.", ar.name, strerror(-e));
	else if (why) rec_say(P_SOUND, 1, "Stopped (%s). Saved \"%s\" in Audio, %s, %s.", why, ar.name, len, sz);
	else if (ar.rs.lost) rec_say(P_SOUND, 1, "Audio dropped. Saved incomplete clip as %s.", ar.name);
	else if (!ar.rs.last_signal_ns) rec_say(P_SOUND, 1, "No sound detected. %s is silent.", ar.name);
	else rec_say(P_SOUND, 0, "Saved \"%s\" in Audio, %s, %s.", ar.name, len, sz);
	ar.on = 0;
	if (win) { rearm(); vwin_redraw(win); }
}

static void ar_start(void)
{
	if (recording()) return;
	char dir[PATH_MAX];
	home_dir_of(dir, sizeof dir, "Audio");
	memset(&ar, 0, sizeof ar);
	int fd = rec_new_file(dir, "Recording", "wav", ar.name, sizeof ar.name);
	if (fd < 0) { rec_say(P_SOUND, 1, "Could not make the file: %s.", strerror(errno)); return; }
	int e = rs_open32(&ar.rs, rs_now_ns());
	if (!e && vwin_watch_fd(win, ar.rs.fd, ar_ready, NULL)) e = -EMFILE;
	if (!e) {
		e = wav_begin_bits(&ar.wav, fd, audio_bits[audio_precision]);
		if (e) vwin_unwatch_fd(win, ar.rs.fd);
	}
	if (e) {
		rs_close(&ar.rs);
		close(fd);
		char path[PATH_MAX];
		snprintf(path, sizeof path, "%.4000s/%.60s", dir, ar.name);
		unlink(path);
		rec_say(P_SOUND, 1, "Could not start audio recording: %s.", strerror(-e));
		return;
	}
	ar.on = 1;
	rec_msg_page = -1;
	rearm();
}

static void stop_all(void) { vr_stop(NULL); ar_stop(NULL); }

/* -- the screen's mode, from wl_output -- */

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t tr)
{ (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)tr; }
static void out_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{
	(void)d; (void)o;
	if (flags & WL_OUTPUT_MODE_CURRENT) { out_w = w; out_h = h; out_mhz = refresh; if (win) vwin_redraw(win); }
}
static void out_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void out_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static const struct wl_output_listener out_listener = { out_geometry, out_mode, out_done, out_scale };

/* ---- drawing ------------------------------------------------------------------------------------------------------------- */

static int S_(int n) { return n * win->scale; }
static struct vui_rect R(int x, int y, int w, int h) { return (struct vui_rect){ x, y, w, h }; }

static void fill(struct vk_canvas *c, int x, int y, int w, int h, uint32_t col) { vk_rrect(c, (float)x, (float)y, (float)w, (float)h, 0, col); }

static void sel_rect(int *x, int *y, int *w, int *h)
{
	int x0 = sel_a_x < sel_b_x ? sel_a_x : sel_b_x, x1 = sel_a_x < sel_b_x ? sel_b_x : sel_a_x;
	int y0 = sel_a_y < sel_b_y ? sel_a_y : sel_b_y, y1 = sel_a_y < sel_b_y ? sel_b_y : sel_a_y;
	*x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}

static void pill(struct vk_canvas *c, int cx, int top, const char *text, int px)
{
	int tw = vk_text_width(win->font, VK_REGULAR, px, text);
	int pad = S_(10), h = px + S_(12);
	vk_rrect(c, (float)(cx - tw / 2 - pad), (float)top, (float)(tw + 2 * pad), (float)h, (float)h / 2, C_TILE);
	vk_text(c, win->font, VK_REGULAR, px, cx - tw / 2, top, h, text, C_TEXT, tw + 4);
}

typedef uint32_t four __attribute__((vector_size(16), aligned(4), may_alias));

static void dim_row(uint32_t *to, const uint32_t *px, int n)
{
	int x = 0;
	for (; x + 4 <= n; x += 4) {
		four p = *(const four *)(px + x);
		*(four *)(to + x) = 0xff000000u | ((p >> 1) & 0x007f7f7fu) | ((p >> 3) & 0x001f1f1fu);
	}
	for (; x < n; x++) to[x] = 0xff000000u | ((px[x] >> 1) & 0x007f7f7fu) | ((px[x] >> 3) & 0x001f1f1fu);
}

static void bright_row(uint32_t *to, const uint32_t *px, int n)
{
	int x = 0;
	for (; x + 4 <= n; x += 4) *(four *)(to + x) = *(const four *)(px + x) | 0xff000000u;
	for (; x < n; x++) to[x] = px[x] | 0xff000000u;
}

/* The picture, dark but for what is chosen. While the pointer moves only the parts it changes are made (vkit/vk_page.h). */
static void draw_picture(struct vk_canvas *c, struct vk_clip sel)
{
	int W = c->w;
	struct vk_clip all = { 0, 0, W, c->h }, k;
	if (c->page) {
		int notes = vk_note(c, vk_two(1, pic_number), all, (struct vk_clip){ 0 }, 0xff000000u);
		if (sel.x0 < sel.x1 && sel.y0 < sel.y1) vk_note(c, 2, sel, sel, 0x80ffffffu);
		if (notes) return;
	}
	for (int i = 0; vk_next(c, &i, all, &k);)
		for (int y = k.y0; y < k.y1; y++) {
			const uint32_t *px = view_base + (size_t)y * W;
			uint32_t *to = vk_row(c, y);
			int in = y >= sel.y0 && y < sel.y1, a = in ? sel.x0 : k.x1, b = in ? sel.x1 : k.x1;
			a = a < k.x0 ? k.x0 : a > k.x1 ? k.x1 : a;
			b = b < a ? a : b > k.x1 ? k.x1 : b;
			dim_row(to + k.x0, px + k.x0, a - k.x0);
			bright_row(to + a, px + a, b - a);
			dim_row(to + b, px + b, k.x1 - b);
		}
}

static void draw_area(struct vk_canvas *c)
{
	int W = c->w, H = c->h;
	if (ensure_views(W, H)) { vk_fill(c, 0xff000000u); return; }
	int sx, sy, sw, sh;
	sel_rect(&sx, &sy, &sw, &sh);
	draw_picture(c, have_sel ? vk_cut((struct vk_clip){ sx, sy, sx + sw, sy + sh }, (struct vk_clip){ 0, 0, W, H }) : (struct vk_clip){ 0 });
	if (have_sel && sw > 0 && sh > 0) {
		int t = S_(1);
		fill(c, sx - t, sy - t, sw + 2 * t, t, C_TEXT);           /* the frame, just outside the picture */
		fill(c, sx - t, sy + sh, sw + 2 * t, t, C_TEXT);
		fill(c, sx - t, sy, t, sh, C_TEXT);
		fill(c, sx + sw, sy, t, sh, C_TEXT);
		int pw = (int)((long long)sw * pic.w / W), ph = (int)((long long)sh * pic.h / H);
		char label[40];
		snprintf(label, sizeof label, "%d \xc3\x97 %d", pw, ph);
		int px = S_(12), tw = vk_text_width(win->font, VK_SEMIBOLD, px, label), lh = px + S_(10), lw = tw + S_(16);
		int lx = sx + sw - lw, ly = sy + sh + S_(8);
		if (ly + lh > H) ly = sy + sh - lh - S_(8);
		if (ly < 0) ly = 0;
		if (lx < 0) lx = 0;
		if (lx + lw > W) lx = W - lw;
		vk_rrect(c, (float)lx, (float)ly, (float)lw, (float)lh, (float)S_(6), C_TILE);
		vk_text(c, win->font, VK_SEMIBOLD, px, lx + S_(8), ly, lh, label, C_TEXT, tw + 4);
	} else {
		if (ptr_x >= 0 && ptr_y >= 0) {                                      /* hairlines through the pointer */
			uint32_t line = VK_RGBA(LOOK_TEXT, 0x90);
			fill(c, 0, ptr_y, W, 1, line);
			fill(c, ptr_x, 0, 1, H, line);
		}
		pill(c, W / 2, S_(28), "Drag to choose an area   \xc2\xb7   Esc to cancel", S_(14));
	}
}

static void tile(struct vui_rect r, int icon, const char *title, const char *sub, int *clicked)
{
	if (vui_tile(&ui, r, S_(25))) *clicked = 1;
	int pad = S_(19), width = r.w - 2 * pad;
	vk_icon(ui.cv, icon, r.x + S_(18), r.y + S_(15), S_(29), C_LIGHT);
	vui_text(&ui, r.x + pad, r.y + S_(49), S_(22), title, S_(16), C_TEXT, VK_SEMIBOLD, width);
	vui_text(&ui, r.x + pad, r.y + S_(71), S_(20), sub, S_(13), C_TEXT2, VK_REGULAR, width);
}

/* A title line with a switch at its right (the Record screen page's options). */
static int switch_row(int x, int y, int w, const char *label, const char *sub, int on, int enabled)
{
	vui_text(&ui, x, y, S_(20), label, S_(14), enabled ? C_TEXT : C_TEXT2, VK_REGULAR, w - S_(60));
	if (sub) vui_text(&ui, x, y + S_(20), S_(18), sub, S_(12), C_TEXT2, VK_REGULAR, w - S_(60));
	return vui_toggle(&ui, x + w - S_(44), y + S_(sub ? 7 : -2), on, enabled);
}

/* The time since the start, big, with a red dot in front of it while recording. */
static void clock_line(int x, int y, int w)
{
	char t[32];
	time_text(t, sizeof t, rs_now_ns() - rec_started());
	int d = S_(13);
	vk_rrect(ui.cv, (float)VX(&ui, x), (float)VY(&ui, y + (S_(32) - d) / 2), (float)d, (float)d, (float)d / 2, C_DANGER);
	vui_text(&ui, x + d + S_(10), y, S_(32), t, S_(23), C_TEXT, VK_SEMIBOLD, w - d - S_(10));
}

static void page_shot(int M, int W)
{
	vui_text(&ui, M, S_(101), S_(20), "Area shortcut    Windows + Shift + S", S_(13), C_TEXT2, VK_REGULAR, W);
	if (mode == M_WAIT || mode == M_ASK) {
		long long left = fire_at - vwin_now_ms();
		char msg[80];
		if (mode == M_WAIT) snprintf(msg, sizeof msg, "Taking the picture in %d\xe2\x80\xa6", (int)((left + 999) / 1000 < 0 ? 0 : (left + 999) / 1000));
		else snprintf(msg, sizeof msg, "Taking the picture\xe2\x80\xa6");
		vui_text(&ui, M, S_(142), S_(40), msg, S_(22), C_TEXT, VK_SEMIBOLD, W);
		if (mode == M_WAIT && vui_button(&ui, R(M, S_(198), S_(110), S_(34)), "Cancel", 0, 1)) { mode = M_MENU; vwin_wake_at(win, 0); }
	} else {
		int gap = S_(LOOK_INSET), tw = (W - gap) / 2, th = S_(104), ty = S_(129);
		gap = W - 2 * tw;
		int go_area = 0, go_full = 0;
		tile(R(M, ty, tw, th), VK_ICON_SNIP, "Area", "Drag to select", &go_area);
		const char *sub = "Capture the whole display";
		if (vk_text_width(ui.font, VK_REGULAR, S_(13), sub) > tw - S_(38)) sub = "Entire display";
		tile(R(M + tw + gap, ty, tw, th), VK_ICON_IMAGE, "Full screen", sub, &go_full);
		int dy = ty + th + S_(20);
		vui_text(&ui, M, dy, S_(36), "Delay", S_(14), C_TEXT, VK_REGULAR, S_(60));
		static const int delays[] = { 0, 3, 5, 10 };
		static const char *const labels[] = { "None", "3 s", "5 s", "10 s" };
		int sel = 0;
		while (sel < 3 && delays[sel] != delay_secs) sel++;
		int picked = vui_choice(&ui, R(M + S_(64), dy, W - S_(64), S_(36)), labels, 4, sel, 1, C_PANEL);
		if (picked >= 0) delay_secs = delays[picked];
		if (go_area || go_full) {
			status[0] = 0;
			pending_kind = go_area ? K_AREA : K_FULL;
			if (delay_secs > 0) { mode = M_WAIT; fire_at = vwin_now_ms() + delay_secs * 1000LL; }
			else { mode = M_ASK; fire_at = 0; request_picture(pending_kind, 0); }
		}
	}
	if (!status[0] && mode == M_MENU)
		vui_text(&ui, M, S_(301), S_(22), "Copied to clipboard and saved in Screenshots", S_(13), C_TEXT2, VK_REGULAR, W);
	if (status[0]) vui_text(&ui, M, S_(299), S_(26), status, S_(13), status_err ? C_DANGER : C_TEXT2, VK_REGULAR, W);
}

static void page_video(int M, int W)
{
	char mode_text[80] = "Full screen", size[32];
	int w = vr.on == 2 ? vr.w : out_w, h = vr.on == 2 ? vr.h : out_h, mhz = vr.on == 2 ? vr.mhz : out_mhz;
	if (w > 0 && h > 0 && mhz > 0) snprintf(mode_text, sizeof mode_text, "%d \xc3\x97 %d  \xc2\xb7  %d Hz", w, h, (mhz + 500) / 1000);
	else if (w > 0 && h > 0) snprintf(mode_text, sizeof mode_text, "%d \xc3\x97 %d", w, h);
	if (vr.on) {
		clock_line(M, S_(105), W);
		size_text(size, sizeof size, mp4_bytes(&vr.mp));
		char line[160];
		snprintf(line, sizeof line, "%s  \xc2\xb7  %s", mode_text, vr.on == 2 ? size : "starting\xe2\x80\xa6");
		vui_text(&ui, M, S_(137), S_(20), line, S_(13), C_TEXT2, VK_REGULAR, W);
	} else {
		vui_text(&ui, M, S_(105), S_(32), mode_text, S_(23), C_TEXT, VK_SEMIBOLD, W);
		vui_text(&ui, M, S_(137), S_(20), "The whole screen at its full resolution and refresh rate", S_(13), C_TEXT2, VK_REGULAR, W);
	}
	int idle = !recording();
	if (switch_row(M, S_(173), W, "Record the sound playing", "Lossless 16-bit stereo mix", want_sound, idle)) want_sound = !want_sound;
	if (switch_row(M, S_(221), W, "Show the pointer", NULL, want_pointer, idle)) want_pointer = !want_pointer;
	if (vr.on) { if (vui_button(&ui, R(M, S_(255), S_(150), S_(34)), "Stop recording", 2, 1)) vr_stop(NULL); }
	else if (vui_button(&ui, R(M, S_(255), S_(150), S_(34)), "Start recording", 1, idle)) vr_start();
	if (rec_msg_page == P_VIDEO) vui_text(&ui, M, S_(299), S_(26), rec_msg, S_(13), rec_msg_err ? C_DANGER : C_TEXT2, VK_REGULAR, W);
	else if (!vr.on) vui_text(&ui, M, S_(301), S_(22), "Saved in Videos \xe2\x80\xba Recordings as MP4 (H.264 and FLAC)", S_(13), C_TEXT2, VK_REGULAR, W);
}

static void page_sound(int M, int W)
{
	if (ar.on) {
		clock_line(M, S_(105), W);
		char size[32], line[120];
		size_text(size, sizeof size, ar.wav.bytes + 80);
		snprintf(line, sizeof line, "WAV  \xc2\xb7  48 kHz  \xc2\xb7  %u-bit stereo  \xc2\xb7  %s", ar.wav.bits, size);
		vui_text(&ui, M, S_(137), S_(20), line, S_(13), C_TEXT2, VK_REGULAR, W);
	} else {
		vui_text(&ui, M, S_(105), S_(32), "The sound playing", S_(23), C_TEXT, VK_SEMIBOLD, W);
		vui_text(&ui, M, S_(137), S_(20), "Uncompressed WAV  \xc2\xb7  48 kHz stereo", S_(13), C_TEXT2, VK_REGULAR, W);
	}
	if (ar.on) {
		int recent = ar.rs.last_signal_ns && rs_now_ns() - ar.rs.last_signal_ns < 1500000000LL;
		const char *status = ar.rs.lost ? "Some audio was dropped" : recent ? "Receiving sound" :
		                     ar.rs.last_signal_ns ? "Currently silent" : "Waiting for sound";
		vui_text(&ui, M, S_(173), S_(20), status, S_(14), ar.rs.lost ? C_DANGER : C_TEXT, VK_SEMIBOLD, W);
	} else {
		static const char *const formats[] = { "16-bit", "24-bit", "32-bit" };
		int choice = vui_choice(&ui, R(M, S_(169), W, S_(32)), formats, 3, audio_precision, !recording(), C_PANEL);
		if (choice >= 0) audio_precision = choice;
	}
	vui_text(&ui, M, S_(211), S_(20), "Records all apps before speaker volume and mute.", S_(13), C_TEXT2, VK_REGULAR, W);
	if (ar.on) { if (vui_button(&ui, R(M, S_(255), S_(150), S_(34)), "Stop recording", 2, 1)) ar_stop(NULL); }
	else if (vui_button(&ui, R(M, S_(255), S_(150), S_(34)), "Start recording", 1, !recording())) ar_start();
	if (rec_msg_page == P_SOUND) vui_text(&ui, M, S_(299), S_(26), rec_msg, S_(13), rec_msg_err ? C_DANGER : C_TEXT2, VK_REGULAR, W);
	else if (!ar.on) vui_text(&ui, M, S_(301), S_(22), "Saved in Audio \xe2\x80\xba Recordings", S_(13), C_TEXT2, VK_REGULAR, W);
}

static void draw_menu(struct vk_canvas *c)
{
	vui_begin(&ui, c);
	vk_fill(c, C_BG);
	int M = S_(LOOK_GROUP), W = c->w - 2 * M;
	if (W > S_(LOOK_WIDTH(360))) { W = S_(LOOK_WIDTH(360)); M = (c->w - W) / 2; }
	vui_header(&ui, "Screen Recorder", 0);
	static const char *const pages[] = { "Screenshot", "Record screen", "Audio Recorder" };
	int busy = recording() || mode != M_MENU;                 /* (the page stays while something runs on it) */
	int picked = vui_choice(&ui, R(M, S_(LOOK_TOP + 13), W, S_(34)), pages, 3, page, !busy, C_PANEL);
	if (picked >= 0 && !busy) page = picked;
	if (page == P_SHOT) page_shot(M, W);
	else if (page == P_VIDEO) page_video(M, W);
	else page_sound(M, W);
	vui_end(&ui);
}

static int area_ready(void) { return mode == M_AREA && pic.px && win->w >= pic.w * 9 / 10 && win->h >= pic.h * 9 / 10; }

static void draw(struct vwin *w, struct vk_canvas *c)
{
	(void)w;
	if (dbg) fprintf(stderr, "vsnip: draw %dx%d scale %d mode %d ready %d\n", c->w, c->h, win->scale, mode, area_ready());
	if (area_ready()) draw_area(c);
	else draw_menu(c);
	rearm();
}

static void rearm(void)
{
	long long next = 0;
	if (mode == M_WAIT) {
		long long left = fire_at - vwin_now_ms();
		next = vwin_now_ms() + (left > 250 ? 250 : left > 0 ? left : 1);
	}
	if (recording()) {                                         /* the clock on the page: once a second, while recording */
		long long ms = (rs_now_ns() - rec_started()) / 1000000;
		long long at = vwin_now_ms() + 1000 - (ms % 1000 + 1000) % 1000 + 5;
		if (!next || at < next) next = at;
	}
	if (quit_at && (!next || quit_at < next)) next = quit_at;
	vwin_wake_at(win, next);
}

static void on_timer(struct vwin *w)
{
	(void)w;
	long long now = vwin_now_ms();
	if (quit_at && now >= quit_at) { stop_all(); vwin_quit(win); return; }
	if (mode == M_WAIT) {
		if (now >= fire_at) { mode = M_ASK; request_picture(pending_kind, 0); }
		vwin_redraw(win);
	}
	if (recording()) vwin_redraw(win);
	rearm();
}

/* ---- the area ------------------------------------------------------------------------------------------------------------ */

/* The snip is over (saved, or given up): back to the window, or quit if the keys started the app. */
static void finish_area(int saved)
{
	(void)saved;
	have_sel = dragging = 0;
	drop_picture();
	mode = M_MENU;
	if (key_only) { vwin_quit(win); return; }
	vwin_set_fullscreen(win, 0);
	vwin_redraw(win);
}

static void commit_area(void)
{
	int x, y, w, h;
	sel_rect(&x, &y, &w, &h);
	if (w < S_(4) || h < S_(4)) { have_sel = dragging = 0; vwin_redraw(win); return; }       /* a click, not a box */
	int W = view_w ? view_w : win->w, H = view_h ? view_h : win->h;
	int px = (int)((long long)x * pic.w / W), py = (int)((long long)y * pic.h / H);
	int pw = (int)(((long long)(x + w) * pic.w + W - 1) / W) - px, ph = (int)(((long long)(y + h) * pic.h + H - 1) / H) - py;
	if (px + pw > pic.w) pw = pic.w - px;
	if (py + ph > pic.h) ph = pic.h - py;
	int ok = take(px, py, pw, ph) == 0;
	finish_area(ok);
}

static void on_pointer(struct vwin *w, int what, int x, int y, int button)
{
	(void)w;
	if (dbg && what != VW_PTR_MOVE) fprintf(stderr, "vsnip: pointer %d at %d,%d button %d (mode %d ready %d)\n", what, x, y, button, mode, area_ready());
	if (area_ready()) {
		if (x < 0) x = 0;
		if (y < 0) y = 0;
		if (x > win->w) x = win->w;
		if (y > win->h) y = win->h;
		if (what == VW_PTR_LEAVE) { ptr_x = ptr_y = -1; vwin_redraw(win); return; }
		ptr_x = x < win->w ? x : win->w - 1;
		ptr_y = y < win->h ? y : win->h - 1;
		if (what == VW_PTR_DOWN && button == BTN_LEFT) { sel_a_x = sel_b_x = x; sel_a_y = sel_b_y = y; dragging = 1; have_sel = 1; }
		else if (what == VW_PTR_MOVE && dragging) {
			sel_b_x = x; sel_b_y = y;
			vwin_redraw(win);
			return;
		}
		else if (what == VW_PTR_UP && button == BTN_LEFT && dragging) { sel_b_x = x; sel_b_y = y; dragging = 0; commit_area(); return; }
		vwin_redraw(win);
		return;
	}
	if (mode == M_AREA) return;                                  /* waiting for the window to become fullscreen */
	vui_pointer(&ui, what, x, y, button);
}

static void on_key(struct vwin *w, unsigned code, uint32_t ch, int mods)
{
	(void)w; (void)ch; (void)mods;
	if (mode == M_MENU && (mods & VW_CTRL) && code == KEY_W) { stop_all(); vwin_quit(w); return; }
	if (mode == M_AREA || mode == M_ASK || mode == M_WAIT) {
		if (code == KEY_ESC) {
			if (mode == M_AREA) finish_area(0);
			else if (mode == M_WAIT) { mode = M_MENU; vwin_wake_at(win, 0); vwin_redraw(win); }
		}
		return;
	}
	vui_key(&ui, code, ch, mods);
}

static void on_scroll(struct vwin *w, int x, int y, int dy) { (void)w; (void)x; (void)y; (void)dy; }
/* Called from inside vwin_create (first configure), when the global `win` is not set yet: use the argument. */
static void on_resized(struct vwin *w) { vwin_redraw(w); }
static int on_close(struct vwin *w) { (void)w; stop_all(); return 1; }   /* a recording is kept */

/* SIGTERM, SIGINT, SIGHUP (the session ending, vinit stopping the app): the recording is finished and kept, then quit. */
static void on_signal(struct vwin *w, int fd, void *ud)
{
	(void)ud;
	struct signalfd_siginfo si;
	while (read(fd, &si, sizeof si) == (ssize_t)sizeof si) {}
	stop_all();
	vwin_quit(w);
}

static const struct vwin_ops ops = { .draw = draw, .pointer = on_pointer, .scroll = on_scroll, .key = on_key, .timer = on_timer,
	.resized = on_resized, .close = on_close };

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	dbg = getenv("VSNIP_DEBUG") != NULL;
	const char *h = getenv("VSNIP_HOME");
	if (!h || !*h) h = getenv("HOME");
	if (!h || !*h) { struct passwd *pw = getpwuid(getuid()); h = pw ? pw->pw_dir : "/root"; }
	char *rh = realpath(h, NULL);
	if (rh) home = rh;
	else vk_set(&home, "%s", h);
	int secs = 0;
	for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
	vwin_set_prepare(prepare, NULL);
	win = vwin_create("Screen Recorder", "snipping", LOOK_WIDTH(360), 360, 440, 360, &ops, NULL);
	if (!win) return 1;
	if (dbg) fprintf(stderr, "vsnip: window made, %dx%d scale %d, mode %d\n", win->w, win->h, win->scale, mode);
	if (!cap) { fprintf(stderr, "vsnip: not allowed to take pictures of the screen\n"); vwin_destroy(win); return 1; }
	vui_init(&ui, win);
	vwin_page(win);
	sigset_t sigs;
	sigemptyset(&sigs);
	sigaddset(&sigs, SIGTERM); sigaddset(&sigs, SIGINT); sigaddset(&sigs, SIGHUP);
	int sfd = sigprocmask(SIG_BLOCK, &sigs, NULL) ? -1 : signalfd(-1, &sigs, SFD_NONBLOCK | SFD_CLOEXEC);
	if (sfd >= 0) vwin_watch_fd(win, sfd, on_signal, NULL);
	if (secs) quit_at = vwin_now_ms() + secs * 1000L;
	vwin_redraw(win);
	rearm();
	vwin_run(win);
	stop_all();
	int err = wl_display_get_error(dpy);
	if (err && dbg) fprintf(stderr, "vsnip: the connection ended with error %d\n", err);
	drop_picture();
	vwin_destroy(win);
	return 0;
}
