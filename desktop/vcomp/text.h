/* Text for the compositor's own drawing (title bars and the Alt+Tab list):
   HarfBuzz places the letters, FreeType draws them, the font is Inter
   (Regular and SemiBold) from /usr/share/fonts/inter. Only these two font
   files are ever loaded, so no app-supplied font data reaches this code;
   an app only supplies the words, which are shaped with our font. */
#ifndef VCOMP_TEXT_H
#define VCOMP_TEXT_H
#include "draw.h"

enum { TEXT_REGULAR, TEXT_SEMIBOLD };

struct text;

/* Load the two font files from `font_dir`. NULL if they cannot be loaded. */
struct text *text_open(const char *font_dir);
void text_close(struct text *t);

/* Width of the line in pixels at the given pixel size (physical pixels, not logical). */
int text_width(struct text *t, int weight, int px, const char *utf8);
/* Where the baseline goes to centre one line of text in a box `box_h` pixels high (offset from the box top). */
int text_baseline(struct text *t, int weight, int px, int box_h);
/* Draw one line with its baseline at `baseline` and its left end at `x`, in colour `rgb`, only inside `clip`.
   If the line is wider than `maxw` pixels it is cut and ends in "…". Returns the width drawn. */
int text_draw(struct text *t, struct canvas *c, int weight, int px, int x, int baseline, const char *utf8,
              uint32_t rgb, struct rect clip, int maxw);

/* The same into a picture with transparency: `pix` holds premultiplied 0xAARRGGBB pixels, `w` x `h` of them, and
   `argb` is the letters' colour with its alpha (not premultiplied). Used by the shell (vshell, through vkit). */
int text_draw_argb(struct text *t, uint32_t *pix, int w, int h, int weight, int px, int x, int baseline, const char *utf8,
                   uint32_t argb, struct rect clip, int maxw);

/* For drawing the letters on the GPU (gpu_text.c): the same line as text_draw, but only worked out. */
#define TEXT_MAX_GLYPHS 513
struct text_pos { uint32_t id; int x, y; };     /* a glyph and where its origin goes (x: left, y: baseline) */
/* Place the letters of one line like text_draw does (same cutting with "…" when it is wider than `maxw`). Fills `out` (at
   most `max` records, TEXT_MAX_GLYPHS are enough), `*width` is the width of the line. Returns how many glyphs. */
unsigned text_layout(struct text *t, int weight, int px, int x, int baseline, const char *utf8, int maxw,
                     struct text_pos *out, unsigned max, int *width);
/* The picture of one glyph: `w` x `h` coverage values (0 to 255, rows without padding; NULL for a glyph with no picture, such
   as a space). The glyph is drawn with its top at `top` pixels above the baseline and its left edge `left` pixels right of
   its origin. The memory belongs to the text code and stays valid only until the next call. */
const uint8_t *text_glyph_bitmap(struct text *t, int weight, int px, uint32_t id, int *w, int *h, int *left, int *top);

#endif
