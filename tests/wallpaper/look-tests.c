/* (2026-11-22) The look file and the prepared wallpaper (desktop/vcomp/look.c) and fitting a picture to the screen (draw.c),
   as the compositor uses them: written, read back, refused when damaged, defaults for nonsense. Usage: look-tests DIR */
#include "look.h"
#include "draw.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int pass, failn;
static void ok(int c, const char *what) { printf("%s %s\n", c ? "ok  " : "FAIL", what); if (c) pass++; else failn++; }

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	const char *d = argv[1];
	char p[600];
	struct look l, r;
	look_read(d, &r);
	ok(!r.bar && !r.left && r.size == 56 && r.opacity == 100 && !strcmp(r.wallpaper, "slant"), "no file: the defaults (pills, centre, 56, 100, slant)");
	look_defaults(&l);
	l.bar = 1; l.left = 1; l.size = 72; l.opacity = 35; snprintf(l.wallpaper, sizeof l.wallpaper, "night"); snprintf(l.picture, sizeof l.picture, "/root/Gallery/a b.jpg");
	ok(look_write(d, &l) == 0, "written");
	look_read(d, &r);
	ok(r.bar && r.left && r.size == 72 && r.opacity == 35 && !strcmp(r.wallpaper, "night") && !strcmp(r.picture, "/root/Gallery/a b.jpg"), "read back the same (a picture path with a space too)");
	snprintf(p, sizeof p, "%s/look", d);
	FILE *f = fopen(p, "w");
	fprintf(f, "style sideways\napps right\nsize 500\nopacity -3\nwallpaper ../../etc/passwd\njunk\n");
	fclose(f);
	look_read(d, &r);
	ok(!r.bar && !r.left && r.size == 56 && r.opacity == 100 && !strcmp(r.wallpaper, "slant"), "nonsense values: the defaults instead");
	f = fopen(p, "w");
	fprintf(f, "style bar\nwallpaper waves-blue\n");
	fclose(f);
	look_read(d, &r);
	ok(r.bar && !strcmp(r.wallpaper, "slant"), "a removed wallpaper (waves-blue): the slant instead, the rest kept");
	/* the built-in list: eight, the slant first, each id known, each kind its own; each drawn whole, dark, and not flat */
	int seen[WP_COUNT] = { 0 }, list_ok = look_nwallpapers == 8 && !strcmp(look_wallpapers[0].id, "slant");
	for (int i = 0; i < look_nwallpapers; i++) {
		int k = look_wallpapers[i].kind;
		if (k < 0 || k >= WP_COUNT || seen[k]++ || look_wallpaper_kind(look_wallpapers[i].id) != k) list_ok = 0;
	}
	ok(list_ok, "the list: 8 wallpapers, the slant first, every id leads to its own kind");
	for (int i = 0; i < look_nwallpapers; i++) {
		int k = look_wallpapers[i].kind, dv = draw_wallpaper_div(k);
		struct canvas c = { (2880 + dv - 1) / dv, (1800 + dv - 1) / dv, NULL };
		c.pix = malloc((size_t)c.w * c.h * 4);
		for (int j = 0; j < c.w * c.h; j++) c.pix[j] = 0xff00ff01;              /* a mark no drawing leaves */
		draw_wallpaper(&c, k, 2880, 1800);
		double sum = 0, lo = 255, hi = 0;
		int left = 0;
		for (int j = 0; j < c.w * c.h; j++) {
			uint32_t q = c.pix[j];
			if (q == 0xff00ff01) left++;
			double y = 0.2126 * (q >> 16 & 255) + 0.7152 * (q >> 8 & 255) + 0.0722 * (q & 255);
			sum += y; if (y < lo) lo = y; if (y > hi) hi = y;
		}
		double mean = sum / (c.w * c.h);
		char what[200];
		snprintf(what, sizeof what, "%s (drawn at 1/%d, %dx%d): every pixel drawn, dark (mean brightness %.0f of 255), not flat (%.0f to %.0f)",
		         look_wallpapers[i].name, dv, c.w, c.h, mean, lo, hi);
		ok(!left && mean < 60 && hi - lo > 15 && dv >= 1, what);
		free(c.pix);
	}
	/* the picture */
	int w = 300, h = 200;
	uint32_t *pix = malloc((size_t)w * h * 4);
	for (int i = 0; i < w * h; i++) pix[i] = (uint32_t)i * 2654435761u & 0xffffff;
	snprintf(p, sizeof p, "%s/wallpaper", d);
	ok(look_picture_write(p, pix, w, h) == 0, "the picture written");
	int rw, rh;
	uint32_t *back = look_picture_read(p, &rw, &rh);
	ok(back && rw == w && rh == h && !memcmp(back, pix, (size_t)w * h * 4), "read back the same");
	free(back);
	f = fopen(p, "r+b"); fseek(f, 4, SEEK_SET); fputc(0x2d, f); fputc(0x01, f); fclose(f);          /* the width no longer fits the size */
	ok(!look_picture_read(p, &rw, &rh), "a header that does not match the file's size is refused");
	f = fopen(p, "wb"); fwrite("VXWP\xff\xff\xff\x7f\x01\0\0\0", 1, 12, f); fclose(f);
	ok(!look_picture_read(p, &rw, &rh), "an absurd size is refused");
	f = fopen(p, "wb"); fwrite("PNG?", 1, 4, f); fclose(f);
	ok(!look_picture_read(p, &rw, &rh), "not a prepared picture: refused");
	/* fitting: a 4:3 picture on 16:10 and a picture smaller than the screen */
	uint32_t *fit = draw_fill_picture(pix, w, h, 2880, 1800, &rw, &rh);
	ok(fit && abs(rw * 1800 - rh * 2880) <= 2880 && rw <= 300, "a 300x200 picture on 2880x1800: cut to 16:10 (to the pixel) and not made bigger");
	free(fit);
	uint32_t *big = calloc((size_t)4000 * 3000, 4);
	fit = draw_fill_picture(big, 4000, 3000, 2880, 1800, &rw, &rh);
	ok(fit && rw == 2880 && rh == 1800, "4000x3000 on 2880x1800: exactly the screen");
	free(fit);
	free(big);
	free(pix);
	printf("look: %d passed, %d failed\n", pass, failn);
	return failn != 0;
}
