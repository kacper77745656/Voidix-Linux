/* Spleen 16x32 bitmap font (approved upstream font, BSD 2-clause). */
#ifndef VOIDIX_FONT_H
#define VOIDIX_FONT_H
#include <stdint.h>

#define FONT_W 16
#define FONT_H 32

extern const unsigned font_count;
extern const uint32_t font_codepoints[];
extern const uint16_t font_bitmaps[][32];

/* Rows of the glyph for a code point (32 rows of 16 pixels), or the
   glyph for '?' when the font has none. */
const uint16_t *font_glyph(uint32_t cp);

#endif
