/* vkit: the drawing code shared by vshell and, later, our own apps (milestone 7, step 6).
 *
 * Everything is drawn in software into a picture with transparency: 32-bit pixels, premultiplied 0xAARRGGBB, which is what
 * Wayland calls ARGB8888. All coordinates and sizes are PHYSICAL pixels; the callers multiply their logical numbers by the
 * screen scale. Colours given to the functions are NOT premultiplied: 0xAARRGGBB, so 0xff4a7ac4 is the accent blue.
 *
 * Shapes have smooth edges (the coverage of each edge pixel is worked out from the distance to the shape). Icons are
 * drawn from the mock-up's own path data (24 x 24 drawings, round line ends) at any size. App icons are PNG files read by
 * a small reader that accepts only plain 8-bit PNGs and refuses everything else. Text is shaped and drawn from our own Inter
 * files by our own font code (vcomp/text.c and ttf.c; HarfBuzz and FreeType before 2026-12-06).
 */
#ifndef VKIT_VK_H
#define VKIT_VK_H
#include <stdint.h>
#include <stddef.h>
#include "vk_grow.h"

/* A text that takes the memory it needs: char *t = vk_nothing (""; never NULL, never freed) to start, then vk_set(&t, fmt, ...)
   (0, or -1 with t kept if memory ran out; fmt's arguments may be t itself) and vk_unset(&t) (back to vk_nothing). */
extern char vk_nothing[1];
int vk_set(char **s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void vk_unset(char **s);

struct vk_page;
struct vk_canvas {
	int w, h;
	uint32_t *pix;                 /* premultiplied pixels, row after row */
	int stride;                    /* pixels from one row to the next; 0 means w (a picture of its own). A canvas with a
	                                  bigger stride is a part of another picture: what is drawn into it lands there, cut off
	                                  at its edges (vui's scroll areas, review 2026-11) */
	int clip_on, clip_y0, clip_y1; /* clip_on: only rows clip_y0 .. clip_y1 - 1 are drawn into, the others are left as they
	                                  are (a caret blink or a hover changes a few rows: vwin_redraw_rows, review 2026-12-06).
	                                  0 (as a canvas made with { w, h, pix } has it): all rows */
	struct vk_page *page;          /* the window's picture when it is drawn only where it changed (vk_page.h); NULL: all of it */
	int page_x, page_y, part;      /* where this canvas lies in it, and the scrolled area it is (0: none) */
};
/* Where row y of the canvas starts. */
static inline uint32_t *vk_row(const struct vk_canvas *c, int y) { return c->pix + (size_t)y * (size_t)(c->stride ? c->stride : c->w); }
/* The rows that may be drawn into: vk_top(c) .. vk_bottom(c) - 1 (code that writes pixels itself keeps to them). */
static inline int vk_top(const struct vk_canvas *c) { return c->clip_on && c->clip_y0 > 0 ? c->clip_y0 : 0; }
static inline int vk_bottom(const struct vk_canvas *c) { return c->clip_on && c->clip_y1 < c->h ? c->clip_y1 : c->h; }

#define VK_RGB(rgb) (0xff000000u | (uint32_t)(rgb))
#define VK_RGBA(rgb, a) (((uint32_t)(a) << 24) | ((uint32_t)(rgb) & 0xffffffu))

/* ---- shapes (vk_gfx.c) ------------------------------------------------------------------------------------------------ */

/* Make every pixel fully transparent. */
void vk_clear(struct vk_canvas *c);
/* Every pixel the colour `col` (opaque, 0xffRRGGBB): the background of an app's picture. */
void vk_fill(struct vk_canvas *c, uint32_t col);
/* Symmetric cubic corners for controls. */
void vk_soft_rect(struct vk_canvas *c, int x, int y, int w, int h, int r, uint32_t col);
/* A rectangle with rounded corners (radius r, 0 for square corners). The rectangle may be at fractions of a pixel. */
void vk_rrect(struct vk_canvas *c, float x, float y, float w, float h, float r, uint32_t col);
/* The same with a border `bw` wide inside the shape: the border colour first, then the fill inside it. */
void vk_rrect_border(struct vk_canvas *c, float x, float y, float w, float h, float r, float bw, uint32_t fill, uint32_t border);
void vk_soft_border(struct vk_canvas *c, float x, float y, float w, float h, float r, float bw, uint32_t fill, uint32_t border);
void vk_circle(struct vk_canvas *c, float cx, float cy, float r, uint32_t col);
/* A straight line of the given thickness with round ends. */
void vk_line(struct vk_canvas *c, float x0, float y0, float x1, float y1, float thick, uint32_t col);
/* Put a picture of 0..255 coverage values (w x h bytes) down in one colour at (x, y). */
void vk_mask(struct vk_canvas *c, const uint8_t *cov, int w, int h, int x, int y, uint32_t col);
/* One premultiplied pixel with `col` put over it, with `cov` (0..255) of its strength. */
uint32_t vk_blend(uint32_t dst, uint32_t col, unsigned cov);
/* Copy a canvas into another at (x, y), put over what is there. */
void vk_blit(struct vk_canvas *dst, const struct vk_canvas *src, int x, int y);

/* ---- icons (vk_icon.c) ------------------------------------------------------------------------------------------------ */

enum {
	VK_ICON_NONE = -1,
	VK_ICON_MINIMISE, VK_ICON_MAXIMISE, VK_ICON_CLOSE, VK_ICON_SEARCH, VK_ICON_BROWSER, VK_ICON_FILES, VK_ICON_SETTINGS,
	VK_ICON_SNIP, VK_ICON_TERMINAL, VK_ICON_TEXT, VK_ICON_LOCK, VK_ICON_SLEEP, VK_ICON_RESTART, VK_ICON_POWER, VK_ICON_HOME,
	VK_ICON_WIFI, VK_ICON_WIFI_OFF, VK_ICON_VOLUME, VK_ICON_VOLUME_MUTE, VK_ICON_BATTERY, VK_ICON_BRIGHTNESS,
	VK_ICON_FLIGHT, VK_ICON_BLUETOOTH, VK_ICON_DOWNLOAD, VK_ICON_APP, VK_ICON_IMAGE, VK_ICON_TRASH, VK_ICON_BACK, VK_ICON_UP,
	VK_ICON_PLUS, VK_ICON_HOUSE, VK_ICON_MIC, VK_ICON_ACTIVITY, VK_ICON_BOLT, VK_ICON_INFO, VK_ICON_SHEET, VK_ICON_DATABASE, VK_ICON_KEYBOARD,
	VK_ICON_CUT, VK_ICON_COPY, VK_ICON_PASTE, VK_ICON_RENAME, VK_ICON_FOLDER, VK_ICON_BAR, VK_ICON_COLOURS, VK_ICON_WINDOWS, VK_ICON_WIND,
	VK_ICON_NOTE, VK_ICON_DISC, VK_ICON_PERSON, VK_ICON_TAG, VK_ICON_STAR, VK_ICON_CLOCK, VK_ICON_LEVELS, VK_ICON_LIST, VK_ICON_WAVE,
	VK_ICON_NEXT, VK_ICON_MINUS, VK_ICON_EYE, VK_ICON_SIDE, VK_ICON_LEFT, VK_ICON_RIGHT, VK_ICON_DOWN, VK_ICON_FIRST,
	VK_ICON_LAST, VK_ICON_STORE, VK_ICON_GAMEPAD, VK_ICON_CUBE, VK_ICON_FLAME, VK_ICON_SHAPES, VK_ICON_COUNT
};

/* Draw an icon `size` pixels square with its top left at (x, y). The drawing is made once for each size and kept.
   vk_battery is the battery icon with its inside filled to `percent`. */
void vk_icon(struct vk_canvas *c, int icon, int x, int y, int size, uint32_t col);
void vk_battery(struct vk_canvas *c, int x, int y, int size, int percent, uint32_t col);
int vk_icon_by_name(const char *name);               /* "files", "browser" ... or VK_ICON_NONE */

/* ---- pictures from PNG files (vk_png.c) -------------------------------------------------------------------------------- */

struct vk_image {
	int w, h;
	uint32_t *pix;                 /* premultiplied */
	uint64_t number;               /* of its pixels, worked out when it is first drawn into a page (vk_page.h); 0: not yet */
};

/* Read a PNG file: 8 bits per channel, grey, grey with alpha, RGB or RGBA, no interlacing. Anything else (and anything
   damaged or too big: more than 2048 pixels on a side) is refused: NULL, and `err` (if given) says why. */
struct vk_image *vk_png_load(const char *path, char *err, size_t errlen);
struct vk_image *vk_png_decode(const uint8_t *data, size_t len, char *err, size_t errlen);
/* The same for wallpapers (2026-11-22): up to 8192 pixels on a side. */
struct vk_image *vk_png_decode_big(const uint8_t *data, size_t len, char *err, size_t errlen);
/* Our own JPEG reader (vk_jpeg.c, 2026-11-22): baseline and sequential JPEGs (what cameras and phones write), grey or colour,
   turned the way their Exif orientation says. Progressive and other kinds are refused with a reason in `err`. The pixels
   are opaque (alpha 255). At most max_side pixels on a side. */
struct vk_image *vk_jpeg_decode(const uint8_t *data, size_t len, int max_side, char *err, size_t errlen);
/* The same, for a picture that is shown small: an eighth of its size if its shorter side then still has `side` pixels. That
   takes less than half the time and hardly any memory. */
struct vk_image *vk_jpeg_decode_small(const uint8_t *data, size_t len, int max_side, int side, char *err, size_t errlen);
/* A copy made w x h big (vk_scale.c): smaller, each pixel the average of what it covers; bigger, a straight line between two. */
struct vk_image *vk_image_scaled(const struct vk_image *im, int w, int h);
void vk_image_free(struct vk_image *im);
void vk_image_draw(struct vk_canvas *c, const struct vk_image *im, int x, int y);
/* The same, made w x h big on the way (sharper than vk_image_scaled: Catmull-Rom); only what c shows of it is worked out. */
void vk_image_paint(struct vk_canvas *c, struct vk_image *im, int x, int y, double w, double h);

/* ---- text (vk_text.c) ------------------------------------------------------------------------------------------------- */

/* A style: VK_REGULAR or VK_SEMIBOLD, and VK_ITALIC can be added to either (upright is used if the font has no italic). */
enum { VK_REGULAR = 0, VK_SEMIBOLD = 1, VK_ITALIC = 2 };
struct vk_font;
struct vk_font *vk_font_open(const char *dir);        /* the Inter files in `dir` */
void vk_font_close(struct vk_font *f);
int vk_text_width(struct vk_font *f, int weight, int px, const char *utf8);
/* Draw one line so that it is centred on `cy` (the middle of a box that is `box_h` high starting at `top`). Letters
   that do not fit into `maxw` end in "...". Returns the width drawn. */
int vk_text(struct vk_canvas *c, struct vk_font *f, int weight, int px, int x, int top, int box_h, const char *utf8,
            uint32_t col, int maxw);
/* Draw one line with its baseline at `baseline` and only inside `clip` (x, y, w, h); no "..." cutting. Returns the width. */
int vk_text_at(struct vk_canvas *c, struct vk_font *f, int weight, int px, int x, int baseline, const char *utf8,
               uint32_t col, int clip_x, int clip_y, int clip_w, int clip_h);
/* How far a line of this size reaches above and below its baseline. */
void vk_text_metrics(struct vk_font *f, int weight, int px, int *ascent, int *descent);

/* ---- keys (vk_key.c) -------------------------------------------------------------------------------------------------- */

/* The character (Unicode) a Linux key code types on this UK or US keyboard, 0 if none. shift: Shift is held, altgr: Alt Gr. */
uint32_t vk_key_char(unsigned code, int shift, int caps, int altgr);
/* Put a Unicode character into a UTF-8 buffer; returns the bytes used (0 if it does not fit). */
int vk_utf8(uint32_t cp, char *out, size_t room);

#endif
