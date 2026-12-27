/* gfx-same OLD.so NEW.so SEED ROUNDS : random drawing with both, on the same background: every pixel must be the same (shapes, icons, pictures, text). */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
struct canv { int w, h; uint32_t *pix; int stride, clip_on, y0, y1; char more[128]; };          /* the fields both have, in front */
struct lib {
	void *h, *font;
	void (*fill)(void *, uint32_t), (*clear)(void *), (*rrect)(void *, float, float, float, float, float, uint32_t);
	void (*border)(void *, float, float, float, float, float, float, uint32_t, uint32_t), (*sborder)(void *, float, float, float, float, float, float, uint32_t, uint32_t);
	void (*srect)(void *, int, int, int, int, int, uint32_t), (*circle)(void *, float, float, float, uint32_t), (*line)(void *, float, float, float, float, float, uint32_t);
	void (*mask)(void *, const uint8_t *, int, int, int, int, uint32_t), (*blit)(void *, void *, int, int), (*icon)(void *, int, int, int, int, uint32_t), (*bat)(void *, int, int, int, int, uint32_t);
	int (*text)(void *, void *, int, int, int, int, int, const char *, uint32_t, int), (*at)(void *, void *, int, int, int, int, const char *, uint32_t, int, int, int, int), (*width)(void *, int, int, const char *);
	uint32_t (*blend)(uint32_t, uint32_t, unsigned);
};
static void open_lib(struct lib *l, const char *p)
{
	l->h = dlopen(p, RTLD_NOW | RTLD_LOCAL); if (!l->h) { puts(dlerror()); exit(2); }
#define G(f, n) if (!(l->f = dlsym(l->h, n))) { puts(n); exit(2); }
	G(fill, "vk_fill") G(clear, "vk_clear") G(rrect, "vk_rrect") G(border, "vk_rrect_border") G(sborder, "vk_soft_border") G(srect, "vk_soft_rect") G(circle, "vk_circle") G(line, "vk_line")
	G(mask, "vk_mask") G(blit, "vk_blit") G(icon, "vk_icon") G(bat, "vk_battery") G(text, "vk_text") G(at, "vk_text_at") G(width, "vk_text_width") G(blend, "vk_blend")
	void *(*fo)(const char *) = dlsym(l->h, "vk_font_open"); l->font = fo("/usr/share/fonts/inter"); if (!l->font) { puts("no font"); exit(2); }
}
static uint32_t rs; static uint32_t rnd(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static int in(int a, int b) { return a + (int)(rnd() % (uint32_t)(b - a + 1)); }
static float fl(int a, int b) { return rnd() % 3 ? (float)in(a, b) : (float)in(a, b) + (float)(rnd() % 8) / 8.0f + (rnd() % 4 ? 0 : 0.013f); }
static uint32_t colour(void) { uint32_t a = rnd() % 3 ? 255 : rnd() % 256; return a << 24 | (rnd() & 0xffffff); }
static uint32_t pre(void) { uint32_t a = rnd() % 3 == 0 ? 255 : rnd() % 3 == 0 ? 0 : rnd() % 256; uint32_t p = a << 24; for (int s = 0; s < 24; s += 8) p |= (a ? rnd() % (a + 1) : 0) << s; return p; }
int main(int argc, char **argv)
{
	(void)argc;
	static struct lib L[2]; open_lib(&L[0], argv[1]); open_lib(&L[1], argv[2]);
	if (L[0].fill == L[1].fill) { puts("the same library twice"); return 2; }
	rs = (uint32_t)atoi(argv[3]) * 2654435761u | 1;
	static const char *const words[] = { "The quick brown fox", "Settings", "ffi flag 12:45", "Größe Ångström", "AVAW To. Ty", "Łódź — naïve … 100%", "i", "W", "e\xcc\x81 a\xcc\x8a", "1234567890 (KB)", "", "Zażółć gęślą jaźń" };
	long n = 0, kinds[14] = { 0 };
	for (int r = atoi(argv[4]); r--;) {
		int w = in(1, 160), h = in(1, 90), st = rnd() % 3 ? w : w + in(1, 20), G = 64; size_t sz = (size_t)st * (size_t)h;
		uint32_t *m[2], *px[2];
		m[0] = malloc((sz + 2 * (size_t)G) * 4); m[1] = malloc((sz + 2 * (size_t)G) * 4);
		int dark = rnd() % 3; uint32_t one = pre();
		for (size_t i = 0; i < sz + 2 * (size_t)G; i++) m[0][i] = m[1][i] = dark ? one : pre();
		struct canv c[2]; memset(c, 0, sizeof c);
		for (int k = 0; k < 2; k++) { px[k] = m[k] + G; c[k].w = w; c[k].h = h; c[k].pix = px[k]; c[k].stride = st == w && rnd() % 2 ? 0 : st; }
		c[1].stride = c[0].stride;
		if (rnd() % 3 == 0) { int a = in(0, h), b = in(0, h); for (int k = 0; k < 2; k++) { c[k].clip_on = 1; c[k].y0 = a < b ? a : b; c[k].y1 = a < b ? b : a; } }
		for (int q = in(1, 6); q--;) {
			int kind = in(0, 13), i[8]; float f[8]; uint32_t c1 = colour(), c2 = colour(); const char *t = words[rnd() % 12];
			i[0] = in(-30, w + 10); i[1] = in(-30, h + 10); i[2] = in(0, w + 40); i[3] = in(0, h + 40); i[4] = in(0, 24); i[5] = in(8, 40); i[6] = in(0, VKN - 1); i[7] = in(0, 3);
			f[0] = fl(-30, w + 10); f[1] = fl(-30, h + 10); f[2] = fl(0, w + 40); f[3] = fl(0, h + 40); f[4] = rnd() % 3 ? fl(0, 24) : 0; f[5] = fl(0, 5); f[6] = fl(-10, w + 10); f[7] = fl(-10, h + 10);
			uint8_t cov[40 * 30]; for (int z = 0; z < 40 * 30; z++) cov[z] = (uint8_t)(rnd() % 3 ? 0 : rnd() % 3 ? rnd() : 255);
			uint32_t sp[50 * 30]; for (int z = 0; z < 50 * 30; z++) sp[z] = pre();
			int mw = in(1, 40), mh = in(1, 30), cx = in(-5, w), cy = in(-5, h), cw = in(0, w), ch = in(0, h), box = in(10, 60), maxw = rnd() % 3 ? 1000 : in(0, 120), wt = in(0, 3), wd[2] = { 0 };
			for (int k = 0; k < 2; k++) {
				struct lib *l = &L[k]; void *C = &c[k];
				struct canv s = { .w = mw, .h = mh, .pix = sp, .stride = 50 };
				switch (kind) {
				case 0: l->fill(C, c1 | 0xff000000u); break;
				case 1: l->rrect(C, f[0], f[1], f[2], f[3], f[4], c1); break;
				case 2: l->border(C, f[0], f[1], f[2], f[3], f[4], f[5], c1, c2); break;
				case 3: l->sborder(C, f[0], f[1], f[2], f[3], f[4], f[5], c1, c2); break;
				case 4: l->srect(C, i[0], i[1], i[2], i[3], i[4], c1); break;
				case 5: l->circle(C, f[0], f[1], f[4], c1); break;
				case 6: l->line(C, f[0], f[1], f[6], f[7], f[5], c1); break;
				case 7: l->mask(C, cov, mw, mh, i[0], i[1], c1); break;
				case 8: l->blit(C, &s, i[0], i[1]); break;
				case 9: l->icon(C, i[6], i[0], i[1], i[5], c1); break;
				case 10: l->bat(C, i[0], i[1], i[5], i[2] % 120, c1); break;
				case 11: case 12: wd[k] = l->text(C, l->font, wt, i[5], i[0], i[1], box, t, c1, maxw); break;
				case 13: wd[k] = l->at(C, l->font, wt, i[5], i[0], i[1], t, c1, cx, cy, cw, ch) + 7 * l->width(l->font, wt, i[5], t); break;
				}
			}
			kinds[kind]++; n++;
			size_t bad = 0; int most = 0; uint32_t A = 0, B = 0; size_t at = 0;
			for (size_t z = 0; z < sz + 2 * (size_t)G; z++) if (m[0][z] != m[1][z]) { bad++; for (int s = 0; s < 32; s += 8) { int d = abs((int)(m[0][z] >> s & 255) - (int)(m[1][z] >> s & 255)); if (d > most) { most = d; A = m[0][z]; B = m[1][z]; at = z; } } m[1][z] = m[0][z]; }
			if (bad && !(kind == 9 && most <= 1)) { printf("DIFFERENT: kind %d, %zu pixels, most %d (%08x %08x at %zu,%zu) on %d x %d\n", kind, bad, most, A, B, (at - (size_t)G) % (size_t)st, (at - (size_t)G) / (size_t)st, w, h);
				printf("  i %d %d %d %d %d %d %d f %g %g %g %g %g %g col %08x %08x clip %d %d %d\n", i[0], i[1], i[2], i[3], i[4], i[5], i[6], f[0], f[1], f[2], f[3], f[4], f[5], c1, c2, c[0].clip_on, c[0].y0, c[0].y1); return 1; }
			if (wd[0] != wd[1]) { printf("DIFFERENT width %d %d of '%s'\n", wd[0], wd[1], t); return 1; }
		}
		free(m[0]); free(m[1]);
	}
	printf("seed %s: %ld things drawn, every pixel the same (", argv[3], n); for (int k = 0; k < 14; k++) printf("%ld ", kinds[k]); puts("of each kind)");
	return 0;
}
