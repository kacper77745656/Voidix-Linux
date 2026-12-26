#ifndef VCOMP_WP_PALETTE_H
#define VCOMP_WP_PALETTE_H

#include <stddef.h>
#include <stdint.h>

enum { WP_PALETTE_WIDTH = 256, WP_PALETTE_LIMIT = 4096 };

/* Pack exact RGB colours as two index bytes per pixel. Zero means the palette did not fit. */
unsigned wp_palette(const uint32_t *pixels, size_t count, uint8_t *index, uint32_t *palette);

/* A picture packed that way (colors 0: not packed, the picture itself is used). */
struct wp_index { uint8_t *index; unsigned colors; uint32_t palette[WP_PALETTE_LIMIT]; };

#endif
