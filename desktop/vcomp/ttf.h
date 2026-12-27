/* ttf: our own reader for the Inter font files, in place of FreeType and HarfBuzz. It does what the desktop's text
   needs and nothing more:
   - characters to glyphs (cmap formats 4 and 12), advances (hmtx), the line's height (hhea);
   - Inter's contextual alternates (GSUB 'calt': single and ligature substitutions inside chained contexts of format 3:
     the raised : - ( ) [ ] + between capitals and digits, -> as an arrow) and kerning (GPOS 'kern': pairs, formats 1 and
     2), with the script taken from the first letter of the line as HarfBuzz does;
   - the picture of a glyph: the outline (simple and composite glyphs, quadratic curves) filled with exact area coverage,
     no hinting, as FreeType drew it with hinting off.
   Not done, as Inter and the desktop's text do not need it (checked on 3720 strings of the desktop's code): combining
   marks (ccmp, mark, mkmk), language forms (locl), right-to-left text, cubic outlines, hinting. Only our own font files
   are read, and every read checks the file's bounds all the same. Positions are in 26.6 fixed point (1/64 pixel). */
#ifndef VCOMP_TTF_H
#define VCOMP_TTF_H
#include <stddef.h>
#include <stdint.h>

#define TTF_SCRIPTS 4                     /* DFLT, latn, cyrl, grek */
#define TTF_LOOKUPS 16                    /* per table and script: Inter uses 4 (calt) and 3 (kern) */

struct ttf {
	const uint8_t *d;                     /* the file, mapped read-only (shared with every program that maps it) */
	size_t n;
	int upem, nglyphs, nhmetrics, longloca;
	int ascender, descender;              /* font units (hhea) */
	uint32_t cmap, glyf, loca, hmtx, gsub, gpos;
	int cmapfmt;
	uint16_t sub[TTF_SCRIPTS][TTF_LOOKUPS], pos[TTF_SCRIPTS][TTF_LOOKUPS];   /* lookup numbers to apply, in order */
	uint8_t nsub[TTF_SCRIPTS], npos[TTF_SCRIPTS];
	uint8_t *subst_first;                 /* one bit per glyph: some substitution may start at it */
	int plain_kern;                       /* kerning only moves the second letter of a pair (as in Inter), so it can be kept */
	struct ttf_kept *kept;                /* what ttf_shape looked up before (so: one thread at a time for each struct ttf) */
};

struct ttf_glyph { uint16_t id; int32_t adv, dx, dy; };   /* advance and offset (dy: up) in 26.6 */

/* Map the file; 0 on success. */
int ttf_open(struct ttf *f, const char *path);
void ttf_close(struct ttf *f);

/* One line of UTF-8 (at most `len` bytes) to positioned glyphs at `px` pixels per em; at most `max` glyphs. */
unsigned ttf_shape(struct ttf *f, int px, const char *utf8, size_t len, struct ttf_glyph *out, unsigned max);

/* The line height FreeType gave: whole pixels above and below the baseline. */
void ttf_metrics(const struct ttf *f, int px, int *ascent, int *descent);

/* The glyph's picture: coverage 0..255, `*w` x `*h`, its top-left `*left` pixels right of the origin and `*top` above
   the baseline. Returns malloc'd memory (the caller frees it), or NULL for a glyph without a picture (a space) or when
   memory runs out (then *w = *h = 0). */
uint8_t *ttf_render(const struct ttf *f, unsigned id, int px, int *w, int *h, int *left, int *top);

#endif
