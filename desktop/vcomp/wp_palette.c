#include "wp_palette.h"

unsigned wp_palette(const uint32_t *pixels, size_t count, uint8_t *index, uint32_t *palette)
{
	uint16_t slots[WP_PALETTE_LIMIT * 2] = { 0 };
	unsigned used = 0, mask = sizeof slots / sizeof slots[0] - 1;
	for (size_t i = 0; i < count; i++) {
		uint32_t rgb = pixels[i] & 0xffffff;
		unsigned slot = ((rgb ^ (rgb >> 11)) * 2654435761u) >> 19;
		while (slots[slot] && palette[slots[slot] - 1] != rgb) slot = (slot + 1) & mask;
		if (!slots[slot]) {
			if (used == WP_PALETTE_LIMIT) return 0;
			palette[used++] = rgb;
			slots[slot] = used;
		}
		unsigned id = slots[slot] - 1;
		index[2 * i] = id & 255;
		index[2 * i + 1] = id >> 8;
	}
	return used;
}
