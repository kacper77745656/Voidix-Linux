#include "look.h"
#include "vk.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Made once at package build time. Round neighbouring pixels up or down
   instead of drawing visible bands in the darkest parts of a gradient. */
static uint32_t shade(int x, int y, float red, float green, float blue)
{
	uint32_t hash = (uint32_t)x * 0x9e3779b9u + (uint32_t)y * 0x85ebca6bu;
	hash = (hash ^ (hash >> 16)) * 0x7feb352du;
	float d = (hash >> 16) / 65536.f;
	return 0xff000000u | ((uint32_t)(red + d) << 16) | ((uint32_t)(green + d) << 8) | (uint32_t)(blue + d);
}

static void slant(struct vk_image *im)
{
	for (int y = 0; y < im->h; y++) for (int x = 0; x < im->w; x++) {
		float t = 1 - .37f * x / im->w - .63f * y / im->h;
		float v = t * t * (1.5f - .5f * t);
		im->pix[y * im->w + x] = shade(x, y, 11 * v, 17 * v, 29 * v);
	}
}

enum { SMOKE_HEIGHT = 1800 };

static float bell(float x) { return expf(-x * x); }

/* A fine filament and a much softer trace of light around it. Vary
   the spread along the sweep so the threads turn over at different points. */
static void smoke(struct vk_image *im)
{
	for (int x = 0; x < im->w; x++) {
		float u = (x + .5f) / im->w;
		float light[SMOKE_HEIGHT] = { 0 };
		for (int i = 0; i < 26; i++) {
			float t = i / 25.f;
			float mid = .53f + .092f * sinf(6.6f * u + .42f) - .045f * sinf(11 * u - .5f);
			float spread = .15f * cosf(5 * u + .75f) + .04f * sinf(9 * u);
			float cy = im->h * (mid + (2 * t - 1) * spread + .052f * sinf(7 * u + 3.7f * t));
			float strength = (.09f + .30f * bell((u - .21f - .61f * t) * 3.4f)) * (.78f + .22f * cosf(i * 1.8f));
			float width = .95f + .35f * sinf(i * .47f + 5 * u);
			for (int y = (int)cy - 55; y <= (int)cy + 55; y++) {
				if (y < 0 || y >= im->h) continue;
				float d = y + .5f - cy;
				light[y] += strength * (bell(d / width) + .065f * bell(d / 16));
			}
		}
		for (int y = 0; y < im->h; y++) {
			float a = light[y] / (1 + light[y]);
			im->pix[y * im->w + x] = shade(x, y, 3 + 167 * a, 4 + 193 * a, 6 + 224 * a);
		}
	}
}

static struct vk_image *artwork(const char *id)
{
	int lines = !strcmp(id, "smoke");
	if (!lines && strcmp(id, "slant")) {
		char path[512], error[160];
		snprintf(path, sizeof path, "wallpapers/%s.png", id);
		struct vk_image *im = vk_png_load(path, error, sizeof error);
		if (!im) fprintf(stderr, "%s: %s\n", path, error);
		return im;
	}
	struct vk_image *im = calloc(1, sizeof *im);
	if (!im) return NULL;
	im->w = lines ? 2880 : 720;
	im->h = lines ? SMOKE_HEIGHT : 450;
	im->pix = malloc((size_t)im->w * im->h * sizeof *im->pix);
	if (!im->pix) { free(im); return NULL; }
	if (lines) smoke(im);
	else slant(im);
	return im;
}

int main(int argc, char **argv)
{
	if (argc != 2) return 1;
	for (int index = 0; index < WP_COUNT; index++) {
		const char *id = look_wallpapers[index].id;
		char path[512];
		struct vk_image *image = artwork(id);
		if (!image) return 1;
		struct vk_image *small = vk_image_scaled(image, 304, 190);
		snprintf(path, sizeof path, "%s/%s.thumb", argv[1], id);
		if (!small || look_picture_write(path, small->pix, small->w, small->h)) return 1;
		vk_image_free(small);
		snprintf(path, sizeof path, "%s/%s", argv[1], id);
		if (look_picture_write(path, image->pix, image->w, image->h)) return 1;
		vk_image_free(image);
	}
	return 0;
}
