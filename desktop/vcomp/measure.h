/* TEMPORARY measuring (2026-11-22): see measure.c. Remove with it once the windowed Terminal GPU cost is fixed. */
#ifndef VCOMP_MEASURE_H
#define VCOMP_MEASURE_H
void measure_note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void measure_frame(int clip_w, int clip_h, int screen_w, int screen_h, int covered, double paint_ms);
void measure_gpu_begin(void);
void measure_gpu_end(void);
void measure_tick(void);
#endif
