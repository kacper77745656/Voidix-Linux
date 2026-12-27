/* Pictures put into a canvas, as they are or made bigger or smaller, see vk.h. For a change of size each axis is done by itself: first the rows of the source that are needed, each
   made as wide as the result, then every row of the result from the few of those around it. For each place on an axis there
   is a list of source pixels and how much each counts (struct axis). Works on premultiplied pixels, in floating point, the
   four channels of a pixel side by side. */
#include "vk.h"
#include "vk_page.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void vk_image_free(struct vk_image *im)
{
	if (!im) return;
	free(im->pix);
	free(im);
}

void vk_image_draw(struct vk_canvas *c, const struct vk_image *im, int x, int y)
{
	if (!im) return;
	struct vk_canvas src = { im->w, im->h, im->pix, 0 };
	if (c->page) {
		if (!im->number) ((struct vk_image *)im)->number = vk_number(10, im->pix, (size_t)im->w * (size_t)im->h * 4) | 1;
		if (vk_note(c, im->number, (struct vk_clip){ x, y, x + im->w, y + im->h }, (struct vk_clip){ 0 }, 0)) return;
	}
	vk_blit_put(c, &src, x, y);
}

/* ---- bigger and smaller ---- */

typedef float v4 __attribute__((vector_size(16)));
typedef float v8 __attribute__((vector_size(32), may_alias));
typedef uint8_t b4 __attribute__((vector_size(4), aligned(4), may_alias));
typedef int i4 __attribute__((vector_size(16)));

struct axis {
	int n, k;              /* places, and source pixels for each */
	int *at;               /* the first of them */
	float *w;              /* n x k weights, each k together 1 */
};

static double cubic(double x, double r)      /* Catmull-Rom, r times as wide; narrower than a pixel it turns into the pixel's own square */
{
	if (r < 1) return cubic(x * 2 - 0.5, r * 2) + cubic(x * 2 + 0.5, r * 2);
	x = fabs(x / r);
	return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
}

/* Places from .. from + n - 1 of an axis on which `src` pixels become src * scale. */
static int axis_cubic(struct axis *a, int src, double scale, int from, int n)
{
	double step = 1 / scale, r = step > 16 ? 16 : step >= 0.5 ? step < 1 ? 1 : step : 1 / (fmin(scale, 128) - 1), reach = r < 1 ? 2 * r + 0.75 : 2 * r;
	a->n = n;
	a->k = (int)ceil(reach * 2) + 1;
	a->at = malloc((size_t)n * sizeof *a->at);
	a->w = malloc((size_t)n * (size_t)a->k * sizeof *a->w);
	double *w = malloc((size_t)a->k * sizeof *w);
	if (!a->at || !a->w || !w) { free(w); return -1; }
	for (int i = 0; i < n; i++) {
		double mid = (from + i + 0.5) * step - 0.5, sum = 0;
		int first = (int)ceil(mid - reach), at = first < 0 ? 0 : first > src - a->k ? src - a->k : first;
		if (at < 0) at = 0;
		float *o = a->w + (size_t)i * (size_t)a->k;
		memset(o, 0, (size_t)a->k * sizeof *o);
		for (int j = 0; j < a->k; j++) sum += w[j] = cubic(first + j - mid, r);
		for (int j = 0; j < a->k; j++) {             /* (what lies outside counts for the pixel at the edge) */
			int p = first + j < 0 ? 0 : first + j >= src ? src - 1 : first + j;
			if (w[j]) o[p - at] += (float)(w[j] / sum);
		}
		a->at[i] = at;
	}
	free(w);
	return 0;
}

/* `src` pixels become n: smaller, each new pixel the average of what it covers; bigger, a straight line between two. */
static int axis_plain(struct axis *a, int src, int n, int up)
{
	float step = (float)src / (float)n;
	a->n = n;
	a->k = up ? 2 : (int)ceilf(step) + 1;
	a->at = malloc((size_t)n * sizeof *a->at);
	a->w = calloc((size_t)n * (size_t)a->k, sizeof *a->w);
	if (!a->at || !a->w) return -1;
	for (int i = 0; i < n; i++) {
		float *w = a->w + (size_t)i * (size_t)a->k;
		if (up) {
			float f = ((float)i + 0.5f) * step - 0.5f;
			int p = (int)(f < 0 ? 0 : f);
			w[1] = f < 0 || p + 1 >= src ? 0 : f - (float)p;
			w[0] = 1 - w[1];
			a->at[i] = p;
			continue;
		}
		float from = (float)i * step, to = from + step, sum = 0;
		int p = (int)from;
		for (int j = 0; j < a->k && p + j < src && (float)(p + j) < to; j++) sum += w[j] = fminf(to, (float)(p + j) + 1) - fmaxf(from, (float)(p + j));
		for (int j = 0; j < a->k; j++) w[j] = sum > 0 ? w[j] / sum : !j;
		a->at[i] = p;
	}
	return 0;
}

static void axis_free(struct axis *a) { free(a->at); free(a->w); }

/* Row y of the source, from pixel `first` on, as wide as the result. */
static void across(const struct vk_image *im, int y, const struct axis *a, int first, int last, v4 *line, v4 *out)
{
	const uint32_t *s = im->pix + (size_t)y * (size_t)im->w;
	for (int x = first; x < last; x++) line[x - first] = __builtin_convertvector(*(const b4 *)(s + x), v4);
	int k = a->k;
	const float *w = a->w;
	for (int i = 0; i < a->n; i++, w += k) {
		const v4 *p = line + (a->at[i] - first);
		v4 sum = p[0] * w[0];
		for (int j = 1; j < k; j++) sum += p[j] * w[j];
		out[i] = sum;
	}
}

/* The picture im as the axes have it, into rows of `stride` pixels; over: put over what is there. */
static int scale(const struct vk_image *im, const struct axis *ax, const struct axis *ay, uint32_t *out, int stride, int over)
{
	int first = im->w, last = 0, w = ax->n, k = ay->k;
	for (int i = 0; i < w; i++) {
		if (ax->at[i] < first) first = ax->at[i];
		if (ax->at[i] + ax->k > last) last = ax->at[i] + ax->k;
	}
	/* (an axis with more weights than the source has pixels: the ones beyond are 0) */
	size_t room = (size_t)w + (w & 1);
	v4 *line = aligned_alloc(32, ((size_t)(last - first) * sizeof *line + 31) & ~(size_t)31), *rows = aligned_alloc(32, room * (size_t)k * sizeof *rows), *sum = aligned_alloc(32, room * sizeof *sum);
	int *have = malloc((size_t)k * sizeof *have);
	if (!line || !rows || !sum || !have) { free(line); free(rows); free(sum); free(have); return -1; }
	memset(line, 0, (size_t)(last - first) * sizeof *line);
	for (int j = 0; j < k; j++) have[j] = -1;
	int stop = last < im->w ? last : im->w;
	for (int y = 0; y < ay->n; y++) {
		const float *wy = ay->w + (size_t)y * (size_t)k;
		int begun = 0;
		for (int j = 0; j < k; j++) {
			if (wy[j] == 0) continue;
			int sy = ay->at[y] + j, slot = sy % k;
			v4 *r = rows + (size_t)slot * room;
			if (have[slot] != sy) { across(im, sy, ax, first, stop, line, r); have[slot] = sy; }
			const v8 *a = (const v8 *)r;
			v8 *s = (v8 *)sum;
			float f = wy[j];
			if (!begun) for (size_t i = 0; i < room / 2; i++) s[i] = a[i] * f;
			else for (size_t i = 0; i < room / 2; i++) s[i] += a[i] * f;
			begun = 1;
		}
		uint32_t *o = out + (size_t)y * (size_t)stride;
		for (int x = 0; x < w; x++) {
			i4 v = __builtin_convertvector(sum[x] + 0.5f, i4);
			v = v & (v > 0);                             /* 0 .. 255, and (premultiplied) no channel over the alpha */
			int al = v[3] > 255 ? 255 : v[3];
			i4 top = (i4){ al, al, al, al }, less = v < top;
			v = (v & less) | (top & ~less);
			b4 px = __builtin_convertvector(v, b4);
			uint32_t p;
			memcpy(&p, &px, 4);
			if (over && al < 255) p = al || (p & 0xffffff) ? p + vk_fade(o[x], 255 - (unsigned)al) : o[x];
			o[x] = p;
		}
	}
	free(line); free(rows); free(sum); free(have);
	return 0;
}

struct vk_image *vk_image_scaled(const struct vk_image *im, int w, int h)
{
	if (!im || w <= 0 || h <= 0 || w > 4096 || h > 4096) return NULL;
	struct vk_image *out = calloc(1, sizeof *out);
	struct axis ax = { 0 }, ay = { 0 };
	int up = w >= im->w && h >= im->h;
	if (out) *out = (struct vk_image){ .w = w, .h = h, .pix = malloc((size_t)w * (size_t)h * 4) };
	if (!out || !out->pix || axis_plain(&ax, im->w, w, up) || axis_plain(&ay, im->h, h, up) || scale(im, &ax, &ay, out->pix, w, 0)) {
		vk_image_free(out);
		out = NULL;
	}
	axis_free(&ax);
	axis_free(&ay);
	return out;
}

void vk_image_paint(struct vk_canvas *c, struct vk_image *im, int x, int y, double w, double h)
{
	int pw = w < 1 ? 1 : (int)lround(w), ph = h < 1 ? 1 : (int)lround(h);
	struct vk_clip b = { x, y, x + pw, y + ph }, k;
	if (c->page) {
		if (!im->number) im->number = vk_number(10, im->pix, (size_t)im->w * (size_t)im->h * 4) | 1;
		if (vk_note(c, vk_mix(im->number, vk_two(pw, ph)), b, (struct vk_clip){ 0 }, 0)) return;
	}
	for (int part = 0; vk_next(c, &part, b, &k);) {
		struct vk_canvas to = vk_part_of(c, k);
		if (pw == im->w && ph == im->h) {
			struct vk_canvas from = { im->w, im->h, im->pix };
			to.page = NULL;
			vk_blit_put(&to, &from, x - k.x0, y - k.y0);
			continue;
		}
		struct axis ax = { 0 }, ay = { 0 };
		if (!axis_cubic(&ax, im->w, w / im->w, k.x0 - x, k.x1 - k.x0) && !axis_cubic(&ay, im->h, h / im->h, k.y0 - y, k.y1 - k.y0))
			scale(im, &ax, &ay, to.pix, to.stride, 1);
		axis_free(&ax);
		axis_free(&ay);
	}
}
