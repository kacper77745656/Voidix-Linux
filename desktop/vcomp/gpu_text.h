/* Letters on the GPU: see gpu_text.c. */
#ifndef VCOMP_GPU_TEXT_H
#define VCOMP_GPU_TEXT_H
#include "gpu.h"
#include "text.h"

/* Draw one line of text like text_draw (text.h) does: its left end at `x`, its baseline at `baseline`, letters in colour `rgb`
   (0xRRGGBB) with `alpha` (0 to 1), nothing outside `clip`, cut with "…" when wider than `maxw`. Returns the width of the line. */
int gpu_text(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const char *utf8, uint32_t rgb, float alpha,
             struct rect clip, int maxw);

#endif
