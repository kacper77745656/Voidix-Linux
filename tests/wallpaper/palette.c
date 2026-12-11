#include "draw.h"
#include "wp_palette.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

int main(void)
{
	struct canvas c = { 2880, 1800, NULL };
	size_t count = (size_t)c.w * c.h;
	c.pix = calloc(count, sizeof *c.pix);
	uint8_t *indices = malloc(count * 2);
	uint32_t palette[WP_PALETTE_LIMIT];
	assert(c.pix && indices);
	for (int kind = WP_SMOKE; kind <= WP_NIGHT; kind++) {
		draw_wallpaper(&c, kind, c.w, c.h);
		unsigned colors = wp_palette(c.pix, count, indices, palette);
		assert(colors && colors < WP_PALETTE_LIMIT);
		for (size_t i = 0; i < count; i++) {
			unsigned index = indices[2 * i] + 256u * indices[2 * i + 1];
			assert(index < colors && palette[index] == (c.pix[i] & 0xffffff));
		}
		printf("%s: %u colours, %zu bytes of texels (was %zu), exact round trip\n",
		       kind == WP_SMOKE ? "Smoke" : "Night", colors,
		       count * 2 + ((colors + 255) / 256) * 1024, count * 4);
	}
	for (unsigned i = 0; i <= WP_PALETTE_LIMIT; i++) c.pix[i] = i;
	assert(wp_palette(c.pix, WP_PALETTE_LIMIT + 1, indices, palette) == 0);
	free(indices);
	free(c.pix);
	return 0;
}
