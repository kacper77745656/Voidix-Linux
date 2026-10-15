/* Drawing the terminal on a screen (see render.c). */
#ifndef VOIDIX_RENDER_H
#define VOIDIX_RENDER_H
#include "screen.h"
#include "term.h"

/* Draw changed rows (all = everything). old_cx/old_cy: where the cursor
   was drawn last time (updated). Does not flush. */
void render_term(struct screen *scr, struct term *t, int ox, int oy, int all, int *old_cx, int *old_cy);

#endif
