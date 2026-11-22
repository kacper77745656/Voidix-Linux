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
void gpu_fill(struct gpu *g, struct rect r, uint32_t c, float a) { (void)g; (void)r; (void)c; (void)a; }
void gpu_rrect(struct gpu *g, struct rect r, uint32_t c, float a, int t, int u, int b, int l) { (void)g; (void)r; (void)c; (void)a; (void)t; (void)u; (void)b; (void)l; }
void gpu_line(struct gpu *g, float a, float b, float c, float d, float e, uint32_t f, float h) { (void)g; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)h; }
unsigned gpu_picture_new(struct gpu *g, int w, int h) { (void)g; (void)w; (void)h; return 0; }
int gpu_target_picture(struct gpu *g, unsigned t, struct rect a) { (void)g; (void)t; (void)a; return 0; }
void gpu_target_screen(struct gpu *g) { (void)g; }
unsigned gpu_scratch(struct gpu *g, int w, int h) { (void)g; (void)w; (void)h; return 0; }
/* HH_GPU_TEX=1: textures are kept here in plain memory, so the server's GPU path for shared-memory pictures (sent straight to
   the texture at the commit, no copy of vcomp's own) can be drawn by hh and compared with the CPU path (hh_tex). */
#include <string.h>
enum { MAXTEX = 4096 };
static uint32_t *tex_pix[MAXTEX];
static int tex_w[MAXTEX], tex_h[MAXTEX];
unsigned gpu_texture_new(int w, int h, const uint32_t *p)
{
	if (!getenv("HH_GPU_TEX")) { (void)w; (void)h; (void)p; return 0; }
	for (unsigned i = 1; i < MAXTEX; i++)
		if (!tex_pix[i]) {
			if (!(tex_pix[i] = calloc((size_t)w * h, 4))) return 0;
			tex_w[i] = w; tex_h[i] = h;
			if (p) memcpy(tex_pix[i], p, (size_t)w * h * 4);
			return i;
		}
	return 0;
}
unsigned long long hh_tex_rows;               /* rows sent to textures (hh "texrows": scrolling on the GPU sends fewer) */
void gpu_texture_update_rows(unsigned t, int w, int y, int r, const uint32_t *p)
{
	if (!t || t >= MAXTEX || !tex_pix[t]) return;
	hh_tex_rows += (unsigned long long)r;
	if (w != tex_w[t] || y < 0 || r < 0 || y + r > tex_h[t]) { fprintf(stderr, "hh: texture %u: bad row update %d+%d (w %d)\n", t, y, r, w); abort(); }
	memcpy(tex_pix[t] + (size_t)y * w, p, (size_t)w * r * 4);
}
void gpu_texture_free(unsigned t) { if (t && t < MAXTEX) { free(tex_pix[t]); tex_pix[t] = NULL; } }
const uint32_t *hh_tex(unsigned t, int *w, int *h)
{
	if (!t || t >= MAXTEX || !tex_pix[t]) return NULL;
	*w = tex_w[t]; *h = tex_h[t];
	return tex_pix[t];
}
int gpu_text(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const char *utf8, uint32_t rgb, float alpha, struct rect clip, int maxw)
{ (void)g; (void)t; (void)weight; (void)px; (void)x; (void)baseline; (void)utf8; (void)rgb; (void)alpha; (void)clip; (void)maxw; return 0; }

/* hh "rshot FILE" (HH_GPU_TEX): the windows drawn the way vcomp draws them (srv_render_window_plain -> srv_render_surface ->
   gpu_draw_tex) into a canvas of physical pixels; only pictures are drawn here (nearest pixel, opaque), which is enough to
   check where each row of a picture lands (scrolling on the GPU draws a turned-round band in pieces). */
#include <math.h>
uint32_t *hh_rcanvas;
int hh_rw, hh_rh;
void gpu_draw_tex(struct gpu *g, const struct gpu_tex_draw *d)
{
	(void)g;
	if (!hh_rcanvas || !d->tex || d->tex >= MAXTEX || !tex_pix[d->tex] || d->dst.w <= 0 || d->dst.h <= 0) return;
	int tw = tex_w[d->tex], th = tex_h[d->tex];
	for (int y = d->dst.y; y < d->dst.y + d->dst.h; y++) {
		if (y < 0 || y >= hh_rh) continue;
		float v = d->v0 + ((float)(y - d->dst.y) + 0.5f) / (float)d->dst.h * (d->v1 - d->v0);
		int ty = (int)floorf(v * (float)th);
		if (ty < 0) ty = 0;
		if (ty >= th) ty = th - 1;
		for (int x = d->dst.x; x < d->dst.x + d->dst.w; x++) {
			if (x < 0 || x >= hh_rw) continue;
			float u = d->u0 + ((float)(x - d->dst.x) + 0.5f) / (float)d->dst.w * (d->u1 - d->u0);
			int tx = (int)floorf(u * (float)tw);
			if (tx < 0) tx = 0;
			if (tx >= tw) tx = tw - 1;
			hh_rcanvas[(size_t)y * hh_rw + x] = tex_pix[d->tex][(size_t)ty * tw + tx] | 0xff000000u;
		}
	}
}
