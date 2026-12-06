/* vk_dmg: which parts of a picture changed since the one last given to the compositor (2026-12-06, desktop review item 6).
   An app draws its picture in place, in the one buffer the compositor copies from at each commit, so the old picture is not
   there to compare with: a number is kept for every row and for every tile of VK_TILE x VK_TILE pixels, worked out from the
   pixels, and a new number unlike the old one means that part changed. Rows first (cheap, and they move with scrolling);
   then, in the rows that changed, the tiles say which columns: a caret blink in a window 2880 px wide is a box 64 px wide,
   no longer the whole width (about 400 KB sent to the GPU for every blink before). The tiles' numbers cost 8 bytes per
   64 x 64 pixels (10 KB for 2880 x 1800) and are worked out only for the bands of 64 rows that hold a changed row.
   Used by vwin (the apps) and vshell's panels. */
#ifndef VK_DMG_H
#define VK_DMG_H
#include <stdint.h>

#define VK_TILE 64

struct vk_box { int x, y, w, h; };

struct vk_dmg {
	int w, h;                    /* the picture the numbers are for (another size: all of it is new) */
	int known;                   /* 0: no picture given yet, or forgotten: all of the next one is sent */
	uint64_t *rows;              /* a number per row; 0: not known */
	uint64_t *tiles;             /* a number per tile, band by band (a band: VK_TILE rows); 0: not known */
	uint64_t *acc;               /* (work space: the numbers of one band's tiles) */
	unsigned char *chg;          /* (work space: which tiles of that band changed) */
	int tw, th;                  /* tiles across and down */
};

/* The parts of `pix` (w x h, rows of w pixels) that changed: at most `max` boxes in `box` that together hold every changed
   pixel (more changes than boxes: the two that waste the least are joined, again and again). Only the rows in `look` are
   looked at ((y0, y1) pairs, nlook of them, in any order; nlook < 0: all rows): the caller knows the others did not change.
   sure: the rows in `look` changed for certain, so they are sent across the whole width without working out numbers (cheaper
   for big changes the app knows of). Returns how many boxes; 0: nothing changed; -1: all of it (the first picture, another
   size, or no memory). */
int vk_dmg_find(struct vk_dmg *d, const uint32_t *pix, int w, int h, const int (*look)[2], int nlook, int sure,
                struct vk_box *box, int max);
/* Rows y .. y + h - 1 moved by dy (scrolling; dy > 0: row y + dy went to y): their numbers move with them, the rows that
   came in are not known, and the band's tiles are forgotten (they hold other rows now). */
void vk_dmg_moved(struct vk_dmg *d, int y, int h, int dy);
void vk_dmg_forget(struct vk_dmg *d);        /* all of the next picture is sent */
void vk_dmg_free(struct vk_dmg *d);          /* (and forgotten) */

#endif
