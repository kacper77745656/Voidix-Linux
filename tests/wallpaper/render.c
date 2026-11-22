/* (2026-11-22) Draws the built-in wallpapers the way the compositor makes them (smaller than the screen by draw_wallpaper_div(),
   stretched by the GPU), as PPM files, for looking at them and for tests/wallpaper/run.sh. Also fits a test picture with
   draw_fill_picture. Usage: render OUTDIR [W H] */
#include "draw.h"
#include <stdio.h>
#include <stdlib.h>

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
	for (int k = 0; k < WP_COUNT; k++) {
		int dv = draw_wallpaper_div(k);
		struct canvas c = { (W + dv - 1) / dv, (H + dv - 1) / dv, NULL };
		c.pix = calloc((size_t)c.w * c.h, 4);
		draw_wallpaper(&c, k, W, H);
		snprintf(p, sizeof p, "%s/wp%d-small.ppm", argv[1], k);
		ppm(p, c.pix, c.w, c.h);
		free(c.pix);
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
