/* The Screen Recorder's video path, end to end without the compositor: rec_video.c (the GPU's converter and H.264
   encoder with our headers) and rec_mp4.c (our MP4 file, with a FLAC sound track from rec_flac.c).

   The buffers the compositor would draw into are filled by the GPU with known pictures (moving colour bars, sharp text-like
   edges, a moving block), encoded, written to an MP4 file and also decoded here by OpenH264 (a test-only decoder), which
   must give back every picture, the right size and close to the expected BT.709 colours (PSNR: brightness over 40 dB;
   colour over 30 dB, as the GPU's chroma filter differs from this test's 2x2 average at sharp colour edges). The pictures' encoding
   speed is measured too.

   usage: enc-test WIDTH HEIGHT PICTURES FPS OUT.mp4 */
#define _GNU_SOURCE
#include "rec_flac.h"
#include "rec_mp4.h"
#include "rec_video.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <wels/codec_api.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <gbm.h>

#define NBUF 4

static int W, H;
static struct mp4 mp;
static ISVCDecoder *dec;
static uint8_t *ref_y[NBUF], *ref_u[NBUF], *ref_v[NBUF];
static int order[4096];                          /* which buffer each picture came from */
static int decoded, idrs, put_count, errors;
static double psnr_y_min = 1e9, psnr_c_min = 1e9;
static FILE *annexb;
static double in_test;                            /* seconds spent decoding (not encoding) */

/* The buffers are filled the way the compositor fills them: by the GPU (EGL imports each one; a texture holding the
   picture is copied in). */
static EGLDisplay ed;
static PFNEGLCREATEIMAGEKHRPROC create_image;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_texture;

static int gl_start(void)
{
	int fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	struct gbm_device *gbm = fd < 0 ? NULL : gbm_create_device(fd);
	PFNEGLGETPLATFORMDISPLAYEXTPROC gpd = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (!gbm || !gpd) return -1;
	ed = gpd(EGL_PLATFORM_GBM_KHR, gbm, NULL);
	if (!eglInitialize(ed, NULL, NULL)) return -1;
	eglBindAPI(EGL_OPENGL_ES_API);
	EGLint ca[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
	EGLContext ctx = eglCreateContext(ed, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, ca);
	if (!eglMakeCurrent(ed, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx)) return -1;
	create_image = (void *)eglGetProcAddress("eglCreateImageKHR");
	image_texture = (void *)eglGetProcAddress("glEGLImageTargetTexture2DOES");
	return create_image && image_texture ? 0 : -1;
}

static int gl_fill(const struct rv_buffer *b, const uint32_t *px)
{
	EGLint a[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_LINUX_DRM_FOURCC_EXT, 0x34325258,
	               EGL_DMA_BUF_PLANE0_FD_EXT, b->fd, EGL_DMA_BUF_PLANE0_OFFSET_EXT, (EGLint)b->offset,
	               EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)b->stride,
	               EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, (EGLint)(b->modifier & 0xffffffff),
	               EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, (EGLint)(b->modifier >> 32), EGL_NONE };
	EGLImageKHR img = create_image(ed, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
	if (!img) return -1;
	GLuint t[2], fb[2];
	glGenTextures(2, t);
	glGenFramebuffers(2, fb);
	glBindTexture(GL_TEXTURE_2D, t[0]);
	image_texture(GL_TEXTURE_2D, img);
	glBindTexture(GL_TEXTURE_2D, t[1]);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);   /* (px: R, G, B, A bytes) */
	glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[0]);
	glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t[0], 0);
	glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[1]);
	glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t[1], 0);
	if (glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) return -1;
	glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	glFinish();
	glDeleteFramebuffers(2, fb);
	glDeleteTextures(2, t);
	PFNEGLDESTROYIMAGEKHRPROC di = (void *)eglGetProcAddress("eglDestroyImageKHR");
	di(ed, img);
	return glGetError() == GL_NO_ERROR ? 0 : -1;
}

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

static void pattern(uint32_t *px, unsigned stride, int k)
{
	for (int y = 0; y < H; y++) {
		uint32_t *row = (uint32_t *)((uint8_t *)px + (size_t)y * stride);
		for (int x = 0; x < W; x++) {
			int r, g, b;
			int bar = ((x + k * 37) * 8 / W) & 7;
			r = bar & 1 ? 230 : 20; g = bar & 2 ? 220 : 30; b = bar & 4 ? 210 : 40;
			if (y > H / 3 && y < H / 2) {                       /* "text": thin dark strokes on light */
				int on = ((x / 3 + y / 7 + k) % 5 == 0) || ((y % 11) == 0 && (x / 9) % 3);
				r = g = b = on ? 25 : 235;
			}
			if (y > 2 * H / 3) { r = (x * 255) / W; g = (y * 255) / H; b = 128; }   /* smooth gradient */
			int bx = (k * 29) % (W - W / 8), by = H / 2 + 10;
			if (x >= bx && x < bx + W / 8 && y >= by && y < by + H / 8) { r = 57; g = 89; b = 126; }
			row[x] = 0xff000000u | (uint32_t)b << 16 | (uint32_t)g << 8 | (uint32_t)r;
		}
	}
}

/* The expected limited-range BT.709 YUV of a picture (chroma: average of each 2x2 block). */
static void expect(const uint32_t *px, unsigned stride, int i)
{
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			uint32_t c = ((const uint32_t *)((const uint8_t *)px + (size_t)y * stride))[x];
			double r = (c & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c >> 16 & 255) / 255.0;
			ref_y[i][(size_t)y * W + x] = (uint8_t)lround(16 + 219 * (0.2126 * r + 0.7152 * g + 0.0722 * b));
		}
	for (int y = 0; y < H / 2; y++)
		for (int x = 0; x < W / 2; x++) {
			double u = 0, v = 0;
			for (int dy = 0; dy < 2; dy++)
				for (int dx = 0; dx < 2; dx++) {
					uint32_t c = ((const uint32_t *)((const uint8_t *)px + (size_t)(2 * y + dy) * stride))[2 * x + dx];
					double r = (c & 255) / 255.0, g = (c >> 8 & 255) / 255.0, b = (c >> 16 & 255) / 255.0;
					double yy = 0.2126 * r + 0.7152 * g + 0.0722 * b;
					u += (b - yy) / 1.8556; v += (r - yy) / 1.5748;
				}
			ref_u[i][(size_t)y * (W / 2) + x] = (uint8_t)lround(128 + 224 * u / 4);
			ref_v[i][(size_t)y * (W / 2) + x] = (uint8_t)lround(128 + 224 * v / 4);
		}
}

static double psnr(const uint8_t *a, int astride, const uint8_t *b, int w, int h)
{
	double se = 0;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) { double d = a[(size_t)y * astride + x] - b[(size_t)y * w + x]; se += d * d; }
	double mse = se / ((double)w * h);
	return mse < 1e-9 ? 99 : 10 * log10(255.0 * 255.0 / mse);
}

/* One decoded picture from OpenH264 (which may hand it back a call late: it is matched by its time stamp). */
static void check(const uint8_t *const pl[3], const SBufferInfo *info)
{
	if (info->UsrData.sSystemBuffer.iWidth != W || info->UsrData.sSystemBuffer.iHeight != H) {
		fprintf(stderr, "decoded size %dx%d\n", info->UsrData.sSystemBuffer.iWidth, info->UsrData.sSystemBuffer.iHeight);
		return;
	}
	unsigned long long pic = info->uiOutYuvTimeStamp;
	if (pic >= (unsigned long long)put_count) { fprintf(stderr, "decoded picture %llu not sent\n", pic); return; }
	int src = order[pic];
	int ys = info->UsrData.sSystemBuffer.iStride[0], cs = info->UsrData.sSystemBuffer.iStride[1];
	double py = psnr(pl[0], ys, ref_y[src], W, H);
	double pc = fmin(psnr(pl[1], cs, ref_u[src], W / 2, H / 2), psnr(pl[2], cs, ref_v[src], W / 2, H / 2));
	if (getenv("VERBOSE") || py < 40) printf("picture %llu (buffer %d): Y %.1f dB, chroma %.1f dB\n", pic, src, py, pc);
	if (py < psnr_y_min) psnr_y_min = py;
	if (pc < psnr_c_min) psnr_c_min = pc;
	decoded++;
}

static void got(void *ud, const uint8_t *data, size_t len, int idr, uint64_t t_us)
{
	(void)ud;
	double t0 = now_s();
	mp4_video(&mp, data, len, idr, t_us);
	fwrite(data, 1, len, annexb);
	idrs += idr;
	uint8_t *pl[3] = { 0 };
	SBufferInfo info;
	memset(&info, 0, sizeof info);
	info.uiInBsTimeStamp = (unsigned long long)put_count++;
	/* OpenH264 knows levels up to 5.2 only and refuses a level 6 stream (2880x1800 at 120 Hz) before decoding it: its copy
	   says 5.2 (the level only states the limits a decoder needs; the pictures are the same) */
	static uint8_t *copy;
	static size_t copy_cap;
	if (len > copy_cap) { copy = realloc(copy, len); copy_cap = len; }
	memcpy(copy, data, len);
	if (len > 7 && copy[4] == 0x67 && copy[7] > 52) copy[7] = 52;
	int e = (*dec)->DecodeFrameNoDelay(dec, copy, (int)len, pl, &info);
	if (e) { if (++errors <= 3) fprintf(stderr, "decode error 0x%x on picture %d\n", (unsigned)e, put_count - 1); return; }
	if (info.iBufferStatus == 1) check((const uint8_t *const *)pl, &info);
	in_test += now_s() - t0;
}

int main(int argc, char **argv)
{
	if (argc != 6) { fprintf(stderr, "usage: enc-test W H PICTURES FPS OUT.mp4\n"); return 2; }
	W = atoi(argv[1]); H = atoi(argv[2]);
	int n = atoi(argv[3]);
	double fps = atof(argv[4]);
	if (n > 4096) n = 4096;
	struct rv_buffer b[NBUF];
	char why[200];
	struct rv *v = rv_open(W, H, fps, NBUF, b, why, sizeof why);
	if (!v) { fprintf(stderr, "rv_open: %s\n", why); return 1; }
	printf("driver: %s\n", rv_driver(v));
	if (gl_start()) { fprintf(stderr, "no EGL\n"); return 1; }
	uint32_t *px = malloc((size_t)W * H * 4);
	for (int i = 0; i < NBUF; i++) {
		ref_y[i] = malloc((size_t)W * H); ref_u[i] = malloc((size_t)W * H / 4); ref_v[i] = malloc((size_t)W * H / 4);
		pattern(px, (unsigned)W * 4, i);
		expect(px, (unsigned)W * 4, i);
		if (gl_fill(&b[i], px)) { fprintf(stderr, "could not draw into buffer %d\n", i); return 1; }
		close(b[i].fd);
	}
	free(px);
	if (WelsCreateDecoder(&dec)) { fprintf(stderr, "no decoder\n"); return 1; }
	SDecodingParam dp;
	memset(&dp, 0, sizeof dp);
	dp.sVideoProperty.eVideoBsType = VIDEO_BITSTREAM_AVC;
	(*dec)->Initialize(dec, &dp);
	char path[4096];
	snprintf(path, sizeof path, "%s.h264", argv[5]);
	annexb = fopen(path, "wb");
	int fd = open(argv[5], O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || !annexb || mp4_begin(&mp, fd, W, H, 1)) { perror(argv[5]); return 1; }

	int queue[NBUF], head = 0, nfree = NBUF;             /* the free buffers, oldest first (so all of them take turns) */
	for (int i = 0; i < NBUF; i++) queue[i] = i;
	double t0 = now_s();
	uint64_t step = (uint64_t)(1e6 / fps);
	for (int i = 0; i < n; i++) {
		if (!nfree) { fprintf(stderr, "no free buffer at picture %d\n", i); return 1; }
		int idx = queue[head];
		head = (head + 1) % NBUF;
		nfree--;
		order[i] = idx;
		int r = rv_frame(v, idx, (uint64_t)i * step, got, NULL);
		if (r == -2) { fprintf(stderr, "rv_frame failed at picture %d\n", i); return 1; }
		if (r >= 0) { queue[(head + nfree) % NBUF] = r; nfree++; }
	}
	rv_finish(v, got, NULL);
	double t1 = now_s();
	rv_close(v);
	fclose(annexb);

	/* the sound: 1 s more than the pictures, a 440 Hz tone left and 660 Hz right, as FLAC frames */
	struct flac f;
	flac_init(&f);
	uint64_t end_us = (uint64_t)n * step;
	uint64_t frames = end_us * 48 / 1000;
	static int16_t pcm[FLAC_BLOCK * 2];
	static uint8_t fr[FLAC_MAX_FRAME];
	for (uint64_t at = 0; at < frames;) {
		uint32_t k = frames - at < FLAC_BLOCK ? (uint32_t)(frames - at) : FLAC_BLOCK;
		for (uint32_t j = 0; j < k; j++) {
			double t = (double)(at + j) / 48000;
			pcm[2 * j] = (int16_t)lround(8000 * sin(2 * M_PI * 440 * t));
			pcm[2 * j + 1] = (int16_t)lround(6000 * sin(2 * M_PI * 660 * t));
		}
		size_t len = flac_frame(&f, pcm, k, fr);
		mp4_audio(&mp, fr, len, k);
		at += k;
	}
	uint8_t si[34];
	flac_streaminfo(&f, si);
	uint64_t bytes = mp4_bytes(&mp);
	if (mp4_end(&mp, end_us, si)) { fprintf(stderr, "mp4_end failed\n"); return 1; }
	for (int k = 0; k < 4 && decoded < put_count; k++) {             /* what the decoder still holds */
		uint8_t *pl[3] = { 0 };
		SBufferInfo info;
		memset(&info, 0, sizeof info);
		(*dec)->FlushFrame(dec, pl, &info);
		if (info.iBufferStatus == 1) check((const uint8_t *const *)pl, &info);
	}
	(*dec)->Uninitialize(dec);
	WelsDestroyDecoder(dec);

	printf("%dx%d: %d pictures encoded in %.2f s (%.0f a second), %d IDR, %.1f MB\n", W, H, n, t1 - t0 - in_test, n / (t1 - t0 - in_test), idrs, bytes / 1e6);
	printf("decoded %d of %d, PSNR min: Y %.1f dB, chroma %.1f dB\n", decoded, n, psnr_y_min, psnr_c_min);
	int ok = decoded == n && put_count == n && psnr_y_min > 40 && psnr_c_min > 30;
	printf("%s\n", ok ? "PASS" : "FAIL");
	return ok ? 0 : 1;
}
