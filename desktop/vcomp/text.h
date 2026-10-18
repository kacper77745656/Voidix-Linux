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

#endif
