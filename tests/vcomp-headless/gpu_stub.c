#include <stdlib.h>
/* hh has no GPU: the drawing calls of the server do nothing (hh never sets a GPU, so they are not reached anyway). */
#include "gpu.h"
#include "gpu_text.h"
#include <stdarg.h>
#include <stdio.h>
void gpu_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); fputs("gpu: ", stderr); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
/* HH_FAKE_DMABUF=1: pretend the GPU takes XRGB8888/ARGB8888 (linear), so the protocol (formats, feedback) can be checked.
   Importing still fails (no GPU), so apps must not really use it. */
int gpu_dmabuf_formats(struct gpu *g, struct gpu_dmabuf_fmt *o, int m)
{
	(void)g;
	if (!getenv("HH_FAKE_DMABUF") || m < 2) return 0;
	o[0] = (struct gpu_dmabuf_fmt){ 0x34325258, 0 };   /* XR24 */
	o[1] = (struct gpu_dmabuf_fmt){ 0x34325241, 0 };   /* AR24 */
	return 2;
}
int gpu_device_id(struct gpu *g, unsigned long long *dev) { (void)g; if (!getenv("HH_FAKE_DMABUF")) return -1; *dev = (226ULL << 8) | 128; return 0; }
unsigned gpu_dmabuf_import(struct gpu *g, int w, int h, uint32_t f, uint64_t mod, int n, const int *fd, const uint32_t *of, const uint32_t *st, void **im)
{ (void)g; (void)w; (void)h; (void)f; (void)mod; (void)n; (void)fd; (void)of; (void)st; *im = 0; return 0; }
void gpu_dmabuf_free(struct gpu *g, unsigned t, void *im) { (void)g; (void)t; (void)im; }
void gpu_draw_tex(struct gpu *g, const struct gpu_tex_draw *d) { (void)g; (void)d; }
void gpu_fill(struct gpu *g, struct rect r, uint32_t c, float a) { (void)g; (void)r; (void)c; (void)a; }
void gpu_rrect(struct gpu *g, struct rect r, uint32_t c, float a, int t, int u, int b, int l) { (void)g; (void)r; (void)c; (void)a; (void)t; (void)u; (void)b; (void)l; }
void gpu_line(struct gpu *g, float a, float b, float c, float d, float e, uint32_t f, float h) { (void)g; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)h; }
unsigned gpu_picture_new(struct gpu *g, int w, int h) { (void)g; (void)w; (void)h; return 0; }
int gpu_target_picture(struct gpu *g, unsigned t, struct rect a) { (void)g; (void)t; (void)a; return 0; }
void gpu_target_screen(struct gpu *g) { (void)g; }
unsigned gpu_scratch(struct gpu *g, int w, int h) { (void)g; (void)w; (void)h; return 0; }
unsigned gpu_texture_new(int w, int h, const uint32_t *p) { (void)w; (void)h; (void)p; return 0; }
void gpu_texture_update_rows(unsigned t, int w, int y, int r, const uint32_t *p) { (void)t; (void)w; (void)y; (void)r; (void)p; }
void gpu_texture_free(unsigned t) { (void)t; }
int gpu_text(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const char *utf8, uint32_t rgb, float alpha, struct rect clip, int maxw)
{ (void)g; (void)t; (void)weight; (void)px; (void)x; (void)baseline; (void)utf8; (void)rgb; (void)alpha; (void)clip; (void)maxw; return 0; }
