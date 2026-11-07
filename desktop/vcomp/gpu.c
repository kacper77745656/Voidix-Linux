/* The GPU drawing path: EGL on GBM buffers, OpenGL ES 2.0 shaders, KMS to show the result. See gpu.h. */
#define _GNU_SOURCE
#include "gpu.h"
#include "gpu_shaders.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <gbm.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define EGLDPY(g) ((EGLDisplay)(g)->dpy)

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

struct fbinfo { int fd; uint32_t fb_id; int keep; };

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
static int try_surface(struct gpu *g, struct kms *k, EGLConfig cfg, int linear, char *err, size_t errn)
{
	uint32_t flags = GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING | (linear ? GBM_BO_USE_LINEAR : 0);
	g->gs = gbm_surface_create(g->gbm, g->w, g->h, GBM_FORMAT_XRGB8888, flags);
	if (!g->gs) { snprintf(err, errn, "gbm_surface_create failed (%s layout)", linear ? "linear" : "default"); return -1; }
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
	gpu_log("gpu: first buffer: %s layout, modifier 0x%llx, %d plane(s), stride %u, framebuffer %s", linear ? "linear" : "default",
		(unsigned long long)mod, gbm_bo_get_plane_count(bo), gbm_bo_get_stride(bo), fb ? "ok" : "REFUSED");
	gbm_surface_release_buffer(g->gs, bo);
	if (!fb) { snprintf(err, errn, "the display refused the first buffer (%s layout)", linear ? "linear" : "default"); destroy_surface(g); return -1; }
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

	static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	g->ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	if (g->ctx == EGL_NO_CONTEXT) { g->ctx = NULL; snprintf(err, errn, "eglCreateContext failed (0x%x)", eglGetError()); goto fail; }

	char e1[160] = "", e2[160] = "";
	if (try_surface(g, k, cfg, 0, e1, sizeof e1)) {
		gpu_log("gpu: %s; trying the linear layout", e1);
		if (try_surface(g, k, cfg, 1, e2, sizeof e2)) { snprintf(err, errn, "%s; %s", e1, e2); goto fail; }
		g->linear = 1;
	}

	const char *s;
	snprintf(g->renderer, sizeof g->renderer, "%s", (s = (const char *)glGetString(GL_RENDERER)) ? s : "?");
	snprintf(g->version, sizeof g->version, "%s", (s = (const char *)glGetString(GL_VERSION)) ? s : "?");
	gpu_log("gpu: renderer %s", g->renderer);
	gpu_log("gpu: version %s", g->version);

	g->prog_tex = program(gpu_vs_src, gpu_fs_tex_src);
	g->prog_solid = program(gpu_vs_src, gpu_fs_solid_src);
	if (!g->prog_tex || !g->prog_solid) { snprintf(err, errn, "the shaders did not compile (see /run/vcomp-gpu.log)"); goto fail; }
	g->loc_tex_res = glGetUniformLocation(g->prog_tex, "u_res");
	g->loc_tex_tex = glGetUniformLocation(g->prog_tex, "u_tex");
	g->loc_tex_mode = glGetUniformLocation(g->prog_tex, "u_mode");
	g->loc_tex_alpha = glGetUniformLocation(g->prog_tex, "u_alpha");
	g->loc_sol_res = glGetUniformLocation(g->prog_solid, "u_res");
	g->loc_sol_color = glGetUniformLocation(g->prog_solid, "u_color");
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glEnable(GL_BLEND);
	glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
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
	if (g->dpy) {
		if (g->surf) eglMakeCurrent(EGLDPY(g), (EGLSurface)g->surf, (EGLSurface)g->surf, (EGLContext)g->ctx);
		if (g->prog_tex) glDeleteProgram(g->prog_tex);
		if (g->prog_solid) glDeleteProgram(g->prog_solid);
		g->prog_tex = g->prog_solid = 0;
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

unsigned gpu_texture_new(int w, int h, const uint32_t *pix)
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

void gpu_texture_update(unsigned tex, int w, int h, const uint32_t *pix)
{
	glBindTexture(GL_TEXTURE_2D, tex);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pix);
}

void gpu_texture_free(unsigned tex)
{
	GLuint t = tex;
	if (t) glDeleteTextures(1, &t);
}

void gpu_begin(struct gpu *g)
{
	glViewport(0, 0, g->w, g->h);
}

/* Four corners of a rectangle as two triangles in a strip: x, y, u, v. */
static void quad(struct rect r, float v[16])
{
	float x0 = (float)r.x, y0 = (float)r.y, x1 = (float)(r.x + r.w), y1 = (float)(r.y + r.h);
	const float q[16] = { x0, y0, 0, 0,   x1, y0, 1, 0,   x0, y1, 0, 1,   x1, y1, 1, 1 };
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

void gpu_draw_texture(struct gpu *g, unsigned tex, struct rect dst, int mode, float alpha)
{
	float v[16];
	quad(dst, v);
	glUseProgram(g->prog_tex);
	glUniform2f(g->loc_tex_res, (float)g->w, (float)g->h);
	glUniform1f(g->loc_tex_mode, (float)mode);
	glUniform1f(g->loc_tex_alpha, alpha);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, tex);
	glUniform1i(g->loc_tex_tex, 0);
	draw_quad(v);
}

void gpu_fill(struct gpu *g, struct rect r, uint32_t rgb, float alpha)
{
	float v[16];
	quad(r, v);
	glUseProgram(g->prog_solid);
	glUniform2f(g->loc_sol_res, (float)g->w, (float)g->h);
	glUniform4f(g->loc_sol_color, ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, alpha);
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
