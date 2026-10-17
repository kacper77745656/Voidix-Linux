/* Draws some lines with vcomp's text code into a PPM file, to look at the letters (a developer tool, not part of the bench).
   Build: gcc -I desktop/vcomp $(pkg-config --cflags freetype2 harfbuzz) tests/wl/texttest.c desktop/vcomp/text.c desktop/vcomp/draw.c -lharfbuzz -lfreetype -lm
   Usage: texttest FONTDIR OUT.ppm */
#include "text.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	struct text *t = text_open(argv[1]);
	if (!t) return 1;
	struct canvas c = { 900, 360, NULL };
	c.pix = malloc((size_t)c.w * c.h * 4);
	for (int i = 0; i < c.w * c.h; i++) c.pix[i] = 0x151e30;
	struct rect all = { 0, 0, c.w, c.h };
	int y = 40;
	const char *lines[] = { "Voidix Terminal - Text Editor", "AVATAR Type Waves Yoyo 0123456789", "A very long window title that must be cut with an ellipsis at the end of the line" };
	for (int i = 0; i < 3; i++) {
		int w = text_draw(t, &c, TEXT_SEMIBOLD, 26, 24, y, lines[i], 0xe8eaf0, all, i == 2 ? 600 : 800);
		printf("semibold line %d: %d px (measured %d)\n", i, w, text_width(t, TEXT_SEMIBOLD, 26, lines[i]));
		y += 50;
	}
	y += 10;
	text_draw(t, &c, TEXT_REGULAR, 28, 24, y, "Regular 14 px body text, hello world", 0xe8eaf0, all, 800); y += 50;
	text_draw(t, &c, TEXT_REGULAR, 24, 24, y, "Secondary 12 px text 8c93a3 \xc3\xa9\xc3\xa8\xc3\xb1 \xe2\x80\x94 \xe4\xb8\xad", 0x8c93a3, all, 800);
	printf("baseline in 64 box: %d\n", text_baseline(t, TEXT_SEMIBOLD, 26, 64));
	FILE *f = fopen(argv[2], "wb");
	fprintf(f, "P6\n%d %d\n255\n", c.w, c.h);
	for (int i = 0; i < c.w * c.h; i++) { fputc(c.pix[i] >> 16, f); fputc(c.pix[i] >> 8, f); fputc(c.pix[i], f); }
	fclose(f);
	text_close(t);
	return 0;
}
