/* ttf: see ttf.h. */
#define _GNU_SOURCE
#include "ttf.h"
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- reading the file: every read is checked, a read past the end gives 0 ----------------------------------------------- */

static unsigned U8(const struct ttf *f, size_t o) { return o < f->n ? f->d[o] : 0; }
static unsigned U16(const struct ttf *f, size_t o) { return o + 2 <= f->n ? (unsigned)f->d[o] << 8 | f->d[o + 1] : 0; }
static int S16(const struct ttf *f, size_t o) { return (int16_t)U16(f, o); }
static uint32_t U32(const struct ttf *f, size_t o) { return (uint32_t)U16(f, o) << 16 | U16(f, o + 2); }

static size_t table(const struct ttf *f, const char *tag)
{
	unsigned n = U16(f, 4);
	for (unsigned i = 0; i < n; i++) {
		size_t r = 12 + 16 * (size_t)i;
		if (r + 16 > f->n) break;
		if (!memcmp(f->d + r, tag, 4)) {
			size_t off = U32(f, r + 8), len = U32(f, r + 12);
			return off < f->n && len <= f->n - off ? off : 0;
		}
	}
	return 0;
}

/* Font units to 26.6 at `px` pixels per em, rounded half up as HarfBuzz and FreeType round advances and kerning. */
static int32_t sc(const struct ttf *f, int32_t v, int px)
{
	if (!v) return 0;
	int64_t num = (int64_t)v * px * 128 + f->upem, den = 2 * (int64_t)f->upem;
	return (int32_t)(num >= 0 ? num / den : -((-num + den - 1) / den));
}

/* ---- characters to glyphs ------------------------------------------------------------------------------------------------- */

static unsigned glyph_of(const struct ttf *f, uint32_t c)
{
	size_t t = f->cmap;
	uint32_t id = 0;
	if (f->cmapfmt == 12) {
		uint32_t lo = 0, hi = U32(f, t + 12);
		while (lo < hi) {
			uint32_t mid = lo + (hi - lo) / 2;
			size_t g = t + 16 + 12 * (size_t)mid;
			uint32_t s = U32(f, g), e = U32(f, g + 4);
			if (c < s) hi = mid;
			else if (c > e) lo = mid + 1;
			else { id = U32(f, g + 8) + (c - s); break; }
		}
	} else if (c <= 0xFFFF) {
		unsigned segs = U16(f, t + 6) / 2, lo = 0, hi = segs;
		size_t ends = t + 14, starts = ends + 2 * (size_t)segs + 2, deltas = starts + 2 * (size_t)segs, ranges = deltas + 2 * (size_t)segs;
		while (lo < hi) {
			unsigned mid = (lo + hi) / 2;
			if (c > U16(f, ends + 2 * (size_t)mid)) lo = mid + 1; else hi = mid;
		}
		if (lo < segs && c >= U16(f, starts + 2 * (size_t)lo)) {
			unsigned delta = U16(f, deltas + 2 * (size_t)lo), ro = U16(f, ranges + 2 * (size_t)lo);
			if (!ro) id = (c + delta) & 0xFFFF;
			else if ((id = U16(f, ranges + 2 * (size_t)lo + ro + 2 * (size_t)(c - U16(f, starts + 2 * (size_t)lo))))) id = (id + delta) & 0xFFFF;
		}
	}
	return id < (uint32_t)f->nglyphs ? id : 0;
}

static unsigned advance(const struct ttf *f, unsigned id)
{
	unsigned i = id < (unsigned)f->nhmetrics ? id : (unsigned)f->nhmetrics - 1;
	return U16(f, f->hmtx + 4 * (size_t)i);
}

/* ---- the layout tables (GSUB, GPOS) ---------------------------------------------------------------------------------------- */

static const char script_tag[TTF_SCRIPTS][5] = { "DFLT", "latn", "cyrl", "grek" };

/* The numbers of the lookups of the wanted features (4-letter tags one after another) for one script, sorted. Like
   HarfBuzz: a script the font has no table for uses DFLT (then dflt, then latn); only the default language. */
static unsigned collect(const struct ttf *f, size_t tab, int si, const char *want, uint16_t *out)
{
	if (!tab) return 0;
	size_t sl = tab + U16(f, tab + 4), fl = tab + U16(f, tab + 6), script = 0;
	const char *try[4] = { script_tag[si], "DFLT", "dflt", "latn" };
	unsigned ns = U16(f, sl), nfeat = U16(f, fl), n = 0;
	for (int k = 0; k < 4 && !script; k++)
		for (unsigned i = 0; i < ns && sl + 8 + 6 * (size_t)i <= f->n; i++)
			if (!memcmp(f->d + sl + 2 + 6 * i, try[k], 4)) { script = sl + U16(f, sl + 6 + 6 * i); break; }
	if (!script || !U16(f, script)) return 0;
	size_t lang = script + U16(f, script);
	unsigned nf = U16(f, lang + 4);
	for (unsigned i = 0; i <= nf; i++) {
		unsigned fi = i < nf ? U16(f, lang + 6 + 2 * (size_t)i) : U16(f, lang + 2);   /* last: the required feature */
		size_t rec = fl + 2 + 6 * (size_t)fi;
		if (fi >= nfeat || rec + 6 > f->n) continue;
		int ok = i == nf;
		for (const char *w = want; *w && !ok; w += 4) ok = !memcmp(f->d + rec, w, 4);
		if (!ok) continue;
		size_t ft = fl + U16(f, rec + 4);
		for (unsigned j = 0, nl = U16(f, ft + 2); j < nl; j++) {
			unsigned l = U16(f, ft + 4 + 2 * (size_t)j), k;
			for (k = 0; k < n && out[k] != l; k++) ;
			if (k == n && n < TTF_LOOKUPS) out[n++] = (uint16_t)l;
		}
	}
	for (unsigned i = 1; i < n; i++)                       /* in the order of the lookup list, as HarfBuzz applies them */
		for (unsigned j = i; j > 0 && out[j - 1] > out[j]; j--) { uint16_t x = out[j]; out[j] = out[j - 1]; out[j - 1] = x; }
	return n;
}

static size_t lookup(const struct ttf *f, size_t tab, unsigned l)
{
	size_t ll = tab + U16(f, tab + 8);
	return tab && l < U16(f, ll) ? ll + U16(f, ll + 2 + 2 * (size_t)l) : 0;
}

/* Subtable `k` of the lookup at `lo` and its type, an extension (type `ext`) opened. */
static size_t subtable(const struct ttf *f, size_t lo, unsigned k, unsigned ext, unsigned *type)
{
	size_t st = lo + U16(f, lo + 6 + 2 * (size_t)k);
	*type = U16(f, lo);
	if (*type == ext) { *type = U16(f, st + 2); st += U32(f, st + 4); }
	return st;
}

static int coverage(const struct ttf *f, size_t c, unsigned g)
{
	unsigned fmt = U16(f, c), lo = 0, hi = U16(f, c + 2);
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (fmt == 1) {
			unsigned v = U16(f, c + 4 + 2 * (size_t)mid);
			if (g < v) hi = mid; else if (g > v) lo = mid + 1; else return (int)mid;
		} else if (fmt == 2) {
			size_t r = c + 4 + 6 * (size_t)mid;
			unsigned s = U16(f, r), e = U16(f, r + 2);
			if (g < s) hi = mid; else if (g > e) lo = mid + 1; else return (int)(U16(f, r + 4) + g - s);
		} else break;
	}
	return -1;
}

/* Mark every glyph of a coverage table in `bits`. */
static void cover_all(const struct ttf *f, size_t c, uint8_t *bits)
{
	unsigned fmt = U16(f, c), n = U16(f, c + 2);
	for (unsigned i = 0; i < n; i++) {
		unsigned s, e;
		if (fmt == 1) s = e = U16(f, c + 4 + 2 * (size_t)i);
		else if (fmt == 2) { s = U16(f, c + 4 + 6 * (size_t)i); e = U16(f, c + 6 + 6 * (size_t)i); }
		else return;
		for (unsigned g = s; g <= e && g < (unsigned)f->nglyphs; g++) bits[g >> 3] |= (uint8_t)(1 << (g & 7));
	}
}

static unsigned class_of(const struct ttf *f, size_t c, unsigned g)
{
	unsigned fmt = U16(f, c);
	if (fmt == 1) {
		unsigned s = U16(f, c + 2), n = U16(f, c + 4);
		return g >= s && g - s < n ? U16(f, c + 6 + 2 * (size_t)(g - s)) : 0;
	}
	if (fmt != 2) return 0;
	unsigned lo = 0, hi = U16(f, c + 2);
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		size_t r = c + 4 + 6 * (size_t)mid;
		if (g < U16(f, r)) hi = mid; else if (g > U16(f, r + 2)) lo = mid + 1; else return U16(f, r + 4);
	}
	return 0;
}

/* GSUB at glyph *i: the first subtable that matches is applied; returns 1 then, with *i past what it matched. Types:
   1 (single), 4 (ligature), 6 format 3 (chained context; a rule without substitutions just stops the others, as
   Inter's "ignore" rules mean). */
static int gsub_at(const struct ttf *f, size_t lo, struct ttf_glyph *b, unsigned *n, unsigned *i, int depth)
{
	unsigned g = b[*i].id;
	for (unsigned k = 0, nsub = U16(f, lo + 4); k < nsub; k++) {
		unsigned type;
		size_t st = subtable(f, lo, k, 7, &type);
		unsigned fmt = U16(f, st);
		if (type == 1 || type == 4) {
			int ci = coverage(f, st + U16(f, st + 2), g);
			if (ci < 0) continue;
			if (type == 1) {
				if (fmt == 1) b[*i].id = (uint16_t)(g + U16(f, st + 4));
				else if (fmt == 2 && (unsigned)ci < U16(f, st + 4)) b[*i].id = (uint16_t)U16(f, st + 6 + 2 * (size_t)ci);
				else continue;
				if (b[*i].id >= f->nglyphs) b[*i].id = 0;
				(*i)++;
				return 1;
			}
			if (fmt != 1 || (unsigned)ci >= U16(f, st + 4)) continue;
			size_t set = st + U16(f, st + 6 + 2 * (size_t)ci);
			for (unsigned m = 0, nl = U16(f, set); m < nl; m++) {
				size_t lig = set + U16(f, set + 2 + 2 * (size_t)m);
				unsigned comp = U16(f, lig + 2), c;
				if (!comp || *i + comp > *n) continue;
				for (c = 1; c < comp && b[*i + c].id == U16(f, lig + 2 + 2 * (size_t)c); c++) ;
				if (c < comp) continue;
				b[*i].id = (uint16_t)U16(f, lig);
				if (b[*i].id >= f->nglyphs) b[*i].id = 0;
				memmove(b + *i + 1, b + *i + comp, (*n - *i - comp) * sizeof *b);
				*n -= comp - 1;
				(*i)++;
				return 1;
			}
			continue;
		}
		if (type != 6 || fmt != 3) continue;
		size_t p = st + 2, back = p + 2;
		unsigned nb = U16(f, p);
		p += 2 + 2 * (size_t)nb;
		size_t in = p + 2;
		unsigned ni = U16(f, p);
		p += 2 + 2 * (size_t)ni;
		size_t ahead = p + 2;
		unsigned na = U16(f, p);
		p += 2 + 2 * (size_t)na;
		unsigned nr = U16(f, p), j;
		if (!ni || *i < nb || *i + ni + na > *n) continue;
		for (j = 0; j < ni && coverage(f, st + U16(f, in + 2 * (size_t)j), b[*i + j].id) >= 0; j++) ;
		if (j < ni) continue;
		for (j = 0; j < nb && coverage(f, st + U16(f, back + 2 * (size_t)j), b[*i - 1 - j].id) >= 0; j++) ;
		if (j < nb) continue;
		for (j = 0; j < na && coverage(f, st + U16(f, ahead + 2 * (size_t)j), b[*i + ni + j].id) >= 0; j++) ;
		if (j < na) continue;
		unsigned end = *i + ni;
		for (unsigned r = 0; r < nr && depth < 4; r++) {
			unsigned at = *i + U16(f, p + 2 + 4 * (size_t)r), before = *n;
			size_t nested = lookup(f, f->gsub, U16(f, p + 4 + 4 * (size_t)r));
			if (!nested || at >= end) continue;
			gsub_at(f, nested, b, n, &at, depth + 1);
			unsigned gone = before - *n;                     /* (a ligature can reach past the end of this rule) */
			end = end - *i > gone ? end - gone : *i + 1;
		}
		*i = end;
		return 1;
	}
	return 0;
}

static void value(const struct ttf *f, size_t v, unsigned fmt, struct ttf_glyph *g, int px)      /* px 0: in font units */
{
	if (!px) { if (fmt & 4) g->adv += S16(f, v); return; }    /* (only plain kerning is asked for like this) */
	if (fmt & 1) { g->dx += sc(f, S16(f, v), px); v += 2; }
	if (fmt & 2) { g->dy += sc(f, S16(f, v), px); v += 2; }
	if (fmt & 4) g->adv += sc(f, S16(f, v), px);
}

/* What is kept (2026-12-27: finding a letter's glyph and its kerning took 140 reads of the file, for every letter of every
   text): the glyphs of the first 256 characters, and for pairs of glyphs what each kerning lookup says, in font units. */
#define PAIRS 512
#define KERNS 3

struct ttf_kept {
	uint16_t glyph[256];                                 /* glyph + 1, 0: not looked up yet */
	struct { uint64_t key; int16_t move[KERNS]; } pair[PAIRS];      /* key 0: free */
};

/* GPOS pair adjustment (type 2, formats 1 and 2) at glyph *i. */
static int gpos_at(const struct ttf *f, size_t lo, struct ttf_glyph *b, unsigned n, unsigned *i, int px)
{
	if (*i + 1 >= n) return 0;
	unsigned g1 = b[*i].id, g2 = b[*i + 1].id;
	for (unsigned k = 0, nsub = U16(f, lo + 4); k < nsub; k++) {
		unsigned type;
		size_t st = subtable(f, lo, k, 9, &type), rec = 0;
		if (type != 2) continue;
		unsigned fmt = U16(f, st), f1 = U16(f, st + 4), f2 = U16(f, st + 6);
		size_t s1 = 2 * (size_t)__builtin_popcount(f1 & 0xFF), s2 = 2 * (size_t)__builtin_popcount(f2 & 0xFF);
		int ci = coverage(f, st + U16(f, st + 2), g1);
		if (ci < 0) continue;
		if (fmt == 1) {
			if ((unsigned)ci >= U16(f, st + 8)) continue;
			size_t set = st + U16(f, st + 10 + 2 * (size_t)ci), size = 2 + s1 + s2;
			unsigned a = 0, z = U16(f, set);
			while (a < z) {
				unsigned mid = (a + z) / 2, v = U16(f, set + 2 + size * mid);
				if (g2 < v) z = mid; else if (g2 > v) a = mid + 1; else { rec = set + 4 + size * mid; break; }
			}
			if (!rec) continue;
		} else if (fmt == 2) {
			unsigned c1 = class_of(f, st + U16(f, st + 8), g1), c2 = class_of(f, st + U16(f, st + 10), g2);
			unsigned n1 = U16(f, st + 12), n2 = U16(f, st + 14);
			if (c1 >= n1 || c2 >= n2) continue;
			rec = st + 16 + ((size_t)c1 * n2 + c2) * (s1 + s2);
		} else continue;
		value(f, rec, f1, &b[*i], px);
		value(f, rec + s1, f2, &b[*i + 1], px);
		*i += f2 ? 2 : 1;
		return 1;
	}
	return 0;
}

/* Do all kerning lookups of the font only change the first glyph's advance, and are they few enough to be kept? */
static int plain_kern(const struct ttf *f)
{
	for (int s = 0; s < TTF_SCRIPTS; s++) {
		if (f->npos[s] > KERNS) return 0;
		for (unsigned l = 0; l < f->npos[s]; l++) {
			size_t lo = lookup(f, f->gpos, f->pos[s][l]);
			for (unsigned k = 0, nsub = U16(f, lo + 4); lo && k < nsub; k++) {
				unsigned type;
				size_t st = subtable(f, lo, k, 9, &type);
				if (type == 2 && ((U16(f, st + 4) & ~4u) || U16(f, st + 6))) return 0;
			}
		}
	}
	return 1;
}

/* The kerning of glyph a before glyph b, at PX, by way of the pairs kept. */
static int32_t kern(const struct ttf *f, int si, unsigned a, unsigned b, int px)
{
	uint64_t key = ((uint64_t)a << 16 | b) << 2 | (unsigned)si, h = (key + 1) * 0x9E3779B97F4A7C15u;
	int32_t sum = 0;
	__typeof__(&f->kept->pair[0]) p = &f->kept->pair[h >> 55];
	if (p->key != key + 1) {
		p->key = key + 1;
		for (unsigned l = 0; l < KERNS; l++) {
			struct ttf_glyph two[2] = { { .id = (uint16_t)a }, { .id = (uint16_t)b } };
			unsigned i = 0;
			size_t lo = l < f->npos[si] ? lookup(f, f->gpos, f->pos[si][l]) : 0;
			if (lo) gpos_at(f, lo, two, 2, &i, 0);       /* (0: in font units) */
			p->move[l] = (int16_t)two[0].adv;
		}
	}
	for (int l = 0; l < KERNS; l++) sum += sc(f, p->move[l], px);
	return sum;
}

/* ---- opening -------------------------------------------------------------------------------------------------------------- */

int ttf_open(struct ttf *f, const char *path)
{
	memset(f, 0, sizeof *f);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	void *m = MAP_FAILED;
	if (!fstat(fd, &st) && st.st_size >= 12 && st.st_size <= (64 << 20))
		m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return -1;
	f->d = m;
	f->n = (size_t)st.st_size;
	size_t head = table(f, "head"), hhea = table(f, "hhea"), maxp = table(f, "maxp"), cmap = table(f, "cmap");
	f->glyf = table(f, "glyf"); f->loca = table(f, "loca"); f->hmtx = table(f, "hmtx");
	f->gsub = table(f, "GSUB"); f->gpos = table(f, "GPOS");
	f->upem = U16(f, head + 18);
	f->longloca = S16(f, head + 50) != 0;
	f->nglyphs = U16(f, maxp + 4);
	f->ascender = S16(f, hhea + 4);
	f->descender = S16(f, hhea + 6);
	f->nhmetrics = U16(f, hhea + 34);
	if (!head || !hhea || !maxp || !cmap || !f->glyf || !f->loca || !f->hmtx || f->upem < 16 || f->upem > 16384 ||
	    !f->nglyphs || !f->nhmetrics) goto bad;
	int best = 0;                                        /* the Unicode map: the full one (format 12) if there is one */
	for (unsigned i = 0, n = U16(f, cmap + 2); i < n; i++) {
		unsigned plat = U16(f, cmap + 4 + 8 * (size_t)i), enc = U16(f, cmap + 6 + 8 * (size_t)i);
		size_t off = cmap + U32(f, cmap + 8 + 8 * (size_t)i);
		unsigned fmt = U16(f, off);
		int rank = fmt == 12 && (plat == 0 || (plat == 3 && enc == 10)) ? 2 : fmt == 4 && (plat == 0 || (plat == 3 && enc == 1)) ? 1 : 0;
		if (rank > best) { best = rank; f->cmap = off; f->cmapfmt = (int)fmt; }
	}
	if (!best) goto bad;
	f->subst_first = calloc((size_t)f->nglyphs / 8 + 1, 1);
	if (!f->subst_first) goto bad;
	for (int s = 0; s < TTF_SCRIPTS; s++) {
		f->nsub[s] = (uint8_t)collect(f, f->gsub, s, "rvrnrligrcltcaltligaclig", f->sub[s]);
		f->npos[s] = (uint8_t)collect(f, f->gpos, s, "kerndist", f->pos[s]);
		for (unsigned l = 0; l < f->nsub[s]; l++) {          /* the glyphs a substitution can start at */
			size_t lo = lookup(f, f->gsub, f->sub[s][l]);
			for (unsigned k = 0, nsub = U16(f, lo + 4); lo && k < nsub; k++) {
				unsigned type;
				size_t st = subtable(f, lo, k, 7, &type);
				if (type == 1 || type == 4) cover_all(f, st + U16(f, st + 2), f->subst_first);
				else if (type == 6 && U16(f, st) == 3) {
					size_t p = st + 2;
					p += 2 + 2 * (size_t)U16(f, p);
					if (U16(f, p)) cover_all(f, st + U16(f, p + 2), f->subst_first);
				}
			}
		}
	}
	f->plain_kern = plain_kern(f);
	return 0;
bad:
	ttf_close(f);
	return -1;
}

void ttf_close(struct ttf *f)
{
	if (f->d) munmap((void *)f->d, f->n);
	free(f->subst_first);
	free(f->kept);
	memset(f, 0, sizeof *f);
}

/* ---- shaping -------------------------------------------------------------------------------------------------------------- */

static uint32_t next_char(const unsigned char **p, const unsigned char *e)
{
	const unsigned char *s = *p;
	unsigned c = *s++, k;
	uint32_t cp;
	if (c < 0x80) { *p = s; return c; }
	if (c >= 0xC2 && c < 0xE0) { cp = c & 0x1F; k = 1; }
	else if (c >= 0xE0 && c < 0xF0) { cp = c & 0x0F; k = 2; }
	else if (c >= 0xF0 && c < 0xF5) { cp = c & 0x07; k = 3; }
	else { *p = s; return 0xFFFD; }
	for (unsigned j = 0; j < k; j++) {
		if (s >= e || (*s & 0xC0) != 0x80) { *p = s; return 0xFFFD; }
		cp = cp << 6 | (*s++ & 0x3F);
	}
	*p = s;
	if ((k == 2 && cp < 0x800) || (k == 3 && (cp < 0x10000 || cp > 0x10FFFF)) || (cp >= 0xD800 && cp < 0xE000)) return 0xFFFD;
	return cp;
}

/* Unicode's default-ignorable characters (soft hyphen, zero-width ones, variation selectors ...): not shown, as HarfBuzz. */
static int ignorable(uint32_t c)
{
	return c == 0xAD || c == 0x34F || c == 0x61C || (c >= 0x115F && c <= 0x1160) || (c >= 0x17B4 && c <= 0x17B5) ||
	       (c >= 0x180B && c <= 0x180F) || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) ||
	       (c >= 0x2060 && c <= 0x206F) || c == 0x3164 || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || c == 0xFFA0 ||
	       (c >= 0xFFF0 && c <= 0xFFF8) || (c >= 0x1BCA0 && c <= 0x1BCA3) || (c >= 0x1D173 && c <= 0x1D17A) ||
	       (c >= 0xE0000 && c <= 0xE0FFF);
}

/* The script of a letter: 1 Latin, 2 Cyrillic, 3 Greek, 4 another; 0 for digits, punctuation, spaces, symbols and marks,
   which belong to no script. The ranges are those of Unicode's scripts, simplified where Inter has no letters anyway. */
static int script_of(uint32_t c)
{
	if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == 0xAA || c == 0xBA ||
	    (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) || (c >= 0x1D00 && c <= 0x1DBF) || (c >= 0x1E00 && c <= 0x1EFF) ||
	    (c >= 0x2C60 && c <= 0x2C7F) || (c >= 0xA720 && c <= 0xA7FF) || (c >= 0xFB00 && c <= 0xFB06) ||
	    (c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A)) return 1;
	if ((c >= 0x400 && c <= 0x52F) || (c >= 0x1C80 && c <= 0x1C8F) || (c >= 0x2DE0 && c <= 0x2DFF) || (c >= 0xA640 && c <= 0xA69F))
		return 2;
	if ((c >= 0x370 && c <= 0x3FF && c != 0x374 && c != 0x37E && c != 0x385 && c != 0x387) || (c >= 0x1F00 && c <= 0x1FFF))
		return 3;
	if ((c >= 0x530 && c < 0x2000 && !(c >= 0x1AB0 && c < 0x1B00) && !(c >= 0x1DC0 && c < 0x1E00)) ||
	    (c >= 0x2E80 && c < 0xA640 && !(c >= 0x3000 && c < 0x3040)) || (c >= 0xA6A0 && c < 0xA720) || (c >= 0xA800 && c < 0xFB00) ||
	    (c >= 0xFB07 && c < 0xFE00) || (c >= 0xFE70 && c < 0xFF00) || (c >= 0xFF66 && c < 0xFFF0) ||
	    (c >= 0x10000 && c < 0x1D000) || c >= 0x20000) return 4;
	return 0;
}

unsigned ttf_shape(struct ttf *f, int px, const char *utf8, size_t len, struct ttf_glyph *out, unsigned max)
{
	const unsigned char *p = (const unsigned char *)utf8, *e = p + len;
	unsigned n = 0;
	int si = -1;
	if (!f->kept) f->kept = calloc(1, sizeof *f->kept);          /* (without memory for it: everything is looked up) */
	while (p < e && *p && n < max) {
		uint32_t c = next_char(&p, e);
		if (c >= 0xAD && ignorable(c)) continue;
		if (si < 0 && script_of(c)) si = script_of(c) == 4 ? 0 : script_of(c);
		uint16_t *known = f->kept && c < 256 ? &f->kept->glyph[c] : NULL, id;
		if (known && *known) id = (uint16_t)(*known - 1);
		else {
			id = (uint16_t)glyph_of(f, c);
			if (known && id < 0xFFFF) *known = (uint16_t)(id + 1);
		}
		out[n++] = (struct ttf_glyph){ id, 0, 0, 0 };
	}
	if (si < 0) si = 0;
	for (unsigned l = 0; l < f->nsub[si]; l++) {
		size_t lo = lookup(f, f->gsub, f->sub[si][l]);
		for (unsigned i = 0; lo && i < n;)
			if (!(f->subst_first[out[i].id >> 3] & (1 << (out[i].id & 7))) || !gsub_at(f, lo, out, &n, &i, 0)) i++;
	}
	for (unsigned i = 0; i < n; i++) out[i].adv = sc(f, (int32_t)advance(f, out[i].id), px);
	if (f->plain_kern && f->kept) {
		for (unsigned i = 0; i + 1 < n; i++) out[i].adv += kern(f, si, out[i].id, out[i + 1].id, px);
		return n;
	}
	for (unsigned l = 0; l < f->npos[si]; l++) {
		size_t lo = lookup(f, f->gpos, f->pos[si][l]);
		for (unsigned i = 0; lo && i < n;)
			if (!gpos_at(f, lo, out, n, &i, px)) i++;
	}
	return n;
}

void ttf_metrics(const struct ttf *f, int px, int *ascent, int *descent)
{
	long a = lround((double)f->ascender * px * 64 / f->upem), d = lround((double)f->descender * px * 64 / f->upem);
	*ascent = (int)((a + 63) >> 6);                      /* FreeType: the ascender rounded up, the descender down */
	*descent = (int)-(d >> 6);
}

/* ---- outlines ------------------------------------------------------------------------------------------------------------- */

#define MAX_POINTS 20000

struct outline { float *x, *y; uint8_t *on; int n, cap; int *ends; int nc, ccap; };

static int room(struct outline *o, int pts, int cont)
{
	if (o->n + pts > MAX_POINTS || pts < 0 || cont < 0) return -1;
	if (o->n + pts > o->cap) {
		int cap = o->cap ? o->cap : 64;
		while (cap < o->n + pts) cap *= 2;
		float *x = realloc(o->x, (size_t)cap * sizeof *x);
		if (x) o->x = x;
		float *y = realloc(o->y, (size_t)cap * sizeof *y);
		if (y) o->y = y;
		uint8_t *on = realloc(o->on, (size_t)cap);
		if (on) o->on = on;
		if (!x || !y || !on) return -1;
		o->cap = cap;
	}
	if (o->nc + cont > o->ccap) {
		int cap = o->ccap ? o->ccap : 16;
		while (cap < o->nc + cont) cap *= 2;
		int *e = realloc(o->ends, (size_t)cap * sizeof *e);
		if (!e) return -1;
		o->ends = e;
		o->ccap = cap;
	}
	return 0;
}

/* The points are in 26.6 pixels, each part of a glyph scaled and rounded on its own, as FreeType does (`s`: 26.6 per
   font unit). */
static int add_glyph(const struct ttf *f, unsigned id, struct outline *o, int depth, double s);

static int add_simple(const struct ttf *f, size_t g, int nc, struct outline *o, double s)
{
	size_t p = g + 10;
	int npts = nc ? (int)U16(f, p + 2 * (size_t)(nc - 1)) + 1 : 0;
	if (room(o, npts, nc)) return -1;
	int base = o->n, prev = -1;
	for (int c = 0; c < nc; c++) {
		int e = (int)U16(f, p + 2 * (size_t)c);
		if (e <= prev || e >= npts) return -1;
		o->ends[o->nc + c] = base + e;
		prev = e;
	}
	size_t fl = p + 2 * (size_t)nc + 2 + U16(f, p + 2 * (size_t)nc);
	for (int i = 0; i < npts;) {
		unsigned flag = U8(f, fl++), rep = 0;
		if (flag & 8) rep = U8(f, fl++);
		for (unsigned r = 0; r <= rep && i < npts; r++) o->on[base + i++] = (uint8_t)flag;
	}
	int v = 0;
	for (int i = 0; i < npts; i++) {
		unsigned flag = o->on[base + i];
		if (flag & 2) { int d = (int)U8(f, fl++); v += flag & 16 ? d : -d; }
		else if (!(flag & 16)) { v += S16(f, fl); fl += 2; }
		o->x[base + i] = (float)lround(v * s);
	}
	v = 0;
	for (int i = 0; i < npts; i++) {
		unsigned flag = o->on[base + i];
		if (flag & 4) { int d = (int)U8(f, fl++); v += flag & 32 ? d : -d; }
		else if (!(flag & 32)) { v += S16(f, fl); fl += 2; }
		o->y[base + i] = (float)lround(v * s);
		o->on[base + i] = flag & 1;
	}
	o->n += npts;
	o->nc += nc;
	return 0;
}

static int add_composite(const struct ttf *f, size_t g, struct outline *o, int depth, double s)
{
	size_t p = g + 10;
	int start = o->n;
	for (;;) {
		unsigned flags = U16(f, p), child = U16(f, p + 2);
		int a1, a2;
		p += 4;
		if (flags & 1) { a1 = flags & 2 ? S16(f, p) : (int)U16(f, p); a2 = flags & 2 ? S16(f, p + 2) : (int)U16(f, p + 2); p += 4; }
		else { a1 = flags & 2 ? (int8_t)U8(f, p) : (int)U8(f, p); a2 = flags & 2 ? (int8_t)U8(f, p + 1) : (int)U8(f, p + 1); p += 2; }
		float m[4] = { 1, 0, 0, 1 };
		if (flags & 8) { m[0] = m[3] = S16(f, p) / 16384.0f; p += 2; }
		else if (flags & 0x40) { m[0] = S16(f, p) / 16384.0f; m[3] = S16(f, p + 2) / 16384.0f; p += 4; }
		else if (flags & 0x80) {
			for (int k = 0; k < 4; k++) m[k] = S16(f, p + 2 * (size_t)k) / 16384.0f;
			p += 8;
		}
		int base = o->n;
		if (add_glyph(f, child, o, depth + 1, s)) return -1;
		if (flags & 0xC8)
			for (int i = base; i < o->n; i++) {
				float x = o->x[i], y = o->y[i];
				o->x[i] = (float)(lroundf(m[0] * x) + lroundf(m[2] * y));
				o->y[i] = (float)(lroundf(m[1] * x) + lroundf(m[3] * y));
			}
		float dx = 0, dy = 0;
		if (flags & 2) {
			float ox = (float)a1, oy = (float)a2;
			if ((flags & 0x800) && !(flags & 0x1000)) { ox = m[0] * a1 + m[2] * a2; oy = m[1] * a1 + m[3] * a2; }
			dx = (float)lround(ox * s); dy = (float)lround(oy * s);
		} else if (start + a1 < base && base + a2 < o->n) {     /* placed by matching a point of ours with one of its */
			dx = o->x[start + a1] - o->x[base + a2];
			dy = o->y[start + a1] - o->y[base + a2];
		}
		for (int i = base; i < o->n; i++) { o->x[i] += dx; o->y[i] += dy; }
		if (!(flags & 0x20)) return 0;
	}
}

static int add_glyph(const struct ttf *f, unsigned id, struct outline *o, int depth, double s)
{
	if (depth > 8 || id >= (unsigned)f->nglyphs) return -1;
	size_t a, b;
	if (f->longloca) { a = U32(f, f->loca + 4 * (size_t)id); b = U32(f, f->loca + 4 * (size_t)id + 4); }
	else { a = 2 * (size_t)U16(f, f->loca + 2 * (size_t)id); b = 2 * (size_t)U16(f, f->loca + 2 * (size_t)id + 2); }
	if (b <= a) return 0;                                /* no outline: a space */
	if (f->glyf + b > f->n) return -1;
	int nc = S16(f, f->glyf + a);
	return nc >= 0 ? add_simple(f, f->glyf + a, nc, o, s) : add_composite(f, f->glyf + a, o, depth, s);
}

/* ---- filling: the exact area of the outline in each pixel (accumulated signed areas, summed along each row) -------------- */

static void line(float *acc, int w, int h, float x0, float y0, float x1, float y1)
{
	if (y0 == y1) return;
	float dir = 1;
	if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
	float dxdy = (x1 - x0) / (y1 - y0), x = x0;
	if (y0 < 0) { x -= y0 * dxdy; y0 = 0; }
	int yend = y1 < h ? (int)ceilf(y1) : h;
	for (int y = (int)y0; y < yend; y++) {
		float *row = acc + (size_t)y * (size_t)(w + 2);
		float dy = fminf((float)(y + 1), y1) - fmaxf((float)y, y0), xn = x + dxdy * dy, d = dy * dir;
		float xa = fminf(fmaxf(fminf(x, xn), 0), (float)w), xb = fminf(fmaxf(fmaxf(x, xn), 0), (float)w);
		float fa = floorf(xa), cb = ceilf(xb);
		int xi = (int)fa, xj = (int)cb;
		if (xj <= xi + 1) {
			float xm = 0.5f * (xa + xb) - fa;
			row[xi] += d - d * xm;
			row[xi + 1] += d * xm;
		} else {
			float s = 1 / (xb - xa), f0 = xa - fa, a0 = 0.5f * s * (1 - f0) * (1 - f0), f1 = xb - cb + 1, am = 0.5f * s * f1 * f1;
			row[xi] += d * a0;
			if (xj == xi + 2) row[xi + 1] += d * (1 - a0 - am);
			else {
				float a1 = s * (1.5f - f0);
				row[xi + 1] += d * (a1 - a0);
				for (int k = xi + 2; k < xj - 1; k++) row[k] += d * s;
				row[xj - 1] += d * (1 - (a1 + (float)(xj - xi - 3) * s) - am);
			}
			row[xj] += d * am;
		}
		x = xn;
	}
}

static void quad(float *acc, int w, int h, float x0, float y0, float cx, float cy, float x1, float y1)
{
	/* As FreeType: halve the curve until its bend (the larger of |p0 - 2c + p1| in x and y) is at most 1/4 pixel. */
	float a = fmaxf(fabsf(x0 - 2 * cx + x1), fabsf(y0 - 2 * cy + y1));
	int n = 1;
	while (a > 0.25f && n < 1024) { a /= 4; n *= 2; }
	float px = x0, py = y0;
	for (int i = 1; i <= n; i++) {
		float t = (float)i / (float)n, u = 1 - t;
		float qx = u * u * x0 + 2 * t * u * cx + t * t * x1, qy = u * u * y0 + 2 * t * u * cy + t * t * y1;
		line(acc, w, h, px, py, qx, qy);
		px = qx; py = qy;
	}
}

uint8_t *ttf_render(const struct ttf *f, unsigned id, int px, int *w, int *h, int *left, int *top)
{
	*w = *h = *left = *top = 0;
	struct outline o = { 0 };
	uint8_t *out = NULL;
	float *acc = NULL;
	if (px < 1 || px > 1000 || add_glyph(f, id, &o, 0, (double)px * 64 / f->upem) || !o.n) goto done;
	long x0 = 0, x1 = 0, y0 = 0, y1 = 0;
	for (int i = 0; i < o.n; i++) {
		long X = (long)o.x[i], Y = (long)o.y[i];
		if (!i || X < x0) x0 = X;
		if (!i || X > x1) x1 = X;
		if (!i || Y < y0) y0 = Y;
		if (!i || Y > y1) y1 = Y;
	}
	long l = x0 >> 6, r = (x1 + 63) >> 6, b = y0 >> 6, t = (y1 + 63) >> 6;
	int W = (int)(r - l), H = (int)(t - b);
	if (W <= 0 || H <= 0 || W > 4096 || H > 4096) goto done;
	acc = calloc((size_t)(W + 2) * (size_t)H, sizeof *acc);
	out = malloc((size_t)W * (size_t)H);
	if (!acc || !out) { free(out); out = NULL; goto done; }
	for (int i = 0; i < o.n; i++) { o.x[i] = o.x[i] / 64 - (float)l; o.y[i] = (float)t - o.y[i] / 64; }
	for (int c = 0, s0 = 0; c < o.nc; s0 = o.ends[c++] + 1) {
		int cnt = o.ends[c] - s0 + 1, first = -1, begin, steps;
		if (cnt < 2) continue;
		for (int k = 0; k < cnt && first < 0; k++) if (o.on[s0 + k]) first = k;
		float sx, sy;
		if (first >= 0) { sx = o.x[s0 + first]; sy = o.y[s0 + first]; begin = first + 1; steps = cnt - 1; }
		else { sx = (o.x[s0] + o.x[s0 + cnt - 1]) / 2; sy = (o.y[s0] + o.y[s0 + cnt - 1]) / 2; begin = 0; steps = cnt; }
		float pxx = sx, pyy = sy, cx = 0, cy = 0;
		int ctrl = 0;
		for (int j = 0; j < steps; j++) {
			int k = s0 + (begin + j) % cnt;
			float x = o.x[k], y = o.y[k];
			if (o.on[k]) {
				if (ctrl) quad(acc, W, H, pxx, pyy, cx, cy, x, y); else line(acc, W, H, pxx, pyy, x, y);
				pxx = x; pyy = y; ctrl = 0;
			} else {
				if (ctrl) {
					float mx = (cx + x) / 2, my = (cy + y) / 2;
					quad(acc, W, H, pxx, pyy, cx, cy, mx, my);
					pxx = mx; pyy = my;
				}
				cx = x; cy = y; ctrl = 1;
			}
		}
		if (ctrl) quad(acc, W, H, pxx, pyy, cx, cy, sx, sy); else line(acc, W, H, pxx, pyy, sx, sy);
	}
	for (int y = 0; y < H; y++) {
		const float *row = acc + (size_t)y * (size_t)(W + 2);
		float sum = 0;
		for (int x = 0; x < W; x++) {
			sum += row[x];
			int v = (int)(fabsf(sum) * 256);                 /* as FreeType: 256 levels, full coverage shown as 255 */
			out[(size_t)y * (size_t)W + (size_t)x] = (uint8_t)(v > 255 ? 255 : v);
		}
	}
	*w = W; *h = H; *left = (int)l; *top = (int)t;
done:
	free(acc);
	free(o.x); free(o.y); free(o.on); free(o.ends);
	return out;
}
