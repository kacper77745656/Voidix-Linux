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
	ok(r.bar && !r.left && r.size == 56 && r.icons == 100 && r.opacity == 92 && !strcmp(r.wallpaper, "smoke"), "no file: the defaults (bar, centre, 56, icons 100, 92, smoke)");
	look_defaults(&l);
	l.bar = 1; l.left = 1; l.size = 72; l.icons = 130; l.opacity = 35; snprintf(l.wallpaper, sizeof l.wallpaper, "ridge"); snprintf(l.picture, sizeof l.picture, "/root/Gallery/a b.jpg");
	ok(look_write(d, &l) == 0, "written");
	look_read(d, &r);
	ok(r.bar && r.left && r.size == 72 && r.icons == 130 && r.opacity == 35 && !strcmp(r.wallpaper, "ridge") && !strcmp(r.picture, "/root/Gallery/a b.jpg"), "read back the same (a picture path with a space too)");
	snprintf(p, sizeof p, "%s/look", d);
	FILE *f = fopen(p, "w");
	fprintf(f, "style sideways\napps right\nsize 500\nicons 999\nopacity -3\nwallpaper ../../etc/passwd\njunk\n");
	fclose(f);
	look_read(d, &r);
	ok(r.bar && !r.left && r.size == 56 && r.icons == 100 && r.opacity == 92 && !strcmp(r.wallpaper, "smoke"), "nonsense values: the defaults instead");
	f = fopen(p, "w");
	fprintf(f, "style bar\nwallpaper waves-blue\n");
	fclose(f);
	look_read(d, &r);
	ok(r.bar && !strcmp(r.wallpaper, "smoke"), "a removed wallpaper (waves-blue): Smoke instead, the rest kept");
	f = fopen(p, "w");
	fprintf(f, "wallpaper dunes\n");
	fclose(f);
	look_read(d, &r);
	ok(!strcmp(r.wallpaper, "smoke"), "another removed one (dunes): Smoke");
	/* the redesign's keys (2026-12-15) */
	look_defaults(&l);
	ok(l.buttons == LOOK_BTN_COBALT && l.anim == LOOK_ANIM_FLOW && l.speed == 1 && !l.min_shared && !l.max_gap && l.corners == 2
	   && !l.autohide && l.pill == LOOK_PILL_DEFAULT && l.pilltext == LOOK_PILLTEXT_DEFAULT && l.accent == LOOK_ACCENT_DEFAULT
	   && l.menus == LOOK_MENUS_DEFAULT, "new keys: defaults cobalt, flow, normal, icon, full, corners 2, no auto-hide, today's colours");
	l.buttons = LOOK_BTN_MAGENTA; l.anim = LOOK_ANIM_SCALE; l.speed = 2; l.min_shared = 1; l.max_gap = 1; l.corners = 0;
	l.autohide = 1; l.opacity = 0; l.pill = 0xabcdef; l.pilltext = 0x010203; l.accent = 0xd6338f; l.menus = 0x000000;
	ok(look_write(d, &l) == 0, "new keys written");
	look_read(d, &r);
	ok(r.buttons == LOOK_BTN_MAGENTA && r.anim == LOOK_ANIM_SCALE && r.speed == 2 && r.min_shared && r.max_gap && r.corners == 0
	   && r.autohide && r.pill == 0xabcdef && r.pilltext == 0x010203 && r.accent == 0xd6338f && r.menus == 0, "new keys read back the same");
	ok(look_autohide(&r) && (r.opacity = 1, !look_autohide(&r)), "auto-hide only while the pill or bar is fully see-through");
	f = fopen(p, "w");
	fprintf(f, "buttons pink\nanim spin\nspeed warp\ncorners 7\npill 12345\naccent zzzzzz\nmenus 1234567\n");
	fclose(f);
	look_read(d, &r);
	ok(r.buttons == LOOK_BTN_COBALT && r.anim == LOOK_ANIM_FLOW && r.speed == 1 && r.corners == 2 && r.pill == LOOK_PILL_DEFAULT
	   && r.accent == LOOK_ACCENT_DEFAULT && r.menus == LOOK_MENUS_DEFAULT, "new keys: nonsense values give the defaults");
	look_defaults(&l);
	ok(look_corner_radius(&l) == 10 && (l.corners = 0, look_corner_radius(&l) == 0) && (l.corners = 3, look_corner_radius(&l) == 16),
	   "corners: normal 10, square 0, large 16");
	look_defaults(&l);
	int fl = look_anim_ms(&l); l.speed = 0; int slow = look_anim_ms(&l); l.speed = 2; int fast = look_anim_ms(&l);
	l.anim = LOOK_ANIM_OFF;
	ok(fl > 0 && slow > fl && fast < fl && look_anim_ms(&l) == 0, "animation time: slow longer, fast shorter, off none");
	look_defaults(&l);
	ok(look_dot_colour(&l, LOOK_DOT_CLOSE, 1, 0, 0) != look_dot_colour(&l, LOOK_DOT_MIN, 1, 0, 0)
	   && look_dot_colour(&l, LOOK_DOT_CLOSE, 0, 0, 0) == look_dot_colour(&l, LOOK_DOT_MAX, 0, 0, 0)
	   && (l.buttons = LOOK_BTN_MAGENTA, look_dot_colour(&l, LOOK_DOT_CLOSE, 1, 0, 0) == 0xd6338f),
	   "dots: each its own colour, grey when the window is not active, magenta set");
	ok(WP_COUNT == 6 && look_wallpaper_kind("smoke") == 0 && look_wallpaper_kind("slant") == 1
	   && look_wallpaper_kind("night") == 2 && look_wallpaper_kind("mountains") == 3
	   && look_wallpaper_kind("ridge") == 4 && look_wallpaper_kind("fold") == 5
	   && look_wallpaper_kind("picture") == -1, "six built-in wallpapers");
	f = fopen(p, "w");
	fprintf(f, "wallpaper fold\nsize 52\npill 191c21\npilltext f7f9ff\naccent 376ab1\nmenus 20242b\n");
	fclose(f);
	look_read(d, &r);
	ok(!strcmp(r.wallpaper, "smoke") && r.size == 52 && r.pill == LOOK_PILL_DEFAULT && r.pilltext == 0xf7f9ff
	   && r.accent == LOOK_ACCENT_DEFAULT && r.menus == LOOK_MENUS_DEFAULT, "m54 Fold becomes Smoke, custom bar settings kept");
	strcpy(r.wallpaper, "fold");
	r.accent = 0x376ab1;
	ok(!look_write(d, &r) && !look_read(d, &r) && !strcmp(r.wallpaper, "fold") && r.accent == 0x376ab1,
	   "choosing Fold or an old accent again sticks");

	f = fopen(p, "w");
	fprintf(f, "wallpaper smoke\nstyle pill\naccent 4a7ac4\nmenus 2468ac\n");
	fclose(f);
	look_read(d, &r);
	ok(!r.bar && !strcmp(r.wallpaper, "smoke") && r.accent == LOOK_ACCENT_DEFAULT && r.menus == 0x2468ac,
	   "legacy wallpaper and accent migrate, personal choices stay");
	f = fopen(p, "w");
	fprintf(f, "palette 2\nwallpaper fold\npill 0c0d10\npilltext e1e4e9\nmenus 131519\nopacity 100\n");
	fclose(f);
	look_read(d, &r);
	ok(r.pill == LOOK_PILL_DEFAULT && r.pilltext == LOOK_PILLTEXT_DEFAULT && r.menus == LOOK_MENUS_DEFAULT && r.opacity == LOOK_OPACITY &&
	   !strcmp(r.wallpaper, "fold"), "m55 surfaces migrate without changing the chosen wallpaper");
	r.opacity = 100; r.pill = 0x0c0d10;
	ok(!look_write(d, &r) && !look_read(d, &r) && r.opacity == 100 && r.pill == 0x0c0d10,
	   "explicit opaque bar and old colour survive a new save");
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
	/* (review 2026-12-06) a picture already cut for the screen goes up as it is (vcomp main.c): draw_fill_is_same says so
	   only when draw_fill_picture would give the same pixels */
	uint32_t *same = malloc((size_t)288 * 180 * 4);
	for (int i = 0; i < 288 * 180; i++) same[i] = (uint32_t)i * 2654435761u | 0xff000000u;
	fit = draw_fill_picture(same, 288, 180, 2880, 1800, &rw, &rh);
	int eq = fit && rw == 288 && rh == 180;
	for (int i = 0; eq && i < 288 * 180; i++) eq = fit[i] == (same[i] & 0xffffff);
	ok(draw_fill_is_same(288, 180, 2880, 1800) && eq, "288x180 on 2880x1800: the same pixels (the shortcut is right)");
	free(fit);
	free(same);
	ok(draw_fill_is_same(2880, 1800, 2880, 1800) && !draw_fill_is_same(300, 200, 2880, 1800) && !draw_fill_is_same(4000, 2500, 2880, 1800)
	   && !draw_fill_is_same(2880, 1800, 1920, 1080), "no shortcut for another shape or a bigger picture");
	free(pix);
	printf("look: %d passed, %d failed\n", pass, failn);
	return failn != 0;
}
