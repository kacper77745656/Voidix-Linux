/* Letters on the GPU: see gpu_text.c. */
#ifndef VCOMP_GPU_TEXT_H
#define VCOMP_GPU_TEXT_H
#include "gpu.h"
#include "text.h"

/* Draw one line of text like text_draw (text.h) does: its left end at `x`, its baseline at `baseline`, letters in colour `rgb`
   (0xRRGGBB) with `alpha` (0 to 1), nothing outside `clip`, cut with "…" when wider than `maxw`. Returns the width of the line. */
int gpu_text(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const char *utf8, uint32_t rgb, float alpha,
             struct rect clip, int maxw);
/* Draw glyphs laid out before (text_layout with x and baseline 0) with their origin at x, baseline: a line that seldom changes
   (a window's title) is laid out once, not every frame (desktop review item 7, 2026-12-06). */
void gpu_text_pos(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const struct text_pos *pos, unsigned n,
                  uint32_t rgb, float alpha, struct rect clip);

#endif
