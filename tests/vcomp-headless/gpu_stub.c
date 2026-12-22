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
{ (void)g; (void)f; (void)mod; (void)n; (void)fd; (void)of; (void)st; *im = 0; return getenv("HH_TEST_DMABUF_IMPORT") ? gpu_texture_new(w, h, NULL) : 0; }
void gpu_dmabuf_free(struct gpu *g, unsigned t, void *im) { (void)g; (void)im; if (getenv("HH_TEST_DMABUF_IMPORT")) gpu_texture_free(t); }
void gpu_line(struct gpu *g, float a, float b, float c, float d, float e, uint32_t f, float h) { (void)g; (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)h; }
/* The GPU's clip (gpu_set_clip; "scenecheck" in hh): drawing outside it does nothing. */
struct rect hh_clip = { -100000, -100000, 200000, 200000 };
void gpu_set_clip(struct gpu *g, int x, int y, int w, int h) { (void)g; hh_clip = (struct rect){ x, y, w, h }; }
static int pic_on, pic_ox, pic_oy;
extern int hh_rw, hh_rh;
struct rect gpu_draw_area(const struct gpu *g) { (void)g; return pic_on ? (struct rect){ pic_ox, pic_oy, hh_rw, hh_rh } : hh_clip; }
unsigned gpu_texture_new(int w, int h, const uint32_t *pix);
void gpu_texture_free(unsigned t);
/* HH_GPU_PIC: the scratch picture (a window drawn off the screen while it animates) is a texture too. */
unsigned gpu_scratch(struct gpu *g, int w, int h)
{
	if (!getenv("HH_GPU_PIC") || w < 1 || h < 1) return 0;
	if (g->scratch && w <= g->scratch_w && h <= g->scratch_h) return g->scratch;
	if (g->scratch) gpu_texture_free(g->scratch);
	g->scratch = gpu_texture_new(w, h, NULL);
	g->scratch_w = w; g->scratch_h = h;
	return g->scratch;
}
void gpu_scratch_free(struct gpu *g) { if (g->scratch) gpu_texture_free(g->scratch); g->scratch = 0; g->scratch_w = g->scratch_h = 0; }
void gpu_texture_smooth(unsigned t) { (void)t; }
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
unsigned long long hh_tex_px;                 /* pixels sent to textures (hh "texpix": only the boxes that changed) */
void gpu_texture_update_rows(unsigned t, int w, int y, int r, const uint32_t *p)
{
	if (!t || t >= MAXTEX || !tex_pix[t]) return;
	hh_tex_rows += (unsigned long long)r;
	hh_tex_px += (unsigned long long)w * r;
	if (w != tex_w[t] || y < 0 || r < 0 || y + r > tex_h[t]) { fprintf(stderr, "hh: texture %u: bad row update %d+%d (w %d)\n", t, y, r, w); abort(); }
	memcpy(tex_pix[t] + (size_t)y * w, p, (size_t)w * r * 4);
}
void gpu_texture_update_rect(unsigned t, int x, int y, int w, int h, const void *p, int stride)
{
	if (!t || t >= MAXTEX || !tex_pix[t]) return;
	if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > tex_w[t] || y + h > tex_h[t] || stride < w * 4) {
		fprintf(stderr, "hh: texture %u: bad box update %d,%d %dx%d (texture %dx%d, stride %d)\n", t, x, y, w, h, tex_w[t], tex_h[t], stride);
		abort();
	}
	hh_tex_rows += (unsigned long long)h;
	hh_tex_px += (unsigned long long)w * h;
	for (int r = 0; r < h; r++) memcpy(tex_pix[t] + (size_t)(y + r) * tex_w[t] + x, (const char *)p + (size_t)r * stride, (size_t)w * 4);
}
void gpu_texture_free(unsigned t) { if (t && t < MAXTEX) { free(tex_pix[t]); tex_pix[t] = NULL; } }
const uint32_t *hh_tex(unsigned t, int *w, int *h)
{
	if (!t || t >= MAXTEX || !tex_pix[t]) return NULL;
	*w = tex_w[t]; *h = tex_h[t];
	return tex_pix[t];
}
unsigned long long hh_tex_bytes(void)         /* hh "texmem": what all textures hold now */
{
	unsigned long long n = 0;
	for (unsigned i = 1; i < MAXTEX; i++) if (tex_pix[i]) n += (unsigned long long)tex_w[i] * tex_h[i] * 4;
	return n;
}
/* HH_GPU_PIC=1 (with HH_GPU_TEX): pictures drawn off the screen (gpu_picture_new, gpu_target_picture) are textures here too,
   drawn into by gpu_draw_tex like the canvas of "rshot" (the small copies of minimised windows, vcomp/wm.c). Without it they
   cannot be made, as before. */
uint32_t *hh_rcanvas;
int hh_rw, hh_rh;
static uint32_t *pic_save;
static int pic_rw, pic_rh;
unsigned gpu_picture_new(struct gpu *g, int w, int h) { (void)g; return getenv("HH_GPU_PIC") ? gpu_texture_new(w, h, NULL) : 0; }
int gpu_target_picture(struct gpu *g, unsigned t, struct rect a)
{
	(void)g;
	if (!getenv("HH_GPU_PIC") || !t || t >= MAXTEX || !tex_pix[t] || a.w < 1 || a.h < 1) return -1;
	if (!pic_on) { pic_save = hh_rcanvas; pic_rw = hh_rw; pic_rh = hh_rh; }
	pic_on = 1;
	hh_rcanvas = tex_pix[t]; hh_rw = tex_w[t]; hh_rh = tex_h[t];
	pic_ox = a.x; pic_oy = a.y;
	memset(tex_pix[t], 0, (size_t)tex_w[t] * tex_h[t] * 4);
	return 0;
}
void gpu_target_screen(struct gpu *g)
{
	(void)g;
	if (!pic_on) return;
	hh_rcanvas = pic_save; hh_rw = pic_rw; hh_rh = pic_rh;
	pic_on = pic_ox = pic_oy = 0;
}
int gpu_text(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const char *utf8, uint32_t rgb, float alpha, struct rect clip, int maxw)
{ (void)g; (void)t; (void)weight; (void)px; (void)x; (void)baseline; (void)utf8; (void)rgb; (void)alpha; (void)clip; (void)maxw; return 0; }
/* hh "titles": lines drawn from glyphs laid out before (window titles, wm.c) and how many times text_layout ran (bhh.sh links
   hh with --wrap=text_layout), since the last "titles" (desktop review item 7: a title is laid out once, not every frame). */
unsigned long long hh_text_pos_draws, hh_layouts;
void gpu_text_pos(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const struct text_pos *pos, unsigned n, uint32_t rgb, float alpha, struct rect clip)
{ (void)g; (void)t; (void)weight; (void)px; (void)x; (void)baseline; (void)pos; (void)n; (void)rgb; (void)alpha; (void)clip; hh_text_pos_draws++; }
unsigned __real_text_layout(struct text *t, int weight, int px, int x, int baseline, const char *utf8, int maxw, struct text_pos *out, unsigned max, int *width);
unsigned __wrap_text_layout(struct text *t, int weight, int px, int x, int baseline, const char *utf8, int maxw, struct text_pos *out, unsigned max, int *width)
{
	hh_layouts++;
	return __real_text_layout(t, weight, px, x, baseline, utf8, maxw, out, max, width);
}

/* hh "rshot FILE" (HH_GPU_TEX): the windows drawn the way vcomp draws them (srv_render_window_plain -> srv_render_surface ->
   gpu_draw_tex) into a canvas of physical pixels; only pictures are drawn here (nearest pixel, opaque), which is enough to
   check where each row of a picture lands (scrolling on the GPU draws a turned-round band in pieces). */
#include <math.h>
/* The round corners a picture is cut to (u_box, u_rad in the shader): a pixel is drawn when its centre is inside (the GPU
   blends the edge pixels; here they are in or out). */
static int in_mask(const struct gpu_tex_draw *d, int x, int y)
{
	const struct rect *m = &d->mask;
	float px = (float)x + 0.5f, py = (float)y + 0.5f;
	if (px < m->x || py < m->y || px > m->x + m->w || py > m->y + m->h) return 0;
	int rad[4] = { d->rad_tl, d->rad_tr, d->rad_br, d->rad_bl };
	float cx[4] = { m->x + rad[0], m->x + m->w - rad[1], m->x + m->w - rad[2], m->x + rad[3] };
	float cy[4] = { m->y + rad[0], m->y + rad[1], m->y + m->h - rad[2], m->y + m->h - rad[3] };
	for (int k = 0; k < 4; k++) {
		if (rad[k] <= 0) continue;
		int left = k == 0 || k == 3, top = k < 2;
		if ((left ? px < cx[k] : px > cx[k]) && (top ? py < cy[k] : py > cy[k])) {
			float dx = px - cx[k], dy = py - cy[k];
			if (dx * dx + dy * dy > (float)rad[k] * rad[k]) return 0;
		}
	}
	return 1;
}

void gpu_draw_tex(struct gpu *g, const struct gpu_tex_draw *d)
{
	(void)g;
	if (!hh_rcanvas || !d->tex || d->tex >= MAXTEX || !tex_pix[d->tex] || d->dst.w <= 0 || d->dst.h <= 0) return;
	int tw = tex_w[d->tex], th = tex_h[d->tex];
	struct rect clip = pic_on ? (struct rect){ -100000, -100000, 200000, 200000 } : hh_clip;   /* (a picture has no clip: gpu.c) */
	for (int y = d->dst.y; y < d->dst.y + d->dst.h; y++) {
		int cy = y - pic_oy;                                  /* where it lands in the picture drawn into */
		if (cy < 0 || cy >= hh_rh) continue;
		float v = d->v0 + ((float)(y - d->dst.y) + 0.5f) / (float)d->dst.h * (d->v1 - d->v0);
		int ty = (int)floorf(v * (float)th);
		if (ty < 0) ty = 0;
		if (ty >= th) ty = th - 1;
		if (y < clip.y || y >= clip.y + clip.h) continue;
		for (int x = d->dst.x; x < d->dst.x + d->dst.w; x++) {
			int cx = x - pic_ox;
			if (cx < 0 || cx >= hh_rw || x < clip.x || x >= clip.x + clip.w) continue;
			if (d->mask.w > 0 && !in_mask(d, x, y)) continue;
			float u = d->u0 + ((float)(x - d->dst.x) + 0.5f) / (float)d->dst.w * (d->u1 - d->u0);
			int tx = (int)floorf(u * (float)tw);
			if (tx < 0) tx = 0;
			if (tx >= tw) tx = tw - 1;
			hh_rcanvas[(size_t)cy * hh_rw + cx] = tex_pix[d->tex][(size_t)ty * tw + tx] | 0xff000000u;
		}
	}
}

/* Plain boxes (gpu_fill, gpu_rrect) are drawn into "rshot" too (2026-12-15, the look redesign: the window buttons are round
   dots vcomp draws over an app's corner), opaque, with round corners cut like a picture's (in or out per pixel). */
static void solid(struct rect r, uint32_t c, int tl, int tr, int br, int bl)
{
	if (!hh_rcanvas || r.w <= 0 || r.h <= 0) return;
	struct gpu_tex_draw m = { .mask = r, .rad_tl = tl, .rad_tr = tr, .rad_br = br, .rad_bl = bl };
	struct rect clip = pic_on ? (struct rect){ -100000, -100000, 200000, 200000 } : hh_clip;
	for (int y = r.y; y < r.y + r.h; y++) {
		int cy = y - pic_oy;
		if (cy < 0 || cy >= hh_rh || y < clip.y || y >= clip.y + clip.h) continue;
		for (int x = r.x; x < r.x + r.w; x++) {
			int cx = x - pic_ox;
			if (cx < 0 || cx >= hh_rw || x < clip.x || x >= clip.x + clip.w || !in_mask(&m, x, y)) continue;
			hh_rcanvas[(size_t)cy * hh_rw + cx] = c | 0xff000000u;
		}
	}
}
void gpu_fill(struct gpu *g, struct rect r, uint32_t c, float a) { (void)g; (void)a; solid(r, c, 0, 0, 0, 0); }
struct gpu *hh_gpu(struct srv *s, int w, int h) { static struct gpu fake; (void)s; (void)w; (void)h; return &fake; }
int hh_real_shot(const char *file) { (void)file; return 0; }
void hh_real_damage(struct rect r) { (void)r; }
void hh_real_frame(void) {}
void gpu_shadow(struct gpu *g, struct rect w, int d, int r, int m, float a) { (void)g; (void)w; (void)d; (void)r; (void)m; (void)a; }
void gpu_rim(struct gpu *g, struct rect w, int r, float a) { (void)g; (void)w; (void)r; (void)a; }
void gpu_rrect(struct gpu *g, struct rect r, uint32_t c, float a, int t, int u, int b, int l) { (void)g; (void)a; solid(r, c, t, u, b, l); }

/* The headless scene tests use a flat backdrop. The real filter is tested with EGL. */
void gpu_backdrop(struct gpu *g, struct rect panel, int radius, int scale, float alpha)
{
	(void)g; (void)panel; (void)radius; (void)scale; (void)alpha;
}
