/* hg: the headless compositor hh with vcomp's real drawing code (gpu.c) on the computer's own GPU, off the screen (a render
   node, no display). tools/voidix/bhg.sh builds it; real-gpu.sh runs it. What gpu_stub.c cannot show can be seen and timed so:
   blur, shadows, transparency.
     "MS rshot FILE"   the screen as the GPU draws it (PPM)
     HG_CHECK=1        each frame is drawn as vcomp does, only where something changed, then all of it; every pixel must be the same
     HG_OVERLAP=1      ... and each frame gets two more parts, a column and a bar that cross, so that parts overlap all the time
     HG_WALL=NAME      one of the wallpapers (default smoke) */
#define _GNU_SOURCE
#include "srv_priv.h"
#include "draw.h"
#include "gpu.h"
#include "kms.h"
#include <GLES2/gl2.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* what hh.c uses of gpu_stub.c */
uint32_t *hh_rcanvas; int hh_rw, hh_rh; struct rect hh_clip;
unsigned long long hh_tex_rows, hh_tex_px, hh_text_pos_draws, hh_layouts;
unsigned long long hh_tex_bytes(void) { return 0; }
const uint32_t *hh_tex(unsigned t, int *w, int *h) { (void)t; (void)w; (void)h; return NULL; }
/* gpu.c without a display: no layouts, no framebuffers, and never the running desktop's log */
int kms_plane_modifiers(struct kms *k, uint32_t f, uint64_t *o, int m) { (void)k; (void)f; (void)o; (void)m; return -1; }
int kms_present_fb(struct kms *k, uint32_t f) { (void)k; (void)f; return -1; }
int kms_ext_present_fb(struct kms *k, uint32_t f) { (void)k; (void)f; return -1; }
int __real_ioctl(int fd, unsigned long req, ...);
int __wrap_ioctl(int fd, unsigned long req, ...)
{
	va_list ap;
	va_start(ap, req);
	void *arg = va_arg(ap, void *);
	va_end(ap);
	if (req == DRM_IOCTL_MODE_ADDFB2) { ((struct drm_mode_fb_cmd2 *)arg)->fb_id = 1; return 0; }
	if (req == DRM_IOCTL_MODE_RMFB) return 0;
	return __real_ioctl(fd, req, arg);
}
FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode) { return __real_fopen(strcmp(path, "/run/vcomp-gpu.log") ? path : "/dev/null", mode); }

static struct srv *srv;
static struct gpu gpu;
static struct gpu_wallpaper wall;
static int W, H, check, fresh = 1;
static long frames, wrong, crossed;
static struct region dmg;

static void report(void) { if (check) printf("hg: %ld frames checked, %ld wrong (parts overlapped in %ld)\n", frames, wrong, crossed); }

struct gpu *hh_gpu(struct srv *s, int w, int h)
{
	static struct kms k;
	char err[256], path[300];
	srv = s; W = k.width = w; H = k.height = h;
	check = getenv("HG_CHECK") != NULL;
	k.fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	snprintf(k.path, sizeof k.path, "renderD128");
	if (k.fd < 0 || gpu_open(&gpu, &k, err, sizeof err)) { fprintf(stderr, "hg: no GPU: %s\n", k.fd < 0 ? "no render node" : err); exit(77); }
	snprintf(path, sizeof path, LOOK_ART_DIR "/%s", getenv("HG_WALL") ? getenv("HG_WALL") : "smoke");
	int pw, ph, fw, fh;
	uint32_t *pix = look_picture_read(path, &pw, &ph), *fit = pix ? draw_fill_picture(pix, pw, ph, W, H, &fw, &fh) : NULL;
	if (fit) wall = gpu_wallpaper_new(&gpu, fw, fh, fit, 0);
	free(pix); free(fit);
	atexit(report);
	return &gpu;
}

static void background(void *ctx)
{
	(void)ctx;
	if (wall.texture) gpu_wallpaper_draw(&gpu, &wall, (struct rect){ 0, 0, W, H });
	else gpu_fill(&gpu, (struct rect){ 0, 0, W, H }, 0x203040, 1);
}

static void draw(struct rect c)
{
	gpu_set_clip(&gpu, c.x, c.y, c.w, c.h);
	gpu_begin(&gpu);
	srv_render_frame(srv, c, background, NULL);
}

static uint32_t *screen(uint32_t *out)
{
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
	return out;
}

void hh_real_damage(struct rect r) { region_add(&dmg, rect_clip(r, W, H)); }

/* One frame, as vcomp's frame_clip and scene. The buffer is never handed on, so it holds the frame before. */
void hh_real_frame(void)
{
	if (!check || !gpu.w || (!dmg.n && !fresh)) return;
	static uint32_t *part, *all;
	if (!part) { part = malloc((size_t)W * H * 4); all = malloc((size_t)W * H * 4); }
	if (!part || !all) return;
	struct region cl = dmg;
	region_clear(&dmg);
	if (fresh) region_add(&cl, (struct rect){ 0, 0, W, H });
	else if (getenv("HG_OVERLAP")) {
		static unsigned k;
		k = k * 1103515245 + 12345;
		int x = (int)(k >> 8) % (W - 100), y = (int)(k >> 16) % (H * 3 / 4 - 50);
		region_add(&cl, (struct rect){ x, 0, 60, H * 3 / 4 });          /* (not down to the blurred bar: a part takes that in whole) */
		region_add(&cl, (struct rect){ 0, y, W, 50 });
	}
	fresh = 0;
	region_reduce(&cl, 4);
	srv_panel_clips(srv, &cl);
	int over = 0;
	for (int i = 0; i < cl.n; i++) for (int j = i + 1; j < cl.n; j++) over |= !rect_empty(rect_intersect(cl.r[i], cl.r[j]));
	crossed += over;
	for (int i = 0; i < cl.n; i++) draw(cl.r[i]);
	screen(part);
	draw((struct rect){ 0, 0, W, H });
	screen(all);
	frames++;
	long n = 0;
	int x0 = W, y0 = H, x1 = 0, y1 = 0;
	for (int y = 0; y < H; y++) {
		const uint32_t *a = part + (size_t)y * W, *b = all + (size_t)y * W;
		if (!memcmp(a, b, (size_t)W * 4)) continue;
		int sy = H - 1 - y;                                      /* (GL's rows start at the bottom) */
		for (int x = 0; x < W; x++) if ((a[x] ^ b[x]) & 0xffffff) {
			n++;
			if (x < x0) x0 = x;
			if (x > x1) x1 = x;
			if (sy < y0) y0 = sy;
			if (sy > y1) y1 = sy;
		}
	}
	if (n && wrong++ < 12) printf("hg: frame %ld: %ld pixels were not repainted, in %d,%d..%d,%d\n", frames, n, x0, y0, x1, y1);
}

int hh_real_shot(const char *file)
{
	int n = getenv("HG_TIME") ? 40 : 1;
	struct timespec a, b;
	srv->anim_now = seat_now();
	for (int k = -5; k < n; k++) {
		if (!k) { glFinish(); clock_gettime(CLOCK_MONOTONIC, &a); }
		draw((struct rect){ 0, 0, W, H });
		glFinish();
	}
	clock_gettime(CLOCK_MONOTONIC, &b);
	if (n > 1) printf("hg: a whole screen takes %.2f ms\n", ((b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) * 1e-6) / n);
	uint32_t *p = malloc((size_t)W * H * 4);
	FILE *f = p ? __real_fopen(file, "wb") : NULL;
	if (f) {
		screen(p);
		fprintf(f, "P6\n%d %d\n255\n", W, H);
		for (int y = H - 1; y >= 0; y--) for (int x = 0; x < W; x++) fwrite(&p[(size_t)y * W + x], 3, 1, f);
		fclose(f);
	}
	free(p);
	return 1;
}
