/* (2026-11-22) Runs our JPEG reader (desktop/vkit/vk_jpeg.c) on a file: writes the picture as PPM, or prints why it was
   refused. Usage: jpegtool IN.jpg OUT.ppm  (exit 0: decoded, 3: refused with a reason, other: trouble) */
#include "vk.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
	if (argc != 3) return 2;
	FILE *f = fopen(argv[1], "rb");
	if (!f) return 2;
	static uint8_t buf[64 << 20];
	size_t n = fread(buf, 1, sizeof buf, f);
	fclose(f);
	char err[160] = "";
	struct vk_image *im = vk_jpeg_decode(buf, n, 8192, err, sizeof err);
	if (!im) { printf("refused: %s\n", err); return 3; }
	FILE *o = fopen(argv[2], "wb");
	fprintf(o, "P6\n%d %d\n255\n", im->w, im->h);
	for (long i = 0; i < (long)im->w * im->h; i++) { uint32_t p = im->pix[i]; fputc((p >> 16) & 255, o); fputc((p >> 8) & 255, o); fputc(p & 255, o); }
	fclose(o);
	printf("decoded %dx%d\n", im->w, im->h);
	free(im->pix);
	free(im);
	return 0;
}
