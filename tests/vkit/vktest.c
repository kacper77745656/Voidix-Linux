/* Test program for vkit (milestone 7, step 6): checks shapes, icons, text and the PNG reader and draws a picture sheet.
   Usage: vktest FONTDIR PNGDIR OUTDIR     (run.sh builds and runs it, check.py judges the output) */
#include "vk.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int fails;
static void check(int ok, const char *what)
{
	printf("CHECK %s %s\n", ok ? "PASS" : "FAIL", what);
	if (!ok) fails++;
}

static uint32_t px(const struct vk_canvas *c, int x, int y) { return c->pix[(size_t)y * (size_t)c->w + (size_t)x]; }

static int premultiplied_ok(const struct vk_canvas *c)
{
	for (size_t i = 0; i < (size_t)c->w * (size_t)c->h; i++) {
		uint32_t p = c->pix[i];
		unsigned a = p >> 24;
		if (((p >> 16) & 255) > a || ((p >> 8) & 255) > a || (p & 255) > a) return 0;
	}
	return 1;
}

static uint64_t hash_image(const struct vk_image *im)
{
	uint64_t h = 1469598103934665603ull;
	for (size_t i = 0; i < (size_t)im->w * (size_t)im->h; i++) { h ^= im->pix[i]; h *= 1099511628211ull; }
	return h;
}

static int cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

int main(int argc, char **argv)
{
	if (argc < 4) { fprintf(stderr, "usage: vktest FONTDIR PNGDIR OUTDIR\n"); return 2; }
	const char *fontdir = argv[1], *pngdir = argv[2], *outdir = argv[3];

	/* ---- shapes ---- */
	struct vk_canvas c = { 40, 20, calloc(40 * 20, 4) };
	vk_rrect(&c, 0, 0, 40, 20, 10, VK_RGB(0x4a7ac4));
	check(px(&c, 20, 10) == 0xff4a7ac4, "inside of a rounded rectangle is the plain colour");
	check(px(&c, 20, 0) == 0xff4a7ac4, "the straight top edge is full colour");
	check((px(&c, 0, 0) >> 24) == 0, "the corner outside the rounding is transparent");
	check((px(&c, 3, 2) >> 24) > 0 && (px(&c, 3, 2) >> 24) < 255, "the rounding has smooth edge pixels");
	check(premultiplied_ok(&c), "shape pixels are premultiplied");
	vk_clear(&c);
	vk_rrect_border(&c, 0, 0, 40, 20, 10, 2, VK_RGB(0x12141a), VK_RGB(0x323642));
	check(px(&c, 20, 0) == 0xff323642 && px(&c, 20, 1) == 0xff323642, "the border is 2 pixels of the border colour");
	check(px(&c, 20, 2) == 0xff12141a && px(&c, 20, 10) == 0xff12141a, "inside the border is the fill colour");
	vk_clear(&c);
	vk_rrect(&c, 0, 0.5f, 40, 10, 0, VK_RGB(0xffffff));
	check((px(&c, 5, 0) & 255) >= 126 && (px(&c, 5, 0) & 255) <= 129, "a straight edge at half a pixel is half covered");
	vk_clear(&c);
	vk_rrect(&c, 0, 0, 40, 20, 0, VK_RGBA(0xffffff, 128));
	check((px(&c, 5, 5) >> 24) == 128 && (px(&c, 5, 5) & 255) == 128, "a colour with alpha 128 is stored premultiplied");
	free(c.pix);

	/* ---- the sheet ---- */
	struct vk_canvas s = { 760, 520, calloc(760 * 520, 4) };
	for (size_t i = 0; i < 760 * 520; i++) s.pix[i] = 0xff0d0e12;
	vk_rrect_border(&s, 10, 10, 240, 56, 28, 1, VK_RGB(0x12141a), VK_RGB(0x323642));          /* a pill */
	vk_rrect(&s, 20, 18, 40, 40, 12, VK_RGB(0x1f3a5f));
	vk_rrect(&s, 262, 10, 120, 56, 16, VK_RGB(0x181a20));
	vk_rrect_border(&s, 394, 10, 120, 56, 10, 2, VK_RGB(0x0d0e12), VK_RGB(0x4a7ac4));
	vk_circle(&s, 540, 38, 14, VK_RGB(0xe8eaf0));
	vk_line(&s, 570, 14, 640, 60, 5, VK_RGB(0x8fb4ee));
	vk_rrect(&s, 660.5f, 12.25f, 50.4f, 50.2f, 6.3f, VK_RGB(0x22252d));

	/* all the icons at 40 pixels (20 logical points at scale 2) */
	for (int i = 0; i < VK_ICON_COUNT; i++) {
		int x = 14 + (i % 13) * 56, y = 90 + (i / 13) * 56;
		vk_rrect(&s, (float)x - 8, (float)y - 8, 56, 56, 12, VK_RGB(i == 3 ? 0x1f3a5f : 0x181a20));
		if (i == VK_ICON_BATTERY) vk_battery(&s, x, y, 40, 87, VK_RGB(0xe8eaf0));
		else vk_icon(&s, i, x, y, 40, VK_RGB(0xe8eaf0));
	}
	/* sizes and colours */
	static const int sizes[] = { 16, 20, 22, 24, 36, 48 };
	for (int i = 0; i < 6; i++) vk_icon(&s, VK_ICON_WIFI, 20 + i * 64, 220, sizes[i], VK_RGB(0x8fb4ee));
	for (int i = 0; i < 6; i++) vk_battery(&s, 420 + i * 52, 220, 44, i * 20, VK_RGB(0xe8eaf0));
	check(vk_icon_by_name("files") == VK_ICON_FILES && vk_icon_by_name("nonsense") == VK_ICON_NONE, "icons are found by name");
	int ink = 0;
	for (int y = 220; y < 268; y++) for (int x = 20; x < 150; x++) if (px(&s, x, y) != 0xff0d0e12) ink++;
	check(ink > 100, "an icon puts ink on the picture");

	/* ---- text ---- */
	struct vk_font *f = vk_font_open(fontdir);
	check(f != NULL, "the Inter fonts load");
	if (f) {
		int w = vk_text_width(f, VK_REGULAR, 28, "Hello, Voidix");
		check(w > 100 && w < 300, "a line of text has a believable width");
		int w2 = vk_text_width(f, VK_SEMIBOLD, 28, "Hello, Voidix");
		check(w2 > w, "SemiBold is wider than Regular");
		int drawn = vk_text(&s, f, VK_REGULAR, 28, 20, 290, 40, "Hello, Voidix", VK_RGB(0xe8eaf0), 400);
		check(drawn == w, "the width drawn is the width measured");
		const char *labels[] = { "Cut", "New folder", "Move to the Trash" };
		for (unsigned index = 0; index < sizeof labels / sizeof labels[0]; index++) {
			int width = vk_text_width(f, VK_REGULAR, 14, labels[index]);
			int actual = vk_text(&s, f, VK_REGULAR, 14, 0, -40, 20, labels[index], VK_RGB(0xffffff), width);
			check(actual == width, "a toolbar label fits its measured width");
		}
		vk_text(&s, f, VK_SEMIBOLD, 28, 20, 330, 40, "6:37 PM", VK_RGB(0xe8eaf0), 400);
		vk_text(&s, f, VK_REGULAR, 22, 200, 336, 30, "17/10/2026", VK_RGB(0x8c93a3), 400);
		vk_text(&s, f, VK_REGULAR, 26, 20, 380, 40, "A very long title that does not fit", VK_RGB(0xe8eaf0), 200);
		vk_text(&s, f, VK_REGULAR, 26, 420, 290, 40, "Fading text", VK_RGBA(0xe8eaf0, 100), 300);
		int clipped = 1;
		for (int y = 380; y < 420; y++) for (int x = 230; x < 300; x++) if (px(&s, x, y) != 0xff0d0e12) clipped = 0;
		check(clipped, "text longer than its room is cut (nothing drawn beyond maxw)");
		vk_font_close(f);
	}
	check(premultiplied_ok(&s), "the whole sheet is premultiplied");

	/* ---- PNG files ---- */
	DIR *d = opendir(pngdir);
	char *names[256];
	int n = 0;
	struct dirent *e;
	while (d && (e = readdir(d)) && n < 256) if (strstr(e->d_name, ".png")) names[n++] = strdup(e->d_name);
	if (d) closedir(d);
	qsort(names, (size_t)n, sizeof *names, cmp);
	struct vk_image *first_ok = NULL;
	for (int i = 0; i < n; i++) {
		char path[512], err[128] = "";
		snprintf(path, sizeof path, "%s/%s", pngdir, names[i]);
		struct vk_image *im = vk_png_load(path, err, sizeof err);
		if (im) {
			printf("PNG %s %d %d %016llx\n", names[i], im->w, im->h, (unsigned long long)hash_image(im));
			if (!first_ok && !strncmp(names[i], "ok-", 3)) first_ok = im; else vk_image_free(im);
		} else printf("PNG %s REFUSED %s\n", names[i], err);
		free(names[i]);
	}
	if (first_ok) {
		for (int i = 0; i < 4; i++) {
			struct vk_image *sc = vk_image_scaled(first_ok, 24 + i * 12, 24 + i * 12);
			check(sc != NULL, "a picture can be scaled");
			if (sc) {
				vk_image_draw(&s, sc, 20 + i * 70, 430);
				vk_image_free(sc);
			}
		}
		vk_image_free(first_ok);
	}
	check(premultiplied_ok(&s), "after pictures are drawn the sheet is still premultiplied");

	char path[512];
	snprintf(path, sizeof path, "%s/sheet.ppm", outdir);
	FILE *o = fopen(path, "wb");
	if (o) {
		fprintf(o, "P6\n%d %d\n255\n", s.w, s.h);
		for (size_t i = 0; i < (size_t)s.w * (size_t)s.h; i++) {
			uint32_t p = s.pix[i];
			unsigned a = p >> 24;
			unsigned char rgb[3];
			for (int k = 0; k < 3; k++) {
				unsigned v = (p >> (16 - 8 * k)) & 255;
				rgb[k] = (unsigned char)(a ? v : 0);        /* the sheet is opaque anyway */
			}
			fwrite(rgb, 1, 3, o);
		}
		fclose(o);
	}
	printf("DONE fails=%d\n", fails);
	return fails ? 1 : 0;
}
