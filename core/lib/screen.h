/* Drawing straight onto the display through the kernel's DRM interface
   (a "dumb buffer": plain memory the display shows). Shared by vunlock
   (password screen) and vterm (terminal). */
#ifndef VOIDIX_SCREEN_H
#define VOIDIX_SCREEN_H
#include <stdint.h>
#include <drm/drm_mode.h>

struct screen {
	int fd;
	char driver[32];           /* e.g. "simpledrm" (firmware screen), "xe" */
	char path[32];             /* /dev/dri/cardN */
	uint32_t width, height;    /* pixels */
	uint32_t pitch;            /* bytes per row of the mapped buffer */
	uint32_t *map;             /* the displayed buffer (write only: reads are slow) */
	uint64_t map_size;
	uint32_t *pix;             /* our copy, width*height pixels; we draw here */
	uint32_t fb_id, handle, crtc_id, conn_id;
	struct drm_mode_modeinfo mode;
	int dx0, dy0, dx1, dy1;    /* damaged area not yet shown (dx1 == 0: none) */
};

/* Colours are 0xRRGGBB. */
#define RGB(r, g, b) (((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

/* Open the best display: a real GPU driver if one is ready, otherwise the
   firmware's screen (simpledrm). Waits up to wait_ms for any display.
   Returns 0 on success. */
int screen_open(struct screen *s, int wait_ms);
/* Release the display. keep_image != 0 leaves the last picture on screen
   for the next program (DRM "close framebuffer" instead of "remove"). */
void screen_close(struct screen *s, int keep_image);
/* 1 if a real GPU display (not simpledrm) has appeared since we opened the
   firmware screen, so the caller should reopen and redraw. */
int screen_upgrade_ready(const struct screen *s);

void screen_damage(struct screen *s, int x, int y, int w, int h);
/* Show the damaged area. Returns -1 if the display went away (e.g. the
   firmware screen was replaced by the GPU driver). */
int screen_flush(struct screen *s);

void fill_rect(struct screen *s, int x, int y, int w, int h, uint32_t c);
void fill_circle(struct screen *s, int cx, int cy, int r, uint32_t c);
/* Draw one 16x32 glyph; bg == NO_BG leaves the background as it is.
   bold: drawn twice, one pixel apart. */
#define NO_BG 0xff000000u
void draw_glyph(struct screen *s, int x, int y, uint32_t cp, uint32_t fg, uint32_t bg, int bold);
/* Draw UTF-8 text; returns the width in pixels. */
int draw_text(struct screen *s, int x, int y, const char *utf8, uint32_t fg, uint32_t bg);
int text_width(const char *utf8);
void draw_unlock(struct screen *screen, const char *input, unsigned length, int busy, int caps,
                 const char *message, int offset, int full);
/* Decode one UTF-8 character; returns bytes used (at least 1). */
int utf8_decode(const char *p, uint32_t *cp);

#endif
