/* The wallpaper at start: read on a thread beside gpu_open, it must look exactly like one read the plain way. vcomp's own main.c and
   gpu.c on the computer's GPU, off the screen (a render node, no display). Build and run: start-wall.sh */
#define main vcomp_main
#include "../../desktop/vcomp/main.c"
#undef main
#include <GLES2/gl2.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <fcntl.h>
#include <stdarg.h>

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

static char dir[] = "/tmp/start-wall-XXXXXX";

static void look(const char *wallpaper)
{
	char p[80];
	snprintf(p, sizeof p, "%s/look", dir);
	FILE *f = fopen(p, "w");
	if (!f || fprintf(f, "wallpaper %s\n", wallpaper) < 0 || fclose(f)) { perror(p); exit(1); }
}

static void forget(const char *path)               /* out of the memory: read from the disk, as at start */
{
	int fd = open(path, O_RDONLY);
	if (fd >= 0) { posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED); close(fd); }
}

/* A picture of the user's. */
static void own_picture(int w, int h, uint32_t step)
{
	char p[80], tmp[90];
	snprintf(p, sizeof p, "%s/wallpaper", dir);
	snprintf(tmp, sizeof tmp, "%s.new", p);
	uint32_t hd[2] = { (uint32_t)w, (uint32_t)h }, *x = malloc((size_t)w * h * 4);
	for (int k = 0; k < w * h; k++) x[k] = 0xff000000u | (uint32_t)k * step;
	FILE *f = fopen(tmp, "w");
	fwrite("VXWP", 1, 4, f); fwrite(hd, 4, 2, f); fwrite(x, 4, (size_t)w * h, f);
	fclose(f); free(x);
	rename(tmp, p);
}

/* Starts the drawing code and makes the wallpaper; the picture as drawn. */
static int changed;                                /* Settings puts another picture there in the meantime */
static uint32_t *start(int W, int H, int beside, double *ms, int *packed)
{
	struct vcomp *v = calloc(1, sizeof *v);
	static struct wp_file first;
	char err[256];
	pthread_t t;
	int reading = 0;
	memset(&first, 0, sizeof first);
	v->look_dir = dir;
	v->look_fd = -1;
	v->kms.width = W;
	v->kms.height = H;
	struct look l;
	look_read(dir, &l);
	wp_which(v, &l, &first);
	forget(first.path);
	double a = mono_us();
	if (beside) reading = !pthread_create(&t, NULL, wp_read, &first);
	v->kms.fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	if (v->kms.fd < 0 || gpu_open(&v->gpu, &v->kms, err, sizeof err)) { fprintf(stderr, "no GPU: %s\n", v->kms.fd < 0 ? "no render node" : err); exit(77); }
	if (reading) pthread_join(t, NULL);
	if (changed) own_picture(1000, 700, 104729);
	bg_make(v, 1, reading ? &first : NULL);
	*ms = (mono_us() - a) / 1000;
	*packed = v->background.palette != 0;
	gpu_set_clip(&v->gpu, 0, 0, W, H);
	gpu_begin(&v->gpu);
	gpu_wallpaper_draw(&v->gpu, &v->background, (struct rect){ 0, 0, W, H });
	uint32_t *out = malloc((size_t)W * H * 4);
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, out);
	if (glGetError() != GL_NO_ERROR || first.pix || first.ix.index) { puts("FAIL  GL error or memory not given back"); exit(1); }
	gpu_wallpaper_free(&v->background);
	gpu_close(&v->gpu, &v->kms, 0);
	close(v->kms.fd);
	free(v);
	return out;
}

int main(void)
{
	static const struct { const char *name; int w, h, packed; } t[] = {
		{ "smoke", 2880, 1800, 1 }, { "mountains", 2880, 1800, 0 }, { "slant", 2880, 1800, 0 }, { "smoke", 1920, 1080, -1 }, { "picture", 2880, 1800, 0 } };
	int bad = 0;
	if (!mkdtemp(dir)) return 1;
	freopen("/dev/null", "w", stderr);
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		size_t n = (size_t)t[i].w * t[i].h;
		if (!strcmp(t[i].name, "picture")) own_picture(1000, 700, 7919);      /* (of another size than the screen) */
		look(t[i].name);
		double ma = 0, mb = 0, m;
		int pa = 0, pb = 0, same = 1;
		for (int r = 0; r < 3; r++) {
			uint32_t *a = start(t[i].w, t[i].h, 0, &m, &pa); ma += m / 3;
			uint32_t *b = start(t[i].w, t[i].h, 1, &m, &pb); mb += m / 3;
			same &= !memcmp(a, b, n * 4);
			if (!i && !r) {                            /* packed: every pixel is the file's */
				int w, h;
				uint32_t *f = look_picture_read(LOOK_ART_DIR "/smoke", &w, &h);
				for (int y = 0; f && y < h && same; y++) for (int x = 0; x < w && same; x++) {
					uint32_t g = b[(size_t)(h - 1 - y) * w + x], c = f[(size_t)y * w + x];
					same = (g & 255) == (c >> 16 & 255) && (g >> 8 & 255) == (c >> 8 & 255) && (g >> 16 & 255) == (c & 255);
				}
				free(f);
			}
			free(a); free(b);
		}
		int ok = same && pa == pb && (t[i].packed < 0 || pa == t[i].packed);
		bad |= !ok;
		printf("%s  %-10s %dx%d%s: one after the other %.0f ms, side by side %.0f ms\n", ok ? "PASS" : "FAIL", t[i].name, t[i].w, t[i].h, pa ? " packed" : "", ma, mb);
	}
	{
		double m;
		int k;
		uint32_t *old = start(2880, 1800, 0, &m, &k);
		changed = 1;
		uint32_t *b = start(2880, 1800, 1, &m, &k);
		changed = 0;
		uint32_t *a = start(2880, 1800, 0, &m, &k);
		int ok = !memcmp(a, b, 2880u * 1800 * 4) && memcmp(a, old, 2880u * 1800 * 4);
		bad |= !ok;
		printf("%s  another picture chosen while the desktop starts: the new one is shown\n", ok ? "PASS" : "FAIL");
		free(a); free(b); free(old);
	}
	char p[80];
	snprintf(p, sizeof p, "%s/look", dir); unlink(p);
	snprintf(p, sizeof p, "%s/wallpaper", dir); unlink(p);
	rmdir(dir);
	return bad;
}
