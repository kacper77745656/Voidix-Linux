#ifndef VCOMP_WP_PALETTE_H
#define VCOMP_WP_PALETTE_H

#include <stddef.h>
#include <stdint.h>

enum { WP_PALETTE_WIDTH = 256, WP_PALETTE_LIMIT = 4096 };

/* Pack exact RGB colours as two index bytes per pixel. Zero means the palette did not fit. */
unsigned wp_palette(const uint32_t *pixels, size_t count, uint8_t *index, uint32_t *palette);

#endif
