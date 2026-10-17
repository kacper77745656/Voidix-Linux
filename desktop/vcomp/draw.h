/* Drawing in the shadow picture (ordinary memory, 0x00RRGGBB pixels). */
#ifndef VCOMP_DRAW_H
#define VCOMP_DRAW_H
#include <stdint.h>
#include "region.h"

struct canvas { int w, h; uint32_t *pix; };

/* A picture with transparency: 0xAARRGGBB, not premultiplied. */
struct sprite { int w, h; uint32_t *argb; int hot_x, hot_y; };

#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

void draw_fill(struct canvas *c, struct rect r, uint32_t rgb);
/* The desktop background (the mock-up's dark blue-to-black slant) inside r. */
void draw_background(struct canvas *c, struct rect r);
/* Put a sprite with its hot spot at (x, y), only inside `clip`. */
void draw_sprite(struct canvas *c, const struct sprite *s, int x, int y, struct rect clip);
/* Debug text in the 16 x 32 Spleen font; returns the width drawn. */
int draw_text16(struct canvas *c, int x, int y, const char *utf8, uint32_t fg, uint32_t bg);

/* The mouse pointer: an arrow, white with a dark outline, drawn at
   `scale` times its logical size (tip at the hot spot). */
void sprite_arrow(struct sprite *s, int scale);
void sprite_free(struct sprite *s);

#endif
