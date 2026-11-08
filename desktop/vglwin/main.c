/* vglwin: a window drawn with OpenGL ES through Mesa's Wayland support (milestone 8, step 4c). It shows an animated
   triangle on a moving colour. The window title says which GPU drew it, so the title bar is the test result:
     "GL test window - Mesa Intel(R) Graphics (LNL)"   drawn by the GPU, handed over as GPU memory (dmabuf) if vcomp offers it
     "GL test window - llvmpipe ..."                   Mesa fell back to drawing with the CPU
     "GL test window - FAILED: reason"                 EGL did not start (the window is red and drawn with shared memory)
   Plain libwayland, libwayland-egl and Mesa's EGL/GLES2, like any app. Quits when the window is closed or after 5 minutes. */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-egl.h>
#include "xdg-shell-client-protocol.h"

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_surface *surf;
static struct xdg_toplevel *top;
static struct xdg_surface *xs;
static int width = 640, height = 400, new_w, new_h, configured, closing;
static struct wl_egl_window *egl_win;

static void reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	(void)d;
	if (!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, name, &wl_compositor_interface, ver < 4 ? ver : 4);
	else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, "xdg_wm_base")) wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

static void wm_ping(void *d, struct xdg_wm_base *b, uint32_t serial) { (void)d; xdg_wm_base_pong(b, serial); }
static const struct xdg_wm_base_listener wm_l = { wm_ping };

static void xs_configure(void *d, struct xdg_surface *x, uint32_t serial)
{
	(void)d;
	xdg_surface_ack_configure(x, serial);
	if (new_w > 0 && new_h > 0) { width = new_w; height = new_h; }
	configured = 1;
}
static const struct xdg_surface_listener xs_l = { xs_configure };

static void top_configure(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *states)
{
	(void)d; (void)t; (void)states;
	new_w = w; new_h = h;
}
static void top_close(void *d, struct xdg_toplevel *t) { (void)d; (void)t; closing = 1; }
static const struct xdg_toplevel_listener top_l = { top_configure, top_close, NULL, NULL };

static void set_title(const char *why)
{
	char t[200];
	snprintf(t, sizeof t, "GL test window - %s", why);
	xdg_toplevel_set_title(top, t);
	wl_display_flush(dpy);
	printf("%s\n", t);
	fflush(stdout);
}

/* No EGL: a red window made with shared memory, so the failure is visible. */
static void fail_window(const char *why)
{
	set_title(why);
	int stride = width * 4, size = stride * height;
	int fd = memfd_create("vglwin", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size)) return;
	uint32_t *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) return;
	for (int i = 0; i < width * height; i++) p[i] = 0xffc02020u;
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *b = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_XRGB8888);
	wl_surface_attach(surf, b, 0, 0);
	wl_surface_commit(surf);
	time_t end = time(NULL) + 300;
	while (!closing && time(NULL) < end && wl_display_dispatch(dpy) >= 0) {}
}

static GLuint compile(GLenum type, const char *src)
{
	GLuint s = glCreateShader(type);
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	GLint ok = 0;
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	if (!ok) { char log[256]; glGetShaderInfoLog(s, sizeof log, NULL, log); fprintf(stderr, "shader: %s\n", log); return 0; }
	return s;
}

int main(void)
{
	dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, "vglwin: no Wayland display\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &reg_l, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !wm || !shm) { fprintf(stderr, "vglwin: the compositor lacks a global\n"); return 1; }
	xdg_wm_base_add_listener(wm, &wm_l, NULL);
	surf = wl_compositor_create_surface(comp);
	xs = xdg_wm_base_get_xdg_surface(wm, surf);
	xdg_surface_add_listener(xs, &xs_l, NULL);
	top = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(top, &top_l, NULL);
	xdg_toplevel_set_app_id(top, "glwin");
	xdg_toplevel_set_title(top, "GL test window - starting");
	wl_surface_commit(surf);
	while (!configured) if (wl_display_dispatch(dpy) < 0) return 1;

	PFNEGLGETPLATFORMDISPLAYEXTPROC getpd = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
	EGLDisplay ed = getpd ? getpd(EGL_PLATFORM_WAYLAND_KHR, dpy, NULL) : eglGetDisplay((EGLNativeDisplayType)dpy);
	EGLint maj, min;
	if (ed == EGL_NO_DISPLAY || !eglInitialize(ed, &maj, &min)) { fail_window("FAILED: EGL did not start"); return 1; }
	eglBindAPI(EGL_OPENGL_ES_API);
	static const EGLint ca[] = { EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
	                             EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE };
	EGLConfig cfg;
	EGLint n = 0;
	if (!eglChooseConfig(ed, ca, &cfg, 1, &n) || n < 1) { fail_window("FAILED: no EGL configuration"); return 1; }
	static const EGLint xa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	EGLContext ctx = eglCreateContext(ed, cfg, EGL_NO_CONTEXT, xa);
	if (ctx == EGL_NO_CONTEXT) { fail_window("FAILED: no OpenGL ES context"); return 1; }
	egl_win = wl_egl_window_create(surf, width, height);
	EGLSurface es = eglCreateWindowSurface(ed, cfg, (EGLNativeWindowType)egl_win, NULL);
	if (es == EGL_NO_SURFACE) { fail_window("FAILED: no EGL window surface"); return 1; }
	if (!eglMakeCurrent(ed, es, es, ctx)) { fail_window("FAILED: eglMakeCurrent"); return 1; }

	const char *rend = (const char *)glGetString(GL_RENDERER);
	char why[160];
	snprintf(why, sizeof why, "%s", rend ? rend : "unknown GPU");
	set_title(why);
	fprintf(stderr, "vglwin: EGL %d.%d, vendor %s, GL %s\n", maj, min, eglQueryString(ed, EGL_VENDOR), glGetString(GL_VERSION));

	const char *vs = "attribute vec2 p; uniform float t; varying vec3 col;\n"
	                 "void main() { float c = cos(t), s = sin(t); gl_Position = vec4(mat2(c, s, -s, c) * p * 0.7, 0.0, 1.0);\n"
	                 "col = vec3(0.5 + 0.5 * sin(p.x * 3.0 + t), 0.5 + 0.5 * cos(p.y * 3.0 - t), 0.9); }\n";
	const char *fs = "precision mediump float; varying vec3 col;\n"
	                 "void main() { gl_FragColor = vec4(col, 1.0); }\n";
	GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs), prog = glCreateProgram();
	if (!v || !f) { set_title("FAILED: shaders"); return 1; }
	glAttachShader(prog, v);
	glAttachShader(prog, f);
	glBindAttribLocation(prog, 0, "p");
	glLinkProgram(prog);
	glUseProgram(prog);
	{
		GLint ok = 0;
		glGetProgramiv(prog, GL_LINK_STATUS, &ok);
		if (!ok) { char log[256]; glGetProgramInfoLog(prog, sizeof log, NULL, log); fprintf(stderr, "link: %s\n", log); set_title("FAILED: shader link"); return 1; }
	}
	GLint ut = glGetUniformLocation(prog, "t");
	static const GLfloat tri[] = { 0.0f, 0.9f, -0.8f, -0.6f, 0.8f, -0.6f };
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, tri);
	glEnableVertexAttribArray(0);

	struct timespec t0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	int frames = 0;
	while (!closing) {
		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		double t = (now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9;
		if (t > 300) break;
		wl_display_dispatch_pending(dpy);
		wl_egl_window_resize(egl_win, width, height, 0, 0);
		glViewport(0, 0, width, height);
		float c = 0.5f + 0.5f * sinf((float)t * 0.7f);
		glClearColor(0.1f, 0.1f + 0.2f * c, 0.3f, 1.0f);
		glClear(GL_COLOR_BUFFER_BIT);
		glUniform1f(ut, (float)t);
		glDrawArrays(GL_TRIANGLES, 0, 3);
		if (!eglSwapBuffers(ed, es)) { set_title("FAILED: eglSwapBuffers"); break; }
		if (++frames == 120) fprintf(stderr, "vglwin: 120 frames in %.2f s\n", t);
		if (wl_display_get_error(dpy)) break;
	}
	return 0;
}
