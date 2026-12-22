/* The GPU drawing path: EGL on GBM buffers, OpenGL ES 2.0 shaders, KMS to show the result. See gpu.h. */
#define _GNU_SOURCE
#include "look.h"
#include "gpu.h"
#include "gpu_shaders.h"
#include "wp_palette.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <gbm.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define EGLDPY(g) ((EGLDisplay)(g)->dpy)

static int has_word(const char *list, const char *word);
#ifndef EGL_BUFFER_AGE_EXT
#define EGL_BUFFER_AGE_EXT 0x313D
#endif

/* ---- log ------------------------------------------------------------- */

static FILE *logfile;

void gpu_log(const char *fmt, ...)
{
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	fprintf(stderr, "vcomp: %s\n", line);
	if (!logfile) logfile = fopen("/run/vcomp-gpu.log", "w");
	if (logfile) { fprintf(logfile, "%s\n", line); fflush(logfile); }
}

/* ---- framebuffers for GBM buffers ---------------------------------------- */

/* (img, tex: the buffer as a texture, for the external screen's copy; made once per buffer) */
struct fbinfo { int fd; uint32_t fb_id; int keep; void *dpy, *img; unsigned tex; int tried; };
static PFNEGLDESTROYIMAGEKHRPROC p_destroy_image;

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;
	do r = ioctl(fd, req, arg); while (r == -1 && (errno == EINTR || errno == EAGAIN));
	return r;
}

static void fb_destroy(struct gbm_bo *bo, void *data)
{
	struct fbinfo *f = data;
	(void)bo;
	if (f->tex) { GLuint t = f->tex; glDeleteTextures(1, &t); }          /* (the context is current while buffers are freed) */
	if (f->img && p_destroy_image) p_destroy_image((EGLDisplay)f->dpy, (EGLImageKHR)f->img);
	if (f->fb_id) {
		if (f->keep) {                       /* leave the picture on screen for the next program */
			struct drm_mode_closefb cf = { .fb_id = f->fb_id };
			if (xioctl(f->fd, DRM_IOCTL_MODE_CLOSEFB, &cf)) xioctl(f->fd, DRM_IOCTL_MODE_RMFB, &f->fb_id);
		} else {
			xioctl(f->fd, DRM_IOCTL_MODE_RMFB, &f->fb_id);
		}
	}
	free(f);
}

/* The DRM framebuffer for a buffer (made once, then remembered with the buffer). 0 if it cannot be made. */
static uint32_t bo_fb(struct gbm_bo *bo, int fd)
{
	struct fbinfo *f = gbm_bo_get_user_data(bo);
	if (f) return f->fb_id;
	struct drm_mode_fb_cmd2 c;
	memset(&c, 0, sizeof c);
	c.width = gbm_bo_get_width(bo);
	c.height = gbm_bo_get_height(bo);
	c.pixel_format = DRM_FORMAT_XRGB8888;
	uint64_t mod = gbm_bo_get_modifier(bo);
	int planes = gbm_bo_get_plane_count(bo);
	if (planes < 1 || planes > 4) planes = 1;
	for (int i = 0; i < planes; i++) {
		c.handles[i] = gbm_bo_get_handle_for_plane(bo, i).u32;
		c.pitches[i] = gbm_bo_get_stride_for_plane(bo, i);
		c.offsets[i] = gbm_bo_get_offset(bo, i);
		if (mod != DRM_FORMAT_MOD_INVALID) c.modifier[i] = mod;
	}
	if (mod != DRM_FORMAT_MOD_INVALID) c.flags = DRM_MODE_FB_MODIFIERS;
	if (xioctl(fd, DRM_IOCTL_MODE_ADDFB2, &c)) {
		gpu_log("gpu: adding a framebuffer failed (modifier 0x%llx, %d planes): %s", (unsigned long long)mod, planes, strerror(errno));
		return 0;
	}
	f = calloc(1, sizeof *f);
	f->fd = fd;
	f->fb_id = c.fb_id;
	gbm_bo_set_user_data(bo, f, fb_destroy);
	return f->fb_id;
}

/* ---- EGL ------------------------------------------------------------- */

static unsigned compile(unsigned type, const char *src)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char msg[1024] = "";
		glGetShaderInfoLog(s, sizeof msg - 1, NULL, msg);
		gpu_log("gpu: shader failed to compile: %s", msg);
		glDeleteShader(s);
		return 0;
	}
	return s;
}

static unsigned program(const char *vs, const char *fs)
{
	GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
	if (!v || !f) return 0;
	GLuint p = glCreateProgram();
	glAttachShader(p, v);
	glAttachShader(p, f);
	glBindAttribLocation(p, 0, "a_pos");
	glBindAttribLocation(p, 1, "a_uv");
	glLinkProgram(p);
	GLint ok = 0;
	glGetProgramiv(p, GL_LINK_STATUS, &ok);
	glDeleteShader(v);
	glDeleteShader(f);
	if (!ok) {
		char msg[1024] = "";
		glGetProgramInfoLog(p, sizeof msg - 1, NULL, msg);
		gpu_log("gpu: shader program failed to link: %s", msg);
		glDeleteProgram(p);
		return 0;
	}
	return p;
}

/* Make a program and find where its settings are. 0 on success. */
static int load_program(struct gprog *p, const char *vs, const char *fs)
{
	memset(p, 0, sizeof *p);
	p->id = program(vs, fs);
	if (!p->id) return -1;
	p->res = glGetUniformLocation(p->id, "u_res");
	p->org = glGetUniformLocation(p->id, "u_org");
	p->flip = glGetUniformLocation(p->id, "u_flip");
	p->tex = glGetUniformLocation(p->id, "u_tex");
	p->mode = glGetUniformLocation(p->id, "u_mode");
	p->alpha = glGetUniformLocation(p->id, "u_alpha");
	p->swap = glGetUniformLocation(p->id, "u_swap");
	p->box = glGetUniformLocation(p->id, "u_box");
	p->rad = glGetUniformLocation(p->id, "u_rad");
	p->color = glGetUniformLocation(p->id, "u_color");
	p->seg = glGetUniformLocation(p->id, "u_seg");
	p->h = glGetUniformLocation(p->id, "u_h");
	p->clip = glGetUniformLocation(p->id, "u_clip");
	return 0;
}

static void destroy_surface(struct gpu *g)
{
	if (g->surf) {
		eglMakeCurrent(EGLDPY(g), EGL_NO_SURFACE, EGL_NO_SURFACE, g->ctx ? (EGLContext)g->ctx : EGL_NO_CONTEXT);
		eglDestroySurface(EGLDPY(g), (EGLSurface)g->surf);
		g->surf = NULL;
	}
	if (g->gs) { gbm_surface_destroy(g->gs); g->gs = NULL; }
	g->shown = g->queued = NULL;
}

/* Make the buffers and the EGL surface on them, draw one black frame and check that the display can show it. */
static int try_surface(struct gpu *g, struct kms *k, EGLConfig cfg, int linear, const uint64_t *mods, int nmods, char *err, size_t errn)
{
	uint32_t flags = GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | (linear ? GBM_BO_USE_LINEAR : 0);
	const char *what = nmods ? "the screen's own" : linear ? "linear" : "default";
	if (nmods) g->gs = gbm_surface_create_with_modifiers2(g->gbm, g->w, g->h, GBM_FORMAT_XRGB8888, mods, (unsigned)nmods, flags);
	else g->gs = gbm_surface_create(g->gbm, g->w, g->h, GBM_FORMAT_XRGB8888, flags);
	if (!g->gs) { snprintf(err, errn, "gbm_surface_create failed (%s layout)", what); return -1; }
	g->surf = eglCreateWindowSurface(EGLDPY(g), cfg, (EGLNativeWindowType)g->gs, NULL);
	if (g->surf == EGL_NO_SURFACE) {
		g->surf = NULL;
		snprintf(err, errn, "eglCreateWindowSurface failed (0x%x)", eglGetError());
		destroy_surface(g);
		return -1;
	}
	if (!eglMakeCurrent(EGLDPY(g), (EGLSurface)g->surf, (EGLSurface)g->surf, (EGLContext)g->ctx)) {
		snprintf(err, errn, "eglMakeCurrent failed (0x%x)", eglGetError());
		destroy_surface(g);
		return -1;
	}
	eglSwapInterval(EGLDPY(g), 0);
	glViewport(0, 0, g->w, g->h);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	if (!eglSwapBuffers(EGLDPY(g), (EGLSurface)g->surf)) {
		snprintf(err, errn, "eglSwapBuffers failed (0x%x)", eglGetError());
		destroy_surface(g);
		return -1;
	}
	struct gbm_bo *bo = gbm_surface_lock_front_buffer(g->gs);
	if (!bo) { snprintf(err, errn, "no front buffer after the first swap"); destroy_surface(g); return -1; }
	uint32_t fb = bo_fb(bo, k->fd);
	uint64_t mod = gbm_bo_get_modifier(bo);
	gpu_log("gpu: first buffer: %s layout, modifier 0x%llx, %d plane(s), stride %u, framebuffer %s", what,
		(unsigned long long)mod, gbm_bo_get_plane_count(bo), gbm_bo_get_stride(bo), fb ? "ok" : "REFUSED");
	gbm_surface_release_buffer(g->gs, bo);
	if (!fb) { snprintf(err, errn, "the display refused the first buffer (%s layout)", what); destroy_surface(g); return -1; }
	return 0;
}

int gpu_open(struct gpu *g, struct kms *k, char *err, size_t errn)
{
	memset(g, 0, sizeof *g);
	g->w = k->width;
	g->h = k->height;
	if (logfile) { fclose(logfile); logfile = NULL; }
	logfile = fopen("/run/vcomp-gpu.log", "w");
	err[0] = 0;
	gpu_log("gpu: starting on %s (%s), %dx%d", k->path, k->driver, g->w, g->h);

	g->gbm = gbm_create_device(k->fd);
	if (!g->gbm) { snprintf(err, errn, "gbm_create_device failed"); goto fail; }
	gpu_log("gpu: gbm backend %s", gbm_device_get_backend_name(g->gbm));

	const char *cext = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
	gpu_log("gpu: EGL client extensions: %s", cext ? cext : "(none; the library does not list any)");
	EGLDisplay dpy = EGL_NO_DISPLAY;
	PFNEGLGETPLATFORMDISPLAYEXTPROC getpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	if (getpd) dpy = getpd(EGL_PLATFORM_GBM_KHR, g->gbm, NULL);
	if (dpy == EGL_NO_DISPLAY) dpy = eglGetDisplay((EGLNativeDisplayType)g->gbm);
	if (dpy == EGL_NO_DISPLAY) { snprintf(err, errn, "no EGL display on the GBM device (0x%x)", eglGetError()); goto fail; }
	g->dpy = dpy;
	EGLint maj = 0, min = 0;
	if (!eglInitialize(dpy, &maj, &min)) { snprintf(err, errn, "eglInitialize failed (0x%x)", eglGetError()); g->dpy = NULL; goto fail; }
	snprintf(g->egl_version, sizeof g->egl_version, "EGL %d.%d", maj, min);
	snprintf(g->vendor, sizeof g->vendor, "%s", eglQueryString(dpy, EGL_VENDOR) ? eglQueryString(dpy, EGL_VENDOR) : "?");
	g->have_age = has_word(eglQueryString(dpy, EGL_EXTENSIONS), "EGL_EXT_buffer_age") && access("/etc/voidix/vcomp-full-redraw", F_OK) != 0;
	gpu_log("gpu: %s", g->have_age ? "only the changed part of the screen is drawn (buffer age)" : "the whole screen is drawn every frame");
	gpu_log("gpu: %s, vendor %s", g->egl_version, g->vendor);
	if (!eglBindAPI(EGL_OPENGL_ES_API)) { snprintf(err, errn, "OpenGL ES is not available through EGL"); goto fail; }

	EGLint count = 0;
	eglGetConfigs(dpy, NULL, 0, &count);
	EGLConfig *cfgs = calloc(count > 0 ? count : 1, sizeof *cfgs);
	eglGetConfigs(dpy, cfgs, count, &count);
	EGLConfig cfg = NULL;
	for (int i = 0; i < count && !cfg; i++) {
		EGLint id = 0, rt = 0, st = 0, r = 0, gg = 0, b = 0, a = 0;
		eglGetConfigAttrib(dpy, cfgs[i], EGL_NATIVE_VISUAL_ID, &id);
		eglGetConfigAttrib(dpy, cfgs[i], EGL_RENDERABLE_TYPE, &rt);
		eglGetConfigAttrib(dpy, cfgs[i], EGL_SURFACE_TYPE, &st);
		eglGetConfigAttrib(dpy, cfgs[i], EGL_RED_SIZE, &r);
		eglGetConfigAttrib(dpy, cfgs[i], EGL_GREEN_SIZE, &gg);
		eglGetConfigAttrib(dpy, cfgs[i], EGL_BLUE_SIZE, &b);
		eglGetConfigAttrib(dpy, cfgs[i], EGL_ALPHA_SIZE, &a);
		if ((uint32_t)id == GBM_FORMAT_XRGB8888 && (rt & EGL_OPENGL_ES2_BIT) && (st & EGL_WINDOW_BIT) && r == 8 && gg == 8 && b == 8) cfg = cfgs[i];
	}
	free(cfgs);
	if (!cfg) { snprintf(err, errn, "no EGL configuration for XRGB8888 with OpenGL ES 2 (%d configurations exist)", count); goto fail; }
	g->cfg = cfg;

	static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	g->ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	if (g->ctx == EGL_NO_CONTEXT) { g->ctx = NULL; snprintf(err, errn, "eglCreateContext failed (0x%x)", eglGetError()); goto fail; }

	/* The screen's own (tiled) layouts first: the layouts the
	   screen's main plane takes for XRGB8888 (its IN_FORMATS), without the linear one; Mesa picks the best it can draw into.
	   If anything about it fails (no list, no surface, the display refuses the first buffer) it goes on as before: the
	   default layout, then the linear one. The file /etc/voidix/vcomp-linear-screen turns it off (the way back if the
	   picture looks wrong: from the rescue terminal, touch the file and restart the desktop). */
	char e0[160] = "", e1[160] = "", e2[160] = "";
	uint64_t all[64], mods[32];
	int nm = 0, done = 0;
	if (access("/etc/voidix/vcomp-linear-screen", F_OK) == 0) gpu_log("gpu: /etc/voidix/vcomp-linear-screen exists: the screen's own layouts are not tried");
	else {
		int na = kms_plane_modifiers(k, GBM_FORMAT_XRGB8888, all, 64);
		char list[600] = "";
		size_t o = 0;
		for (int i = 0; i < na && o < sizeof list - 24; i++) {
			o += (size_t)snprintf(list + o, sizeof list - o, " 0x%llx", (unsigned long long)all[i]);
			if (all[i] != DRM_FORMAT_MOD_LINEAR && all[i] != DRM_FORMAT_MOD_INVALID && nm < 32) mods[nm++] = all[i];
		}
		gpu_log("gpu: the screen's main plane takes %d layouts for XRGB8888:%s", na, na > 0 ? list : " (not known)");
	}
	if (nm) {
		if (!try_surface(g, k, cfg, 0, mods, nm, e0, sizeof e0)) { done = 1; g->tiled = 1; }
		else gpu_log("gpu: %s; trying the default layout", e0);
	}
	if (!done && try_surface(g, k, cfg, 0, NULL, 0, e1, sizeof e1)) {
		gpu_log("gpu: %s; trying the linear layout", e1);
		if (try_surface(g, k, cfg, 1, NULL, 0, e2, sizeof e2)) { snprintf(err, errn, "%s; %s", e1, e2); goto fail; }
		g->linear = 1;
	}

	const char *s;
	snprintf(g->renderer, sizeof g->renderer, "%s", (s = (const char *)glGetString(GL_RENDERER)) ? s : "?");
	snprintf(g->version, sizeof g->version, "%s", (s = (const char *)glGetString(GL_VERSION)) ? s : "?");
	gpu_log("gpu: renderer %s", g->renderer);
	gpu_log("gpu: version %s", g->version);

	if (load_program(&g->p_tex, gpu_vs_src, gpu_fs_tex_src) || load_program(&g->p_rr, gpu_vs_src, gpu_fs_rrect_src) ||
	    load_program(&g->p_line, gpu_vs_src, gpu_fs_line_src) || load_program(&g->p_shadow, gpu_vs_src, gpu_fs_shadow_src) ||
	    load_program(&g->p_rim, gpu_vs_src, gpu_fs_rim_src) || load_program(&g->p_text, gpu_vs_src, gpu_fs_text_src)) {
		snprintf(err, errn, "the shaders did not compile (see /run/vcomp-gpu.log)");
		goto fail;
	}
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_SCISSOR_TEST);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	GLint mt = 0;
	glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
	g->max_tex = mt > 0 ? mt : 2048;
	gpu_target_screen(g);
	/* Off-screen drawing (a window fading as one picture, snapshots): one framebuffer object, checked now with a small picture. */
	glGenFramebuffers(1, &g->fbo);
	{
		GLuint probe = 0;
		glGenTextures(1, &probe);
		glBindTexture(GL_TEXTURE_2D, probe);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
		glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, probe, 0);
		GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
		g->fbo_ok = st == GL_FRAMEBUFFER_COMPLETE;
		gpu_log("gpu: off-screen drawing %s (framebuffer status 0x%x), largest picture %d", g->fbo_ok ? "works" : "does NOT work", st, g->max_tex);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glDeleteTextures(1, &probe);
	}
	if (gpu_atlas_open(g)) { snprintf(err, errn, "the letter atlas could not be made"); goto fail; }
	GLenum ge = glGetError();
	if (ge) gpu_log("gpu: OpenGL error 0x%x while setting up", ge);
	gpu_log("gpu: ready");
	return 0;
fail:
	gpu_log("gpu: FAILED: %s", err);
	gpu_close(g, k, 0);
	return -1;
}

void gpu_close(struct gpu *g, struct kms *k, int keep_image)
{
	(void)k;
	gpu_ext_close(g);
	if (g->dpy) {
		if (g->surf) eglMakeCurrent(EGLDPY(g), (EGLSurface)g->surf, (EGLSurface)g->surf, (EGLContext)g->ctx);
		if (g->surf && g->ctx) {
			gpu_atlas_close(g);
			struct gprog *ps[] = { &g->p_tex, &g->p_rr, &g->p_line, &g->p_text, &g->p_wallpaper, &g->p_shadow, &g->p_rim };
			for (size_t i = 0; i < sizeof ps / sizeof ps[0]; i++) if (ps[i]->id) { glDeleteProgram(ps[i]->id); ps[i]->id = 0; }
			if (g->scratch) { GLuint t = g->scratch; glDeleteTextures(1, &t); g->scratch = 0; }
			if (g->fbo) { GLuint f = g->fbo; glDeleteFramebuffers(1, &f); g->fbo = 0; }
		}
	}
	if (g->gs) {
		struct gbm_bo *bos[2] = { g->queued, g->shown };
		for (int i = 0; i < 2; i++) {
			if (!bos[i]) continue;
			struct fbinfo *f = gbm_bo_get_user_data(bos[i]);
			if (f && keep_image && bos[i] == g->shown) f->keep = 1;
			gbm_surface_release_buffer(g->gs, bos[i]);
		}
		g->shown = g->queued = NULL;
	}
	if (g->dpy) destroy_surface(g);
	if (g->dpy && g->ctx) { eglDestroyContext(EGLDPY(g), (EGLContext)g->ctx); g->ctx = NULL; }
	if (g->dpy) { eglMakeCurrent(EGLDPY(g), EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglTerminate(EGLDPY(g)); g->dpy = NULL; }
	if (g->gbm) { gbm_device_destroy(g->gbm); g->gbm = NULL; }
}

/* ---- pictures and drawing ---------------------------------------------- */

static unsigned new_texture(int w, int h, const uint32_t *pix)
{
	GLuint t = 0;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix);
	return t;
}

unsigned gpu_texture_new(int w, int h, const uint32_t *pix)
{
	return new_texture(w, h, pix);
}

unsigned gpu_texture_new_smooth(int w, int h, const uint32_t *pix)
{
	unsigned t = new_texture(w, h, pix);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	return t;
}

/* GL ES 3 has a two-byte normalized format. Older GPUs keep the existing RGBA texture. */
#ifndef GL_RG8
#define GL_RG8 0x822B
#define GL_RG 0x8227
#endif

struct gpu_wallpaper gpu_wallpaper_new(struct gpu *g, int w, int h, const uint32_t *pix, int indexed)
{
	struct gpu_wallpaper wp = { 0 };
	glActiveTexture(GL_TEXTURE0);
	if (indexed && !strncmp(g->version, "OpenGL ES ", 10) && g->version[10] >= '3' &&
	    (g->p_wallpaper.id || !load_program(&g->p_wallpaper, gpu_vs_src, gpu_fs_wallpaper_src))) {
		g->wallpaper_sampler = glGetUniformLocation(g->p_wallpaper.id, "u_palette");
		uint32_t palette[WP_PALETTE_LIMIT] = { 0 };
		size_t count = (size_t)w * h;
		uint8_t *index = malloc(count * 2);
		unsigned colors = index ? wp_palette(pix, count, index, palette) : 0;
		if (colors) {
			wp.rows = (colors + WP_PALETTE_WIDTH - 1) / WP_PALETTE_WIDTH;
			(void)glGetError();
			wp.palette = gpu_texture_new(WP_PALETTE_WIDTH, wp.rows, palette);
			glGenTextures(1, &wp.texture);
			glBindTexture(GL_TEXTURE_2D, wp.texture);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, w, h, 0, GL_RG, GL_UNSIGNED_BYTE, index);
			if (glGetError() != GL_NO_ERROR || !wp.texture || !wp.palette) gpu_wallpaper_free(&wp);
			else gpu_log("gpu: wallpaper uses %zu bytes of texels (%u exact colours)",
			             count * 2 + (size_t)WP_PALETTE_WIDTH * wp.rows * 4, colors);
		}
		free(index);
	}
	if (!wp.texture) {
		(void)glGetError();
		wp.texture = gpu_texture_new_smooth(w, h, pix);
		if (glGetError() != GL_NO_ERROR) gpu_wallpaper_free(&wp);
	}
	return wp;
}

void gpu_wallpaper_free(struct gpu_wallpaper *wp)
{
	gpu_texture_free(wp->texture);
	gpu_texture_free(wp->palette);
	*wp = (struct gpu_wallpaper){ 0 };
}

void gpu_texture_update(unsigned tex, int w, int h, const uint32_t *pix)
{
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix);
}

void gpu_texture_update_rows(unsigned tex, int w, int y0, int rows, const uint32_t *pix)
{
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, w, rows, GL_RGBA, GL_UNSIGNED_BYTE, pix);
}

#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif
/* Rows further apart than the box is wide are read in place when the GPU can be told how far apart they are (OpenGL ES 3, or
   ES 2 with GL_EXT_unpack_subimage; the laptop has ES 3.2); otherwise they go through a small buffer, CHUNK_PX pixels at a
   time. -1: not looked at yet. */
static int unpack_rows = -1;

void gpu_texture_update_rect(unsigned tex, int x, int y, int w, int h, const void *pix, int stride)
{
	if (w < 1 || h < 1) return;
	glBindTexture(GL_TEXTURE_2D, tex);
	if (stride == w * 4 || h == 1) { glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pix); return; }
	if (unpack_rows < 0) {
		const char *v = (const char *)glGetString(GL_VERSION), *e = (const char *)glGetString(GL_EXTENSIONS);
		unpack_rows = (v && !strncmp(v, "OpenGL ES ", 10) && v[10] >= '3' && v[10] <= '9') || has_word(e, "GL_EXT_unpack_subimage");
		gpu_log("gpu: boxes of pictures sent %s", unpack_rows ? "in place" : "through a buffer (no GL_UNPACK_ROW_LENGTH)");
	}
	if (unpack_rows && stride % 4 == 0) {
		glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / 4);
		glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pix);
		glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
		return;
	}
	enum { CHUNK_PX = 32768 };                       /* (128 KB) */
	int rows = CHUNK_PX / w > 0 ? CHUNK_PX / w : 1;
	if (rows > h) rows = h;
	uint32_t *tmp = malloc((size_t)w * 4 * (size_t)rows);
	const uint8_t *src = pix;
	for (int r = 0; r < h;) {
		int m = tmp ? (h - r < rows ? h - r : rows) : 1;
		if (tmp) {
			for (int k = 0; k < m; k++) memcpy(tmp + (size_t)k * w, src + (size_t)(r + k) * stride, (size_t)w * 4);
			glTexSubImage2D(GL_TEXTURE_2D, 0, x, y + r, w, m, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
		} else glTexSubImage2D(GL_TEXTURE_2D, 0, x, y + r, w, 1, GL_RGBA, GL_UNSIGNED_BYTE, src + (size_t)r * stride);   /* (no memory: a row at a time) */
		r += m;
	}
	free(tmp);
}

void gpu_texture_free(unsigned tex)
{
	GLuint t = tex;
	if (t) glDeleteTextures(1, &t);
}

/* ---- where drawing goes ---- */

void gpu_target_screen(struct gpu *g)
{
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, g->w, g->h);
	if (g->clip_on) {                                /* GL counts rows from the bottom */
		glEnable(GL_SCISSOR_TEST);
		glScissor(g->clip_x, g->h - (g->clip_y + g->clip_h), g->clip_w, g->clip_h);
	} else glDisable(GL_SCISSOR_TEST);
	g->tw = (float)g->w; g->th = (float)g->h;
	g->ox = g->oy = 0;
	g->flip = 1;
	g->on_screen = 1;
}

unsigned gpu_picture_new(struct gpu *g, int w, int h)
{
	if (!g->fbo_ok || w < 1 || h < 1 || w > g->max_tex || h > g->max_tex) return 0;
	return new_texture(w, h, NULL);
}

int gpu_target_picture(struct gpu *g, unsigned tex, struct rect area)
{
	if (!g->fbo_ok || !tex || area.w < 1 || area.h < 1) return -1;
	glBindFramebuffer(GL_FRAMEBUFFER, g->fbo);
	glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
	glViewport(0, 0, area.w, area.h);
	g->tw = (float)area.w; g->th = (float)area.h;
	g->ox = (float)area.x; g->oy = (float)area.y;
	g->flip = -1;
	g->on_screen = 0;
	glEnable(GL_SCISSOR_TEST);
	glScissor(0, 0, area.w, area.h);
	glClearColor(0, 0, 0, 0);
	glClear(GL_COLOR_BUFFER_BIT);
	glDisable(GL_SCISSOR_TEST);
	return 0;
}

int gpu_read_picture(struct gpu *g, int w, int h, uint32_t *out)
{
	if (g->on_screen || w < 1 || h < 1 || !out) return -1;
	while (glGetError() != GL_NO_ERROR) {}                 /* an old error is not this call's */
	glPixelStorei(GL_PACK_ALIGNMENT, 4);
	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, out);   /* the picture is drawn upside down for the GPU, so row 0 is the top */
	if (glGetError() != GL_NO_ERROR) return -1;
	size_t n = (size_t)w * (size_t)h;
	for (size_t i = 0; i < n; i++) {                       /* the bytes R, G, B, A (the word 0xAABBGGRR) become B, G, R, X */
		uint32_t p = out[i];
		out[i] = 0xff000000u | ((p >> 16) & 0xffu) | (p & 0xff00u) | ((p & 0xffu) << 16);
	}
	return 0;
}

unsigned gpu_scratch(struct gpu *g, int w, int h)
{
	if (!g->fbo_ok || w < 1 || h < 1 || w > g->max_tex || h > g->max_tex) return 0;
	if (g->scratch && w <= g->scratch_w && h <= g->scratch_h) return g->scratch;
	/* As big as the largest window faded since it was made (review 2026-12-06: it was made at least the screen's size and
	   kept for good, 20.7 MB of the RAM the GPU uses from the first fade on); gpu_scratch_free gives it back afterwards. */
	int nw = w > g->scratch_w ? w : g->scratch_w, nh = h > g->scratch_h ? h : g->scratch_h;
	if (nw > g->max_tex) nw = g->max_tex;
	if (nh > g->max_tex) nh = g->max_tex;
	if (g->scratch) gpu_texture_free(g->scratch);
	g->scratch = new_texture(nw, nh, NULL);
	g->scratch_w = nw; g->scratch_h = nh;
	return g->scratch;
}

void gpu_texture_smooth(unsigned tex)
{
	if (!tex) return;
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

void gpu_scratch_free(struct gpu *g)
{
	if (g->scratch) gpu_texture_free(g->scratch);
	g->scratch = 0;
	g->scratch_w = g->scratch_h = 0;
}

void gpu_begin(struct gpu *g)
{
	gpu_target_screen(g);
}

int gpu_buffer_age(struct gpu *g)
{
	if (!g->have_age) return 0;
	EGLint age = 0;
	if (!eglQuerySurface(EGLDPY(g), (EGLSurface)g->surf, EGL_BUFFER_AGE_EXT, &age)) return 0;
	return age > 0 ? age : 0;
}

void gpu_set_clip(struct gpu *g, int x, int y, int w, int h)
{
	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > g->w) w = g->w - x;
	if (y + h > g->h) h = g->h - y;
	g->clip_on = w > 0 && h > 0 && !(x == 0 && y == 0 && w == g->w && h == g->h);
	g->clip_x = x; g->clip_y = y; g->clip_w = w; g->clip_h = h;
}

struct rect gpu_draw_area(const struct gpu *g)
{
	if (!g->on_screen) return (struct rect){ (int)g->ox, (int)g->oy, (int)g->tw, (int)g->th };
	if (g->clip_on) return (struct rect){ g->clip_x, g->clip_y, g->clip_w, g->clip_h };
	return (struct rect){ 0, 0, g->w, g->h };
}

/* ---- drawing calls ---- */

/* Four corners of a rectangle as a strip of two triangles: x, y, u, v. */
static void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, float v[16])
{
	const float q[16] = { x0, y0, u0, v0,   x1, y0, u1, v0,   x0, y1, u0, v1,   x1, y1, u1, v1 };
	memcpy(v, q, sizeof q);
}

static void draw_quad(const float v[16])
{
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void gpu_use(struct gpu *g, const struct gprog *p)
{
	glUseProgram(p->id);
	glUniform2f(p->res, g->tw, g->th);
	glUniform2f(p->org, g->ox, g->oy);
	glUniform1f(p->flip, g->flip);
}

void gpu_draw_tex(struct gpu *g, const struct gpu_tex_draw *d)
{
	if (!d->tex || d->dst.w <= 0 || d->dst.h <= 0) return;
	const struct gprog *p = &g->p_tex;
	float v[16];
	quad((float)d->dst.x, (float)d->dst.y, (float)(d->dst.x + d->dst.w), (float)(d->dst.y + d->dst.h), d->u0, d->v0, d->u1, d->v1, v);
	gpu_use(g, p);
	glUniform1f(p->mode, (float)d->mode);
	glUniform1f(p->alpha, d->alpha);
	glUniform1f(p->swap, d->rgba ? 1.0f : 0.0f);
	glUniform4f(p->box, (float)d->mask.x, (float)d->mask.y, (float)d->mask.w, (float)d->mask.h);
	glUniform4f(p->rad, (float)d->rad_tl, (float)d->rad_tr, (float)d->rad_br, (float)d->rad_bl);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, d->tex);
	glUniform1i(p->tex, 0);
	if (d->smooth) {                 /* windows' pictures are sampled nearest (gpu_upload, dmabuf): smooth for this one draw */
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	}
	draw_quad(v);
	if (d->smooth) {
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	}
}

/* The shell is composited last. Average only the pixels behind this panel,
   before painting its tint and text. Trilinear sampling between coarse mip
   levels softens edges without reading the screen back to the CPU. */
void gpu_backdrop(struct gpu *g, struct rect panel, int radius, int scale, float alpha)
{
	struct rect r = rect_intersect(panel, gpu_draw_area(g));
	if (rect_empty(r) || r.w > g->max_tex || r.h > g->max_tex) return;
	/* ES 2 lacks minimum LOD. Keep the dark surface on older drivers. */
	if (strncmp(g->version, "OpenGL ES ", 10) || g->version[10] < '3') {
		gpu_rrect(g, panel, LOOK_PANEL, alpha, radius, radius, radius, radius);
		return;
	}
	GLuint t = 0;
	glActiveTexture(GL_TEXTURE0);
	glGenTextures(1, &t);
	if (!t) return;
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
	/* GL_TEXTURE_MIN_LOD is absent from the ES 2 headers used for the rest of vcomp. */
	glTexParameterf(GL_TEXTURE_2D, 0x813a, scale > 1 ? 4.5f : 3.5f);
	int y = g->on_screen ? g->h - r.y - r.h : r.y;
	glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, r.x, y, r.w, r.h, 0);
	glGenerateMipmap(GL_TEXTURE_2D);
	struct gpu_tex_draw d = {
		.tex = t, .dst = r, .u1 = 1, .v0 = g->on_screen, .v1 = !g->on_screen,
		.rgba = 1, .mode = GPU_OPAQUE, .alpha = alpha, .mask = panel,
		.rad_tl = radius, .rad_tr = radius, .rad_br = radius, .rad_bl = radius,
	};
	gpu_draw_tex(g, &d);
	glDeleteTextures(1, &t);
}

void gpu_draw_texture(struct gpu *g, unsigned tex, struct rect dst, int mode, float alpha)
{
	struct gpu_tex_draw d = { .tex = tex, .dst = dst, .u0 = 0, .v0 = 0, .u1 = 1, .v1 = 1, .mode = mode, .alpha = alpha };
	gpu_draw_tex(g, &d);
}

void gpu_wallpaper_draw(struct gpu *g, const struct gpu_wallpaper *wp, struct rect dst)
{
	if (!wp->palette) {
		gpu_draw_texture(g, wp->texture, dst, GPU_OPAQUE, 1.0f);
		return;
	}
	const struct gprog *p = &g->p_wallpaper;
	float v[16];
	quad(dst.x, dst.y, dst.x + dst.w, dst.y + dst.h, 0, 0, 1, 1, v);
	gpu_use(g, p);
	glUniform1f(p->h, (float)wp->rows);
	glActiveTexture(GL_TEXTURE1);
	glBindTexture(GL_TEXTURE_2D, wp->palette);
	glUniform1i(g->wallpaper_sampler, 1);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, wp->texture);
	glUniform1i(p->tex, 0);
	draw_quad(v);
}

static void set_color(const struct gprog *p, uint32_t rgb, float alpha)
{
	glUniform4f(p->color, ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, alpha);
}

void gpu_rrect(struct gpu *g, struct rect r, uint32_t rgb, float alpha, int tl, int tr, int br, int bl)
{
	if (r.w <= 0 || r.h <= 0) return;
	const struct gprog *p = &g->p_rr;
	float v[16];
	quad((float)r.x, (float)r.y, (float)(r.x + r.w), (float)(r.y + r.h), 0, 0, 1, 1, v);
	gpu_use(g, p);
	glUniform4f(p->box, (float)r.x, (float)r.y, (float)r.w, (float)r.h);
	glUniform4f(p->rad, (float)tl, (float)tr, (float)br, (float)bl);
	set_color(p, rgb, alpha);
	draw_quad(v);
}

/* The part of `out` outside `in` as four strips: a window's shadow painted under the whole window too took 2.2 ms of a
   full-screen frame of two windows, and 0.2 ms so (measured 2026-12-22). */
static void around(struct gpu *g, const struct gprog *p, struct rect box, struct rect out, struct rect in, int radius, float h, uint32_t rgb, float alpha)
{
	struct rect s[4] = { { out.x, out.y, out.w, in.y - out.y }, { out.x, in.y + in.h, out.w, out.y + out.h - in.y - in.h },
	                     { out.x, in.y, in.x - out.x, in.h }, { in.x + in.w, in.y, out.x + out.w - in.x - in.w, in.h } };
	gpu_use(g, p);
	glUniform4f(p->box, (float)box.x, (float)box.y, (float)box.w, (float)box.h);
	glUniform4f(p->rad, (float)radius, (float)radius, (float)radius, (float)radius);
	glUniform1f(p->h, h);
	set_color(p, rgb, alpha);
	for (int i = 0; i < 4; i++) {
		if (rect_empty(rect_intersect(s[i], gpu_draw_area(g)))) continue;
		float v[16];
		quad((float)s[i].x, (float)s[i].y, (float)(s[i].x + s[i].w), (float)(s[i].y + s[i].h), 0, 0, 1, 1, v);
		draw_quad(v);
	}
}

/* The largest box inside w that its round corners do not cut. */
static struct rect inside_corners(struct rect w, int radius, int more)
{
	int c = radius * 3 / 10 + 1 + more;
	if (2 * c >= w.w || 2 * c >= w.h) return (struct rect){ w.x + w.w / 2, w.y + w.h / 2, 0, 0 };
	return (struct rect){ w.x + c, w.y + c, w.w - 2 * c, w.h - 2 * c };
}

void gpu_shadow(struct gpu *g, struct rect w, int drop, int radius, int reach, float alpha)
{
	if (rect_empty(w) || alpha <= 0) return;
	struct rect box = { w.x, w.y + drop, w.w, w.h };
	struct rect out = { box.x - reach, w.y - reach, w.w + 2 * reach, w.h + drop + 2 * reach };
	around(g, &g->p_shadow, box, out, inside_corners(w, radius, 0), radius, (float)reach, 0, alpha);
}

void gpu_rim(struct gpu *g, struct rect w, int radius, float alpha)
{
	if (!rect_empty(w)) around(g, &g->p_rim, w, w, inside_corners(w, radius, 1), radius, 1, 0xffffff, alpha);
}

void gpu_fill(struct gpu *g, struct rect r, uint32_t rgb, float alpha)
{
	gpu_rrect(g, r, rgb, alpha, 0, 0, 0, 0);
}

void gpu_line(struct gpu *g, float x0, float y0, float x1, float y1, float thick, uint32_t rgb, float alpha)
{
	const struct gprog *p = &g->p_line;
	float h = thick / 2 + 0.5f;
	float ax = (x0 < x1 ? x0 : x1) - h - 1, bx = (x0 > x1 ? x0 : x1) + h + 1;
	float ay = (y0 < y1 ? y0 : y1) - h - 1, by = (y0 > y1 ? y0 : y1) + h + 1;
	float v[16];
	quad(ax, ay, bx, by, 0, 0, 1, 1, v);
	gpu_use(g, p);
	glUniform4f(p->seg, x0, y0, x1, y1);
	glUniform1f(p->h, h);
	set_color(p, rgb, alpha);
	draw_quad(v);
}

/* ---- showing a frame --------------------------------------------------- */

int gpu_present(struct gpu *g, struct kms *k)
{
	if (k->flip_pending) return 1;
	if (!eglSwapBuffers(EGLDPY(g), (EGLSurface)g->surf)) {
		gpu_log("gpu: eglSwapBuffers failed (0x%x)", eglGetError());
		return -1;
	}
	struct gbm_bo *bo = gbm_surface_lock_front_buffer(g->gs);
	if (!bo) { gpu_log("gpu: no front buffer after a swap"); return -1; }
	uint32_t fb = bo_fb(bo, k->fd);
	int r = fb ? kms_present_fb(k, fb) : -1;
	if (r != 0) { gbm_surface_release_buffer(g->gs, bo); return r < 0 ? -1 : 1; }
	if (!k->flip_pending) {                   /* the video mode was set with this buffer: it is on screen now */
		if (g->queued) { gbm_surface_release_buffer(g->gs, g->queued); g->queued = NULL; }
		if (g->shown) gbm_surface_release_buffer(g->gs, g->shown);
		g->shown = bo;
	} else {
		if (g->queued) gbm_surface_release_buffer(g->gs, g->queued);   /* cannot happen: one flip at a time */
		g->queued = bo;
	}
	g->frames++;
	return 0;
}

void gpu_flip_landed(struct gpu *g)
{
	if (!g->queued) return;
	if (g->shown) gbm_surface_release_buffer(g->gs, g->shown);
	g->shown = g->queued;
	g->queued = NULL;
}

void gpu_reset(struct gpu *g)
{
	if (g->queued) { gbm_surface_release_buffer(g->gs, g->queued); g->queued = NULL; }
}

/* ---- pictures from apps in GPU memory (linux-dmabuf) ---------------------------------------------------------------------- */

static PFNEGLCREATEIMAGEKHRPROC p_create_image;
static PFNGLEGLIMAGETARGETTEXTURE2DOESPROC p_image_target;
static PFNEGLQUERYDMABUFFORMATSEXTPROC p_query_formats;
static PFNEGLQUERYDMABUFMODIFIERSEXTPROC p_query_modifiers;
static int dmabuf_checked, dmabuf_ok;

static int has_word(const char *list, const char *word)
{
	if (!list) return 0;
	size_t n = strlen(word);
	for (const char *p = list; (p = strstr(p, word)); p += n)
		if ((p == list || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return 1;
	return 0;
}

static int dmabuf_check(struct gpu *g)
{
	if (dmabuf_checked) return dmabuf_ok;
	dmabuf_checked = 1;
	const char *e = eglQueryString(EGLDPY(g), EGL_EXTENSIONS);
	const char *gl = (const char *)glGetString(GL_EXTENSIONS);
	int ok = has_word(e, "EGL_EXT_image_dma_buf_import") && has_word(e, "EGL_EXT_image_dma_buf_import_modifiers") &&
	         has_word(e, "EGL_KHR_image_base") && has_word(gl, "GL_OES_EGL_image");
	p_create_image = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
	p_destroy_image = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
	p_image_target = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
	p_query_formats = (PFNEGLQUERYDMABUFFORMATSEXTPROC)eglGetProcAddress("eglQueryDmaBufFormatsEXT");
	p_query_modifiers = (PFNEGLQUERYDMABUFMODIFIERSEXTPROC)eglGetProcAddress("eglQueryDmaBufModifiersEXT");
	dmabuf_ok = ok && p_create_image && p_destroy_image && p_image_target && p_query_formats && p_query_modifiers;
	gpu_log("gpu: dmabuf import %s", dmabuf_ok ? "works" : "is not available");
	return dmabuf_ok;
}

int gpu_dmabuf_formats(struct gpu *g, struct gpu_dmabuf_fmt *out, int max)
{
	if (!dmabuf_check(g)) return 0;
	static const uint32_t want[] = { DRM_FORMAT_ARGB8888, DRM_FORMAT_XRGB8888, DRM_FORMAT_ABGR8888, DRM_FORMAT_XBGR8888 };
	int n = 0;
	for (size_t i = 0; i < sizeof want / sizeof want[0]; i++) {
		EGLuint64KHR mods[64];
		EGLBoolean ext[64];
		EGLint cnt = 0;
		if (!p_query_modifiers(EGLDPY(g), want[i], 64, mods, ext, &cnt)) continue;
		for (EGLint j = 0; j < cnt && n < max; j++) {
			if (ext[j] || mods[j] == DRM_FORMAT_MOD_INVALID) continue;     /* only layouts a plain texture can show */
			int planes = g->gbm ? gbm_device_get_format_modifier_plane_count(g->gbm, want[i], mods[j]) : 1;
			if (planes != 1) continue;                                      /* we take one-plane pictures only (an app
			                                                                   would otherwise pick a layout we refuse) */
			gpu_log("gpu: dmabuf offers %.4s modifier 0x%016llx", (const char *)&want[i], (unsigned long long)mods[j]);
			out[n].fourcc = want[i];
			out[n].modifier = mods[j];
			n++;
		}
	}
	return n;
}

unsigned gpu_dmabuf_import(struct gpu *g, int w, int h, uint32_t fourcc, uint64_t modifier, int nplanes,
                           const int *fds, const uint32_t *offsets, const uint32_t *strides, void **image)
{
	*image = NULL;
	if (!dmabuf_check(g) || nplanes < 1 || nplanes > 1) return 0;           /* the formats we take have one plane */
	EGLint a[32];
	int n = 0;
	a[n++] = EGL_WIDTH; a[n++] = w;
	a[n++] = EGL_HEIGHT; a[n++] = h;
	a[n++] = EGL_LINUX_DRM_FOURCC_EXT; a[n++] = (EGLint)fourcc;
	a[n++] = EGL_DMA_BUF_PLANE0_FD_EXT; a[n++] = fds[0];
	a[n++] = EGL_DMA_BUF_PLANE0_OFFSET_EXT; a[n++] = (EGLint)offsets[0];
	a[n++] = EGL_DMA_BUF_PLANE0_PITCH_EXT; a[n++] = (EGLint)strides[0];
	a[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT; a[n++] = (EGLint)(modifier & 0xffffffffu);
	a[n++] = EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT; a[n++] = (EGLint)(modifier >> 32);
	a[n++] = EGL_NONE;
	EGLImageKHR img = p_create_image(EGLDPY(g), EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
	static int complaints;                    /* an app can make this fail as often as it likes: only the first few are logged */
	if (img == EGL_NO_IMAGE_KHR) {
		EGLint e = eglGetError();
		if (complaints < 8 && ++complaints) gpu_log("gpu: dmabuf import %dx%d failed (EGL 0x%x)%s", w, h, e, complaints == 8 ? "; further failures are not logged" : "");
		return 0;
	}
	GLuint t = 0;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	p_image_target(GL_TEXTURE_2D, (GLeglImageOES)img);
	if (glGetError() != GL_NO_ERROR) {
		if (complaints < 8 && ++complaints) gpu_log("gpu: dmabuf texture %dx%d failed%s", w, h, complaints == 8 ? "; further failures are not logged" : "");
		glDeleteTextures(1, &t);
		p_destroy_image(EGLDPY(g), img);
		return 0;
	}
	*image = img;
	return t;
}

int gpu_fence(struct gpu *g)
{
	static int checked, ok;
	static PFNEGLCREATESYNCKHRPROC p_create_sync;
	static PFNEGLDESTROYSYNCKHRPROC p_destroy_sync;
	static PFNEGLDUPNATIVEFENCEFDANDROIDPROC p_dup_fence;
	if (!checked) {
		checked = 1;
		const char *e = eglQueryString(EGLDPY(g), EGL_EXTENSIONS);
		p_create_sync = (PFNEGLCREATESYNCKHRPROC)eglGetProcAddress("eglCreateSyncKHR");
		p_destroy_sync = (PFNEGLDESTROYSYNCKHRPROC)eglGetProcAddress("eglDestroySyncKHR");
		p_dup_fence = (PFNEGLDUPNATIVEFENCEFDANDROIDPROC)eglGetProcAddress("eglDupNativeFenceFDANDROID");
		ok = has_word(e, "EGL_ANDROID_native_fence_sync") && p_create_sync && p_destroy_sync && p_dup_fence;
		gpu_log("gpu: fences %s", ok ? "work" : "are not available: the GPU is waited for");
	}
	if (ok) {
		EGLint a[] = { EGL_SYNC_NATIVE_FENCE_FD_ANDROID, EGL_NO_NATIVE_FENCE_FD_ANDROID, EGL_NONE };
		EGLSyncKHR sy = p_create_sync(EGLDPY(g), EGL_SYNC_NATIVE_FENCE_ANDROID, a);
		if (sy != EGL_NO_SYNC_KHR) {
			glFlush();                                 /* (the fence gets its file only once the work is sent) */
			int fd = p_dup_fence(EGLDPY(g), sy);
			p_destroy_sync(EGLDPY(g), sy);
			if (fd >= 0) return fd;
		}
	}
	glFinish();
	return -1;
}

void gpu_dmabuf_free(struct gpu *g, unsigned tex, void *image)
{
	GLuint t = tex;
	if (t) glDeleteTextures(1, &t);
	if (image && p_destroy_image) p_destroy_image(EGLDPY(g), (EGLImageKHR)image);
}

/* The device number apps are told to draw with (linux-dmabuf feedback): the GPU's RENDER node (renderD128), not the screen
   node vcomp itself has open (card0). Sandboxed apps only have the render node in their /dev, and Mesa looks the number up
   among the nodes it can see: told card0, it found nothing in a sandbox, EGL failed and LibreWolf drew on the CPU. The render node of the same GPU is found through sysfs
   (/sys/dev/char/MAJ:MIN/device/drm/renderDNNN/dev); without one the screen node is used, as before. */
int gpu_device_id(struct gpu *g, unsigned long long *dev)
{
	struct stat st;
	if (!g || !g->gbm || fstat(gbm_device_get_fd(g->gbm), &st) || !S_ISCHR(st.st_mode)) return -1;
	*dev = (unsigned long long)st.st_rdev;
	if (gpu_render_node_of("/sys", major(st.st_rdev), minor(st.st_rdev), dev)) gpu_log("gpu: no render node found for %u:%u: apps are told the screen node", major(st.st_rdev), minor(st.st_rdev));
	return 0;
}

/* ---- the external screen (mirror) ------------------------------------------------------------------------------------------ */

struct rect gpu_fit(int lw, int lh, int w, int h)
{
	if (lw < 1 || lh < 1 || w < 1 || h < 1) return (struct rect){ 0, 0, w, h };
	/* as wide as the screen, unless that is too tall: then as tall (whole pixels, centred) */
	long dw = w, dh = (long)lh * w / lw;
	if (dh > h) { dh = h; dw = (long)lw * h / lh; }
	return (struct rect){ (int)((w - dw) / 2), (int)((h - dh) / 2), (int)dw, (int)dh };
}

/* The laptop buffer `bo` as a texture (made once per buffer and kept with it; 0 if it cannot be read). */
static unsigned bo_texture(struct gpu *g, struct gbm_bo *bo, int fd)
{
	if (!bo_fb(bo, fd)) return 0;                     /* (makes the fbinfo the texture is kept in) */
	struct fbinfo *f = gbm_bo_get_user_data(bo);
	if (!f) return 0;
	if (f->tex || f->tried) return f->tex;
	f->tried = 1;
	if (!dmabuf_check(g)) return 0;
	int np = gbm_bo_get_plane_count(bo);
	if (np < 1 || np > 4) return 0;
	uint64_t mod = gbm_bo_get_modifier(bo);
	int fds[4] = { -1, -1, -1, -1 };
	EGLint a[64];
	int n = 0;
	a[n++] = EGL_WIDTH; a[n++] = (EGLint)gbm_bo_get_width(bo);
	a[n++] = EGL_HEIGHT; a[n++] = (EGLint)gbm_bo_get_height(bo);
	a[n++] = EGL_LINUX_DRM_FOURCC_EXT; a[n++] = (EGLint)gbm_bo_get_format(bo);
	static const EGLint keys[4][5] = {
		{ EGL_DMA_BUF_PLANE0_FD_EXT, EGL_DMA_BUF_PLANE0_OFFSET_EXT, EGL_DMA_BUF_PLANE0_PITCH_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT },
		{ EGL_DMA_BUF_PLANE1_FD_EXT, EGL_DMA_BUF_PLANE1_OFFSET_EXT, EGL_DMA_BUF_PLANE1_PITCH_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT },
		{ EGL_DMA_BUF_PLANE2_FD_EXT, EGL_DMA_BUF_PLANE2_OFFSET_EXT, EGL_DMA_BUF_PLANE2_PITCH_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT },
		{ EGL_DMA_BUF_PLANE3_FD_EXT, EGL_DMA_BUF_PLANE3_OFFSET_EXT, EGL_DMA_BUF_PLANE3_PITCH_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT, EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT } };
	for (int i = 0; i < np; i++) {
		fds[i] = gbm_bo_get_fd_for_plane(bo, i);
		if (fds[i] < 0) goto out;
		a[n++] = keys[i][0]; a[n++] = fds[i];
		a[n++] = keys[i][1]; a[n++] = (EGLint)gbm_bo_get_offset(bo, i);
		a[n++] = keys[i][2]; a[n++] = (EGLint)gbm_bo_get_stride_for_plane(bo, i);
		if (mod != DRM_FORMAT_MOD_INVALID) {
			a[n++] = keys[i][3]; a[n++] = (EGLint)(mod & 0xffffffffu);
			a[n++] = keys[i][4]; a[n++] = (EGLint)(mod >> 32);
		}
	}
	a[n++] = EGL_NONE;
	EGLImageKHR img = p_create_image(EGLDPY(g), EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, a);
	if (img == EGL_NO_IMAGE_KHR) { gpu_log("gpu: the laptop picture cannot be read for the external screen (EGL 0x%x)", eglGetError()); goto out; }
	GLuint t = 0;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);   /* (smooth: the copy is scaled) */
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	while (glGetError() != GL_NO_ERROR) {}
	p_image_target(GL_TEXTURE_2D, (GLeglImageOES)img);
	if (glGetError() != GL_NO_ERROR) {
		gpu_log("gpu: the laptop picture cannot be used as a texture for the external screen");
		glDeleteTextures(1, &t);
		p_destroy_image(EGLDPY(g), img);
		goto out;
	}
	f->dpy = g->dpy;
	f->img = img;
	f->tex = t;
out:
	for (int i = 0; i < 4; i++) if (fds[i] >= 0) close(fds[i]);
	return f->tex;
}

static void ext_destroy_surface(struct gpu *g)
{
	if (g->ext_gs) {
		if (g->ext_queued) gbm_surface_release_buffer(g->ext_gs, g->ext_queued);
		if (g->ext_shown) gbm_surface_release_buffer(g->ext_gs, g->ext_shown);
	}
	g->ext_queued = g->ext_shown = NULL;
	if (g->ext_surf) {
		eglMakeCurrent(EGLDPY(g), g->surf ? (EGLSurface)g->surf : EGL_NO_SURFACE, g->surf ? (EGLSurface)g->surf : EGL_NO_SURFACE,
		               (EGLContext)g->ctx);
		eglDestroySurface(EGLDPY(g), (EGLSurface)g->ext_surf);
		g->ext_surf = NULL;
	}
	if (g->ext_gs) { gbm_surface_destroy(g->ext_gs); g->ext_gs = NULL; }
	g->ext_pending = 0;
}

void gpu_ext_close(struct gpu *g)
{
	if (!g->dpy || (!g->ext_gs && !g->ext_surf)) return;
	ext_destroy_surface(g);
	if (g->surf) gpu_target_screen(g);
}

/* Back to drawing on the laptop's screen. */
static void ext_back(struct gpu *g)
{
	eglMakeCurrent(EGLDPY(g), (EGLSurface)g->surf, (EGLSurface)g->surf, (EGLContext)g->ctx);
	gpu_target_screen(g);
}

int gpu_ext_open(struct gpu *g, struct kms *k)
{
	gpu_ext_close(g);
	if (!g->dpy || !g->ctx || !g->cfg || !k->ext.on) return -1;
	g->ext_w = k->ext.width;
	g->ext_h = k->ext.height;
	g->ext_dst = gpu_fit(g->w, g->h, g->ext_w, g->ext_h);
	for (int linear = 0; linear < 2; linear++) {
		uint32_t flags = GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | (linear ? GBM_BO_USE_LINEAR : 0);
		g->ext_gs = gbm_surface_create(g->gbm, g->ext_w, g->ext_h, GBM_FORMAT_XRGB8888, flags);
		if (!g->ext_gs) continue;
		g->ext_surf = eglCreateWindowSurface(EGLDPY(g), (EGLConfig)g->cfg, (EGLNativeWindowType)g->ext_gs, NULL);
		if (g->ext_surf == EGL_NO_SURFACE) { g->ext_surf = NULL; ext_destroy_surface(g); continue; }
		if (!eglMakeCurrent(EGLDPY(g), (EGLSurface)g->ext_surf, (EGLSurface)g->ext_surf, (EGLContext)g->ctx)) { ext_destroy_surface(g); continue; }
		eglSwapInterval(EGLDPY(g), 0);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glDisable(GL_SCISSOR_TEST);
		glViewport(0, 0, g->ext_w, g->ext_h);
		glClearColor(0, 0, 0, 1);
		glClear(GL_COLOR_BUFFER_BIT);
		struct gbm_bo *bo = eglSwapBuffers(EGLDPY(g), (EGLSurface)g->ext_surf) ? gbm_surface_lock_front_buffer(g->ext_gs) : NULL;
		uint32_t fb = bo ? bo_fb(bo, k->fd) : 0;
		if (bo) gbm_surface_release_buffer(g->ext_gs, bo);
		gpu_log("gpu: external screen %s %dx%d: %s layout, framebuffer %s; the laptop picture goes to %d,%d %dx%d", k->ext.conn_name, g->ext_w,
		        g->ext_h, linear ? "linear" : "default", fb ? "ok" : "REFUSED", g->ext_dst.x, g->ext_dst.y, g->ext_dst.w, g->ext_dst.h);
		if (fb) { ext_back(g); return 0; }
		ext_destroy_surface(g);
	}
	ext_back(g);
	gpu_log("gpu: the external screen %s cannot be used", k->ext.conn_name);
	return -1;
}

int gpu_ext_present(struct gpu *g, struct kms *k)
{
	if (!g->ext_surf || !k->ext.on) return -1;
	if (k->ext.flip_pending) { g->ext_pending = 1; return 1; }
	struct gbm_bo *src = g->queued ? g->queued : g->shown;      /* the newest laptop picture */
	if (!src) return 0;
	g->ext_pending = 0;
	unsigned tex = bo_texture(g, src, k->fd);
	if (!eglMakeCurrent(EGLDPY(g), (EGLSurface)g->ext_surf, (EGLSurface)g->ext_surf, (EGLContext)g->ctx)) { ext_back(g); return -1; }
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glDisable(GL_SCISSOR_TEST);
	glViewport(0, 0, g->ext_w, g->ext_h);
	glClearColor(0, 0, 0, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	if (tex) {
		g->tw = (float)g->ext_w; g->th = (float)g->ext_h;
		g->ox = g->oy = 0;
		g->flip = 1;
		struct gpu_tex_draw d = { .tex = tex, .dst = g->ext_dst, .u0 = 0, .v0 = 0, .u1 = 1, .v1 = 1, .mode = GPU_OPAQUE, .alpha = 1, .rgba = 1 };
		gpu_draw_tex(g, &d);
	}
	int r = -1;
	if (eglSwapBuffers(EGLDPY(g), (EGLSurface)g->ext_surf)) {
		struct gbm_bo *bo = gbm_surface_lock_front_buffer(g->ext_gs);
		uint32_t fb = bo ? bo_fb(bo, k->fd) : 0;
		r = fb ? kms_ext_present_fb(k, fb) : -1;
		if (r != 0) { if (bo) gbm_surface_release_buffer(g->ext_gs, bo); }
		else if (!k->ext.flip_pending) {                          /* the mode was set with this buffer: on screen now */
			if (g->ext_queued) { gbm_surface_release_buffer(g->ext_gs, g->ext_queued); g->ext_queued = NULL; }
			if (g->ext_shown) gbm_surface_release_buffer(g->ext_gs, g->ext_shown);
			g->ext_shown = bo;
		} else {
			if (g->ext_queued) gbm_surface_release_buffer(g->ext_gs, g->ext_queued);
			g->ext_queued = bo;
		}
		if (r == 0) g->ext_frames++;
	}
	ext_back(g);
	return r < 0 ? -1 : r;
}

void gpu_ext_flip_landed(struct gpu *g, struct kms *k)
{
	if (g->ext_queued) {
		if (g->ext_shown) gbm_surface_release_buffer(g->ext_gs, g->ext_shown);
		g->ext_shown = g->ext_queued;
		g->ext_queued = NULL;
	}
	if (g->ext_pending) gpu_ext_present(g, k);            /* a newer laptop picture came while this flip was on its way */
}
