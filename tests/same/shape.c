/* The same positions from the old and the new ttf_shape?  shape-same OLD.so NEW.so SEED ROUNDS [damage]
   Random texts (words, digits, signs, other scripts, broken UTF-8, pieces of the desktop's own source), all four fonts, all sizes.
   damage: with copies of the fonts in which some bytes of the tables for kerning and alternates are changed. */
#define _GNU_SOURCE
#include "ttf.h"
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct lib { int (*open)(struct ttf *, const char *); void (*close)(struct ttf *); unsigned (*shape)(struct ttf *, int, const char *, size_t, struct ttf_glyph *, unsigned); };
static uint64_t r;
static unsigned rnd(unsigned n) { r = r * 6364136223846793005ull + 1442695040888963407ull; return (unsigned)((r >> 33) % n); }
static struct lib load(const char *p)
{
	void *d = dlopen(p, RTLD_NOW | RTLD_LOCAL);
	if (!d) { puts(dlerror()); exit(2); }
	return (struct lib){ dlsym(d, "ttf_open"), dlsym(d, "ttf_close"), dlsym(d, "ttf_shape") };
}
static char *file(const char *p, size_t *n)
{
	FILE *f = fopen(p, "rb");
	if (!f) { perror(p); exit(2); }
	fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f);
	char *b = malloc(*n + 1);
	if (fread(b, 1, *n, f) != *n) exit(2);
	b[*n] = 0; fclose(f);
	return b;
}
static size_t put(char *o, uint32_t c)
{
	if (c < 0x80) { o[0] = (char)c; return 1; }
	if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
	if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
	o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
	return 4;
}
static size_t text(char *o, const char *src, size_t srcn)
{
	size_t n = 0;
	int kind = (int)rnd(8), len = (int)rnd(rnd(3) ? 30 : 230);
	if (kind == 0 && srcn > 400) { size_t at = rnd((unsigned)(srcn - 300)); memcpy(o, src + at, (size_t)len); for (int i = 0; i < len; i++) if (!o[i]) o[i] = ' '; return (size_t)len; }
	static const char sig[] = ":-()[]+->=<*/.,'\"&@#%!? AVTWYLPFrvwyto0123456789x";
	for (int i = 0; i < len; i++) {
		uint32_t c;
		switch (kind) {
		case 1: c = 32 + rnd(95); break;
		case 2: c = (unsigned char)sig[rnd(sizeof sig - 1)]; break;
		case 3: c = rnd(4) ? 0x400 + rnd(256) : 32 + rnd(95); break;
		case 4: c = rnd(4) ? 0x370 + rnd(144) : 32 + rnd(95); break;
		case 5: c = rnd(3) ? 0xA0 + rnd(0x1E0) : 65 + rnd(58); break;
		case 6: c = rnd(5) ? 65 + rnd(58) : rnd(0x11000) + 1; if (c >= 0xD800 && c < 0xE000) c = 0x200B; break;
		default: o[n++] = (char)(1 + rnd(255)); continue;                  /* broken UTF-8 */
		}
		n += put(o + n, c ? c : 1);
	}
	return n;
}
int main(int argc, char **argv)
{
	struct lib L[2] = { load(argv[1]), load(argv[2]) };
	r = strtoull(argv[3], NULL, 10) * 977 + 5;
	int rounds = atoi(argv[4]), damage = argc > 5;
	static const char *const names[4] = { "Regular", "SemiBold", "Italic", "SemiBoldItalic" };
	size_t srcn;
	char *src = file("vapps/settings.c", &srcn), path[300];
	struct ttf f[2][4];
	unsigned long glyphs = 0, kerned = 0, texts = 0, fonts = 0;
	for (int set = 0; set < (damage ? rounds / 50 : 1); set++) {
		int ok[4];
		for (int i = 0; i < 4; i++) {
			snprintf(path, sizeof path, "/usr/share/fonts/inter/Inter-%s.ttf", names[i]);
			if (damage) {
				size_t n;
				char *b = file(path, &n);
				unsigned tables = (unsigned char)b[4] * 256u + (unsigned char)b[5];
				for (unsigned t = 0; t < tables; t++) {
					unsigned char *e = (unsigned char *)b + 12 + 16 * t;
					uint32_t at = (uint32_t)e[8] << 24 | (uint32_t)e[9] << 16 | (uint32_t)e[10] << 8 | e[11], len = (uint32_t)e[12] << 24 | (uint32_t)e[13] << 16 | (uint32_t)e[14] << 8 | e[15];
					if (memcmp(e, "GPOS", 4) && memcmp(e, "GSUB", 4) && memcmp(e, "cmap", 4)) continue;
					for (unsigned k = 1 + rnd(6); k; k--) b[at + rnd(rnd(3) ? (len < 600 ? len : 600) : len)] = (char)rnd(rnd(2) ? 8 : 256);
				}
				snprintf(path, sizeof path, "/tmp/shape-%d-%d.ttf", (int)getpid(), i);
				FILE *o = fopen(path, "wb"); fwrite(b, 1, n, o); fclose(o); free(b);
			}
			int a = L[0].open(&f[0][i], path), c = L[1].open(&f[1][i], path);
			if (a != c) { printf("DIFFERENT: open %s\n", path); return 1; }
			ok[i] = !a; fonts += !a;
			if (damage) unlink(path);
		}
		for (int k = 0; k < (damage ? 200 : rounds); k++) {
			char t[1200];
			struct ttf_glyph g[2][256];
			size_t n = text(t, src, srcn);
			int i = (int)rnd(4), px = rnd(5) ? 9 + (int)rnd(40) : 1 + (int)rnd(400);
			unsigned max = rnd(9) ? 256 : rnd(20), c[2];
			if (!ok[i]) continue;
			memset(g, 0, sizeof g);
			for (int v = 0; v < 2; v++) c[v] = L[v].shape(&f[v][i], px, t, n, g[v], max);
			int bad = c[0] != c[1];
			for (unsigned m = 0; !bad && m < c[0]; m++) bad = g[0][m].id != g[1][m].id || g[0][m].adv != g[1][m].adv || g[0][m].dx != g[1][m].dx || g[0][m].dy != g[1][m].dy;
			if (bad) { printf("DIFFERENT: font %d, %d px, \"%.*s\"\n", i, px, (int)n, t); return 1; }
			glyphs += c[0]; texts++;
			for (unsigned m = 0; m + 1 < c[0]; m++) {                 /* (does kerning happen at all?) */
				struct ttf_glyph one[2];
				if (m % 16 == 0 && t[0] >= 'A' && L[0].shape(&f[0][i], px, t, 1, one, 1) == 1 && one[0].id == g[0][0].id && one[0].adv != g[0][0].adv) { kerned++; break; }
			}
		}
		for (int v = 0; v < 2; v++) for (int i = 0; i < 4; i++) if (ok[i]) L[v].close(&f[v][i]);
	}
	printf("seed %s: %lu fonts, %lu texts, %lu glyphs, the same (%lu begin with a kerned pair)\n", argv[3], fonts, texts, glyphs, kerned);
	return 0;
}
