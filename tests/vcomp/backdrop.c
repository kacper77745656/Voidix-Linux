/* Exercise the real GPU path on a pbuffer and the capture target, without KMS.
   cc -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections -I/usr/include/libdrm \
      tests/vcomp/backdrop.c -lEGL -lGLESv2 -lgbm -lm -o backdrop && EGL_PLATFORM=surfaceless ./backdrop */
#include "../../desktop/vcomp/gpu.c"
#include <assert.h>

static void check(struct gpu *g)
{
	/* Alternating columns, red above blue, must become smooth without
	   bleeding outside the panel or flipping the picture vertically. */
	for (int x = 0; x < 128; x++) {
		gpu_fill(g, (struct rect){ x, 0, 1, 64 }, x & 1 ? 0xff0000 : 0, 1);
		gpu_fill(g, (struct rect){ x, 64, 1, 64 }, x & 1 ? 0x0000ff : 0, 1);
	}
	gpu_backdrop(g, (struct rect){ 16, 16, 96, 96 }, 13, 1, 1);
	unsigned char pix[128][128][4];
	glReadPixels(0, 0, 128, 128, GL_RGBA, GL_UNSIGNED_BYTE, pix);
	assert(glGetError() == GL_NO_ERROR);
	for (int y = 0; y < 128; y++) {
		int row = g->on_screen ? 127 - y : y;
		int channel = y < 64 ? 0 : 2;
		for (int x = 0; x < 128; x++) {
			int v = pix[row][x][channel];
			if (x < 16 || x >= 112 || y < 16 || y >= 112 || (x == 16 && y == 16))
				assert(v == (x & 1 ? 255 : 0));
			if (x >= 32 && x < 96 && ((y >= 30 && y < 45) || (y >= 82 && y < 96)))
				assert(v > 115 && v < 140 && !pix[row][x][2 - channel]);
		}
	}
}

int main(void)
{
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	assert(eglInitialize(d, NULL, NULL));
	EGLConfig cfg;
	EGLint n, attrs[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
		EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
	assert(eglChooseConfig(d, attrs, &cfg, 1, &n) && n);
	EGLint size[] = { EGL_WIDTH, 128, EGL_HEIGHT, 128, EGL_NONE };
	EGLSurface surf = eglCreatePbufferSurface(d, cfg, size);
	EGLint version[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(d, cfg, EGL_NO_CONTEXT, version);
	assert(eglMakeCurrent(d, surf, surf, ctx));
	struct gpu g = { .w = 128, .h = 128, .max_tex = 128, .fbo_ok = 1 };
	snprintf(g.version, sizeof g.version, "%s", glGetString(GL_VERSION));
	printf("%s, %s\n", glGetString(GL_RENDERER), g.version);
	assert(!load_program(&g.p_tex, gpu_vs_src, gpu_fs_tex_src));
	assert(!load_program(&g.p_rr, gpu_vs_src, gpu_fs_rrect_src));
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	gpu_target_screen(&g);
	check(&g);
	glGenFramebuffers(1, &g.fbo);
	unsigned target = gpu_picture_new(&g, 128, 128);
	assert(!gpu_target_picture(&g, target, (struct rect){0, 0, 128, 128}));
	check(&g);
	eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
	eglDestroySurface(d, surf);
	eglDestroyContext(d, ctx);
	eglTerminate(d);
	puts("backdrop passed on screen and capture targets");
}
