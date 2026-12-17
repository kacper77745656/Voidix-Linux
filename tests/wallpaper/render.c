#include "look.h"
#include "draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wp_palette.h"

static void ppm(const char *path, const uint32_t *pix, int w, int h)
{
	FILE *f = fopen(path, "wb");
	if (!f) { perror(path); exit(1); }
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for (int i = 0; i < w * h; i++) { uint32_t p = pix[i]; fputc((p >> 16) & 255, f); fputc((p >> 8) & 255, f); fputc(p & 255, f); }
	fclose(f);
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	int W = argc > 3 ? atoi(argv[2]) : 2880, H = argc > 3 ? atoi(argv[3]) : 1800;
	char p[512];
	for (int index = 0; index < WP_COUNT; index++) {
		int width, height;
		snprintf(p, sizeof p, "%s/%s.thumb", argv[1], look_wallpapers[index].id);
		uint32_t *small = look_picture_read(p, &width, &height);
		if (!small || width != 304 || height != 190) return 1;
		free(small);
		snprintf(p, sizeof p, "%s/%s", argv[1], look_wallpapers[index].id);
		uint32_t *pixels = look_picture_read(p, &width, &height);
		const char *id = look_wallpapers[index].id;
		int slant = !strcmp(id, "slant"), smoke = !strcmp(id, "smoke");
		if (!pixels || width < (slant ? 720 : 1440) || height < (slant ? 450 : 900)) return 1;
		if (smoke && (width != 2880 || height != 1800)) return 1;
		size_t count = (size_t)width * height;
		uint64_t sum = 0;
		int peak = 0;
		for (size_t i = 0; i < count; i++) {
			int value = (pixels[i] >> 8) & 255;
			sum += value;
			if (value > peak) peak = value;
		}
		printf("%s %dx%d, mean green %.1f, peak %d\n", id, width, height, (double)sum / count, peak);
		if (sum > 20 * count || peak < 12 || (smoke && peak < 70)) return 1;
		if (smoke || slant) {
			uint32_t palette[WP_PALETTE_LIMIT];
			uint8_t *indices = malloc(2 * count);
			if (!indices || !wp_palette(pixels, count, indices, palette)) return 1;
			free(indices);
		}
		int fit_w, fit_h;
		uint32_t *scene = draw_fill_picture(pixels, width, height, W, H, &fit_w, &fit_h);
		free(pixels);
		if (!scene || fit_w < 1 || fit_h < 1 || abs(fit_w * H - fit_h * W) > W + H) return 1;
		snprintf(p, sizeof p, "%s/wp%d-small.ppm", argv[1], index);
		ppm(p, scene, fit_w, fit_h);
		free(scene);
	}
	/* a 4000 x 3000 test picture (4:3, wider marks at the edges) fitted to the screen */
	int pw = 4000, ph = 3000;
	uint32_t *pic = malloc((size_t)pw * ph * 4);
	for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) pic[(size_t)y * pw + x] = y < 100 ? 0xff0000 : y >= ph - 100 ? 0x00ff00 : x < 100 ? 0x0000ff : RGB(x * 255 / pw, y * 255 / ph, 128);
	int ow, oh;
	uint32_t *fit = draw_fill_picture(pic, pw, ph, W, H, &ow, &oh);
	printf("fill %dx%d -> %dx%d for %dx%d\n", pw, ph, ow, oh, W, H);
	snprintf(p, sizeof p, "%s/fill.ppm", argv[1]);
	ppm(p, fit, ow, oh);
	return 0;
}
