/* Test helper: feed bytes (stdin) through vterm's terminal model and print
   the resulting screen as text; optionally render it like vterm does into
   a PPM image. Usage: term-dump COLS ROWS [out.ppm] < bytes */
#include "render.h"
#include "font.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void put_utf8(uint32_t c)
{
	if (c < 0x80) putchar(c);
	else if (c < 0x800) { putchar(0xc0 | (c >> 6)); putchar(0x80 | (c & 63)); }
	else { putchar(0xe0 | (c >> 12)); putchar(0x80 | ((c >> 6) & 63)); putchar(0x80 | (c & 63)); }
}

int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	struct term t;
	term_init(&t, atoi(argv[1]), atoi(argv[2]), 100);
	static char buf[1 << 16];
	size_t n;
	while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) term_write(&t, buf, n);
	for (int y = 0; y < t.rows; y++) {
		const struct cell *row = term_row(&t, y);
		int last = t.cols - 1;
		while (last >= 0 && (row[last].ch == ' ' || !row[last].ch)) last--;
		for (int x = 0; x <= last; x++) put_utf8(row[x].ch ? row[x].ch : ' ');
		putchar('\n');
	}
	printf("cursor %d %d\n", t.x, t.y);
	if (argc > 3) {
		struct screen s = { 0 };
		s.width = t.cols * FONT_W;
		s.height = t.rows * FONT_H;
		s.pix = calloc((size_t)s.width * s.height, 4);
		int cx = -1, cy = -1;
		render_term(&s, &t, 0, 0, 1, &cx, &cy);
		FILE *f = fopen(argv[3], "wb");
		fprintf(f, "P6\n%u %u\n255\n", s.width, s.height);
		for (size_t i = 0; i < (size_t)s.width * s.height; i++) {
			uint32_t p = s.pix[i];
			fputc(p >> 16, f); fputc((p >> 8) & 255, f); fputc(p & 255, f);
		}
		fclose(f);
	}
	return 0;
}
