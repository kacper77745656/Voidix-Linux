/* The page's place in our window (2026-11-15): a Wayland surface of its own, a child of the window's surface (a subsurface),
 * that shows the pictures the engine hands over. The compositor puts it over our window's picture at the place we say; it
 * takes no input of its own (the mouse and keys arrive at the window and mistral.c passes them on).
 * Pictures come as GPU memory (dma-bufs: what WebKit's drawing process makes; no copy anywhere) or, if the page is drawn
 * without the GPU, as plain memory.
 */
#ifndef MISTRAL_PAGESURF_H
#define MISTRAL_PAGESURF_H
#include <stdint.h>
#include <sys/types.h>
#include "vwin.h"

struct pagesurf;
struct wl_buffer;
struct ps_format { uint32_t fourcc; uint64_t modifier; };

int ps_init(struct vwin *w);                    /* 0, or -1 with the reason printed */
void ps_exit(void);
/* What the compositor takes as GPU pictures (from its linux-dmabuf feedback), and its GPU device (0 if it did not say). */
const struct ps_format *ps_formats(int *n);
dev_t ps_device(void);

/* presented: the compositor has shown the last ps_present (the engine may draw the next picture). */
struct pagesurf *ps_new(void (*presented)(void *ud), void *ud);
void ps_free(struct pagesurf *ps);
void ps_place(struct pagesurf *ps, int x, int y, int w, int h, int scale);     /* physical pixels in the window */
void ps_show(struct pagesurf *ps, int on);

/* released: the compositor is done with the buffer (it may be drawn into again). */
struct wl_buffer *ps_buffer_dmabuf(int w, int h, uint32_t fourcc, uint64_t modifier, int nplanes, const int *fds,
                                   const uint32_t *offsets, const uint32_t *strides, void (*released)(void *ud), void *ud);
struct wl_buffer *ps_buffer_shm(const void *pixels, int w, int h, int stride, void (*released)(void *ud), void *ud);
void ps_buffer_free(struct wl_buffer *b);
/* Show this picture. damage: n rectangles of x, y, w, h in the picture's pixels (n = 0: all of it). */
void ps_present(struct pagesurf *ps, struct wl_buffer *b, const int *damage, int n);

#endif
