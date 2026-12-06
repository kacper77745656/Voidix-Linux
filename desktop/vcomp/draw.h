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
/* The desktop background (the mock-up's dark blue-to-black slant), sampled coarsely into a small picture, for the GPU to
   stretch over a screen of full_w x full_h. */
void draw_background_small(struct canvas *c, int full_w, int full_h);
/* The wallpapers (maintainer, 2026-11-22): the slant above (the default), Smoke (one wide band) and Night (navy with an
   accent-blue glow), his choices after seven dark minimal ones made that day, redrawn sharp (the four "waves" of the morning
   are gone too). Drawn into c, whose pixels stand for points spread evenly over a screen of full_w x full_h (c may be
   smaller: draw_wallpaper_div() says how much smaller vcomp makes it before the GPU stretches it). Also used by Settings for
   the small previews. */
enum { WP_SLANT, WP_SMOKE, WP_NIGHT, WP_COUNT };
void draw_wallpaper(struct canvas *c, int kind, int full_w, int full_h);
int draw_wallpaper_div(int kind);                 /* how much smaller than the screen to draw it (then stretched smoothly) */
/* A picture (0x00RRGGBB, pw x ph) made to fill a screen of sw x sh: the middle part with the screen's shape is cut out
   ("Fill", maintainer choice), then made smaller if it is bigger than the screen (averaging). The result is at most sw x sh;
   NULL if out of memory. *ow, *oh: its size. */
uint32_t *draw_fill_picture(const uint32_t *pix, int pw, int ph, int sw, int sh, int *ow, int *oh);
/* draw_fill_picture would give the picture as it is (it already has the screen's shape and is not larger). */
int draw_fill_is_same(int pw, int ph, int sw, int sh);
/* Put a sprite with its hot spot at (x, y), only inside `clip`. */
void draw_sprite(struct canvas *c, const struct sprite *s, int x, int y, struct rect clip);
/* Put `rgb` over what is there with `alpha` (0 to 255). */
static inline uint32_t draw_mix(uint32_t dst, uint32_t rgb, unsigned alpha)
{
	if (alpha >= 255) return rgb;
	if (!alpha) return dst;
	uint32_t out = 0;
	for (int sh = 0; sh <= 16; sh += 8)
		out |= ((((dst >> sh) & 255) * (255 - alpha) + ((rgb >> sh) & 255) * alpha + 127) / 255) << sh;
	return out;
}
/* A rectangle with rounded corners (radii in pixels, top left, top right, bottom right, bottom left),
   smooth edges, only inside `clip`. */
void draw_fill_rrect(struct canvas *c, struct rect r, uint32_t rgb, int tl, int tr, int br, int bl, struct rect clip);
/* Only the frame of a rounded rectangle: strips `border` wide along the edges, and the whole of each
   rounded corner (the inside of the frame is drawn over it afterwards). */
void draw_ring(struct canvas *c, struct rect r, int border, int radius, uint32_t rgb, struct rect clip);
/* How much of the pixel (ii, jj) of a rounded corner's R x R box is inside the corner (0 to 255);
   ii and jj count from the outer corner of the box. */
unsigned draw_corner_alpha(int ii, int jj, int R);
/* A smooth line of the given thickness (pixels), only inside `clip`. */
void draw_line_aa(struct canvas *c, float x0, float y0, float x1, float y1, float thick, uint32_t rgb, struct rect clip);
/* Debug text in the 16 x 32 Spleen font; returns the width drawn. */
int draw_text16(struct canvas *c, int x, int y, const char *utf8, uint32_t fg, uint32_t bg);

/* The mouse pointer: an arrow, white with a dark outline, drawn at
   `scale` times its logical size (tip at the hot spot). */
void sprite_arrow(struct sprite *s, int scale);
/* Pointer shapes: the arrow, and the double arrows shown over a window's edges (hot spot in the middle). */
enum { CUR_ARROW, CUR_EW, CUR_NS, CUR_NWSE, CUR_NESW, CUR_COUNT };
void sprite_cursor(struct sprite *s, int scale, int kind);
void sprite_free(struct sprite *s);

#endif
