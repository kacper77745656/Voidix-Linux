/* The GPU drawing path (milestone 8, step 4): OpenGL ES through EGL, drawing into buffers made by GBM, shown with our own
   KMS calls (kms_present_fb). Mesa (the iris driver) does the drawing on the Intel GPU.

   Step 4a (this file's first version) draws the test scene only: a background picture, rectangles, pictures with
   transparency (the pointer, the status box). Windows, text and animations on the GPU come in step 4b, GPU buffers
   from apps (linux-dmabuf) in step 4c.

   Everything here must run on the thread that made the context (vcomp has one thread). All coordinates are physical
   pixels, (0, 0) at the top left. */
#ifndef VCOMP_GPU_H
#define VCOMP_GPU_H
#include <stddef.h>
#include <stdint.h>
#include "kms.h"
#include "region.h"

struct gbm_device;
struct gbm_surface;
struct gbm_bo;

struct gpu {
	struct gbm_device *gbm;
	struct gbm_surface *gs;
	void *dpy, *ctx, *surf;          /* EGLDisplay, EGLContext, EGLSurface (kept as plain pointers in this header) */
	int w, h;
	char vendor[64], renderer[96], version[64], egl_version[48];
	struct gbm_bo *shown, *queued;   /* the buffer on screen, and the one a page flip is bringing */
	unsigned prog_tex, prog_solid;   /* the two shader programs */
	int loc_tex_res, loc_tex_tex, loc_tex_mode, loc_tex_alpha;
	int loc_sol_res, loc_sol_color;
	unsigned long frames;
	int linear;                      /* buffers made with the linear layout (fallback when the first layout cannot be shown) */
};

/* How the pixels of a picture are meant (all pictures are 32 bits, one pixel in memory as B, G, R, A). */
enum { GPU_OPAQUE, GPU_STRAIGHT, GPU_PREMUL };

/* Start EGL and OpenGL ES on the display `k` has open. 0 on success; else -1 and `err` says why (also written to
   /run/vcomp-gpu.log together with everything else that happens here). */
int gpu_open(struct gpu *g, struct kms *k, char *err, size_t errn);
/* keep_image: leave the picture on screen for the next program (like kms_close). Call before kms_close. */
void gpu_close(struct gpu *g, struct kms *k, int keep_image);
/* Write a line to the log (stderr and /run/vcomp-gpu.log). */
void gpu_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* A picture in GPU memory. `pix` is 0xAARRGGBB (or 0x00RRGGBB for GPU_OPAQUE), w * h pixels. 0 if it failed. */
unsigned gpu_texture_new(int w, int h, const uint32_t *pix);
void gpu_texture_update(unsigned tex, int w, int h, const uint32_t *pix);
void gpu_texture_free(unsigned tex);

/* One frame: gpu_begin, the drawing calls (in order, later ones over earlier ones), then gpu_present. */
void gpu_begin(struct gpu *g);
/* Draw the picture `tex` into `dst`; `mode` says how its alpha is meant, `alpha` (0 to 1) fades the whole picture. */
void gpu_draw_texture(struct gpu *g, unsigned tex, struct rect dst, int mode, float alpha);
/* A rectangle of one colour (0xRRGGBB) with `alpha` (0 to 1). */
void gpu_fill(struct gpu *g, struct rect r, uint32_t rgb, float alpha);
/* End the frame and show it. Same answers as kms_present: 0 done or queued, 1 a flip is still pending (nothing was
   drawn to the screen; try again when kms_events says the flip landed), -1 the display is lost. */
int gpu_present(struct gpu *g, struct kms *k);
/* kms_events reported that the flip landed: the buffer before it is free again. */
void gpu_flip_landed(struct gpu *g);
/* The screen was handed over and has come back (kms_take): forget what was on its way. */
void gpu_reset(struct gpu *g);

#endif
