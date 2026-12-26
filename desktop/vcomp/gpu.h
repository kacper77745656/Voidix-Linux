/* The GPU drawing path (milestone 8, step 4): OpenGL ES through EGL, drawing into buffers made by GBM, shown with our own
   KMS calls (kms_present_fb). Mesa (the iris driver) does the drawing on the Intel GPU. Since step 4b this is the only
   way vcomp draws: pictures from apps and the background are textures, boxes, borders, buttons, lines and letters are
   drawn by shaders, and windows fade as one picture drawn off-screen.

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

/* One shader program and where its settings are (-1: this program does not have it; setting it does nothing). */
struct gprog {
	unsigned id;
	int res, org, flip;
	int tex, mode, alpha, swap, box, rad, color, seg, h, clip;
};

struct gpu_atlas;

struct gpu {
	struct gbm_device *gbm;
	struct gbm_surface *gs;
	void *dpy, *ctx, *surf;          /* EGLDisplay, EGLContext, EGLSurface (kept as plain pointers in this header) */
	int w, h;
	char vendor[64], renderer[96], version[64], egl_version[48];
	struct gbm_bo *shown, *queued;   /* the buffer on screen, and the one a page flip is bringing */
	struct gprog p_tex, p_rr, p_line, p_text, p_wallpaper, p_shadow, p_rim;
	int wallpaper_sampler;
	unsigned long frames;
	int linear;                      /* buffers made with the linear layout (fallback when the first layout cannot be shown) */
	int tiled;                       /* buffers made with one of the screen's own layouts (kms_plane_modifiers) */
	/* where drawing goes now: the screen, or a picture (gpu_target_picture) */
	float tw, th, ox, oy, flip;
	int on_screen;
	unsigned fbo;                    /* the framebuffer object pictures are drawn through */
	int fbo_ok;                      /* off-screen drawing works (checked at start-up) */
	unsigned scratch;                /* the picture a fading window is drawn into first */
	int scratch_w, scratch_h;
	int max_tex;                     /* largest picture side the GPU accepts */
	struct gpu_atlas *atlas;         /* the letters (gpu_text.c) */
	int have_age;                    /* EGL_EXT_buffer_age: how old the buffer being drawn into is can be asked */
	int clip_on;                     /* drawing on the screen only changes this rectangle (the rest of the buffer is kept) */
	int clip_x, clip_y, clip_w, clip_h;
	void *cfg;                       /* the EGLConfig (the external screen's surface uses it too) */
	/* The external screen (mirror, 2026-11-20): buffers and an EGL surface of its own at its size; each laptop picture is
	   drawn into them, scaled to ext_dst (the rest black). */
	struct gbm_surface *ext_gs;
	void *ext_surf;
	int ext_w, ext_h;
	struct gbm_bo *ext_shown, *ext_queued;
	struct rect ext_dst;             /* where the laptop's picture goes on the external screen */
	int ext_pending;                 /* a newer laptop picture waits for the external screen's flip */
	unsigned long ext_frames;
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
/* The same, but stretched smoothly when drawn larger than it is (the background: a small picture over the whole screen). */
unsigned gpu_texture_new_smooth(int w, int h, const uint32_t *pix);
struct gpu_wallpaper { unsigned texture, palette; int rows; };
/* Use a lossless index texture at 1:1 when supported. Always keeps an ordinary RGBA fallback. */
struct wp_index;                                /* (wp_palette.h) the same picture packed, or NULL */
struct gpu_wallpaper gpu_wallpaper_new(struct gpu *g, int w, int h, const uint32_t *pixels, const struct wp_index *ix);
void gpu_wallpaper_draw(struct gpu *g, const struct gpu_wallpaper *wp, struct rect dst);
void gpu_wallpaper_free(struct gpu_wallpaper *wp);
void gpu_texture_update(unsigned tex, int w, int h, const uint32_t *pix);
/* Replace `rows` rows of the picture, from row `y0` on (`pix` points at the first of them; the rows are `w` pixels wide). */
void gpu_texture_update_rows(unsigned tex, int w, int y0, int rows, const uint32_t *pix);
/* Replace the box x, y, w x h of the picture: `pix` points at its first pixel, its rows `stride` bytes apart (an app's picture:
   only the box that changed is sent, not whole rows; desktop review item 6, 2026-12-06). */
void gpu_texture_update_rect(unsigned tex, int x, int y, int w, int h, const void *pix, int stride);
void gpu_texture_free(unsigned tex);
/* Read back the picture the GPU is drawing into now (after gpu_target_picture, not the screen): w * h pixels, each as the bytes
   B, G, R, X (the word 0xXXRRGGBB, X = 0xff), top row first, into `out`. 0 on success. (The screenshots of the Snipping app.) */
int gpu_read_picture(struct gpu *g, int w, int h, uint32_t *out);

/* Pictures made by apps in GPU memory (linux-dmabuf). A format with the layout (modifier) the GPU takes for it. */
struct gpu_dmabuf_fmt { uint32_t fourcc; uint64_t modifier; };
/* The device number apps are told to draw with (their Mesa needs it to find the same GPU): the render node of the GPU vcomp
   draws with, which is the only GPU node a sandboxed app has (the screen node when there is no render node). 0 on success. */
int gpu_device_id(struct gpu *g, unsigned long long *dev);
int gpu_render_node_of(const char *sys, unsigned ma, unsigned mi, unsigned long long *dev);   /* (devnode.c; tested by tests/vcomp/rendernode.sh) */
/* The formats and layouts the GPU can take (at most `max`); 0 if importing does not work. */
int gpu_dmabuf_formats(struct gpu *g, struct gpu_dmabuf_fmt *out, int max);
/* Import a picture (the file descriptors stay the caller's). Returns a texture (0: failed) and the EGLImage behind it. */
unsigned gpu_dmabuf_import(struct gpu *g, int w, int h, uint32_t fourcc, uint64_t modifier, int nplanes,
                           const int *fds, const uint32_t *offsets, const uint32_t *strides, void **image);
void gpu_dmabuf_free(struct gpu *g, unsigned tex, void *image);
/* What was drawn so far is sent to the GPU; returns a fence (a sync file that becomes readable when the GPU has finished it)
   for the caller to close, or -1 after waiting for the GPU (no fences here). */
int gpu_fence(struct gpu *g);

/* Pictures the GPU draws itself. gpu_picture_new makes an empty one (0 if it failed or off-screen drawing does not work);
   gpu_target_picture then sends drawing into it: `area`, a rectangle of the screen's coordinates, becomes the whole
   picture (so area.w x area.h must be its size, or less for a scratch picture), and it is cleared to transparent.
   Everything drawn until gpu_target_screen goes into the picture. Such a picture is shown with gpu_draw_tex (rgba = 1). */
unsigned gpu_picture_new(struct gpu *g, int w, int h);
int gpu_target_picture(struct gpu *g, unsigned tex, struct rect area);
void gpu_target_screen(struct gpu *g);
/* The scratch picture, at least w x h pixels (0 if that is too big or off-screen drawing does not work). gpu_scratch_free
   gives its memory back (when no window fades any more). */
unsigned gpu_scratch(struct gpu *g, int w, int h);
/* The picture `tex` is drawn smoothly when it is drawn bigger or smaller than it is (the Flow and Scale animations). */
void gpu_texture_smooth(unsigned tex);
void gpu_scratch_free(struct gpu *g);

/* One frame: gpu_begin, the drawing calls (in order, later ones over earlier ones), then gpu_present. */
void gpu_begin(struct gpu *g);
/* How many frames ago the buffer about to be drawn into was last shown (1: the last frame); 0 if unknown (draw everything).
   Ask before gpu_begin. */
int gpu_buffer_age(struct gpu *g);
/* Only this rectangle (physical pixels) of the screen is drawn in this frame (the rest of the buffer still holds the right
   picture); w <= 0 draws the whole screen. Call before gpu_begin. */
void gpu_set_clip(struct gpu *g, int x, int y, int w, int h);
/* Where drawing lands now, in screen pixels: the clip on the screen (all of it without one), or the part of the screen an
   off-screen picture holds (gpu_target_picture). What lies outside need not be drawn at all (desktop review item 7). */
struct rect gpu_draw_area(const struct gpu *g);

struct gpu_tex_draw {
	unsigned tex;
	struct rect dst;                 /* where it goes */
	float u0, v0, u1, v1;            /* the part of the picture shown, 0 to 1 (0, 0, 1, 1: all of it) */
	int mode;                        /* GPU_OPAQUE, GPU_STRAIGHT or GPU_PREMUL */
	float alpha;                     /* 0 to 1, fades the whole picture */
	int rgba;                        /* 1: the picture was drawn by the GPU (R, G, B, A in order), 0: it came from memory */
	struct rect mask;                /* cut to this rectangle with round corners (w = 0: no cut) */
	int rad_tl, rad_tr, rad_br, rad_bl;
	int smooth;                      /* 1: sampled smoothly (a picture drawn much smaller, the pill's previews), else nearest */
};
void gpu_draw_tex(struct gpu *g, const struct gpu_tex_draw *d);
/* Draw the whole picture `tex` into `dst` (shorthand for gpu_draw_tex). */
void gpu_backdrop(struct gpu *g, struct rect panel, int radius, int scale, float alpha);
void gpu_draw_texture(struct gpu *g, unsigned tex, struct rect dst, int mode, float alpha);
/* A rectangle of one colour (0xRRGGBB) with `alpha` (0 to 1). */
void gpu_fill(struct gpu *g, struct rect r, uint32_t rgb, float alpha);
/* The black shadow round box w (round corners `radius`), `drop` lower and reaching `reach` further; the light line, one pixel
   wide, inside its edge. Neither draws where the window itself covers it. */
void gpu_shadow(struct gpu *g, struct rect w, int drop, int radius, int reach, float alpha);
void gpu_rim(struct gpu *g, struct rect w, int radius, float alpha);
/* The same with rounded corners (radii in pixels: top left, top right, bottom right, bottom left), smooth edges. */
void gpu_rrect(struct gpu *g, struct rect r, uint32_t rgb, float alpha, int tl, int tr, int br, int bl);
/* A smooth line of the given thickness (pixels). */
void gpu_line(struct gpu *g, float x0, float y0, float x1, float y1, float thick, uint32_t rgb, float alpha);
/* End the frame and show it. Same answers as kms_present: 0 done or queued, 1 a flip is still pending (nothing was
   drawn to the screen; try again when kms_events says the flip landed), -1 the display is lost. */
int gpu_present(struct gpu *g, struct kms *k);
/* kms_events reported that the flip landed: the buffer before it is free again. */
void gpu_flip_landed(struct gpu *g);
/* The screen was handed over and has come back (kms_take): forget what was on its way. */
void gpu_reset(struct gpu *g);

/* The external screen (kms_ext): gpu_ext_open makes its buffers at k->ext's size (0 on success; it shows nothing yet);
   gpu_ext_present draws the latest laptop picture into the next one, scaled to fit with black bars, and queues it (0 done,
   1 its flip is still pending: gpu_ext_flip_landed then shows the newest picture, -1 failed); gpu_ext_close frees them. */
int gpu_ext_open(struct gpu *g, struct kms *k);
int gpu_ext_present(struct gpu *g, struct kms *k);
void gpu_ext_flip_landed(struct gpu *g, struct kms *k);
void gpu_ext_close(struct gpu *g);
/* Where the laptop's picture goes on a screen of w x h for a laptop picture of lw x lh: as large as fits, same shape, centred. */
struct rect gpu_fit(int lw, int lh, int w, int h);

/* Used by gpu_text.c: use the program and give it the settings of the current target. */
void gpu_use(struct gpu *g, const struct gprog *p);
/* Make and free the letter atlas (gpu_text.c). */
int gpu_atlas_open(struct gpu *g);
void gpu_atlas_close(struct gpu *g);

#endif
