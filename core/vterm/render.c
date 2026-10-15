/* Drawing the terminal's cells on the screen (shared by vterm and the
   tests, which render into memory only). */
#include "render.h"
#include "font.h"

#define BG RGB(0x1b, 0x1f, 0x2a)
#define FG RGB(0xd6, 0xdb, 0xe6)

static const uint32_t palette[16] = {
	RGB(0x2a, 0x2f, 0x3d), RGB(0xf7, 0x76, 0x8e), RGB(0x9e, 0xce, 0x6a), RGB(0xe0, 0xaf, 0x68),
	RGB(0x7a, 0xa2, 0xf7), RGB(0xbb, 0x9a, 0xf7), RGB(0x7d, 0xcf, 0xff), RGB(0xc0, 0xca, 0xdc),
	RGB(0x56, 0x5f, 0x89), RGB(0xff, 0x89, 0x9d), RGB(0xb9, 0xf2, 0x7c), RGB(0xff, 0xc7, 0x77),
	RGB(0x8d, 0xb0, 0xff), RGB(0xc7, 0xa9, 0xff), RGB(0xa4, 0xda, 0xff), RGB(0xe6, 0xea, 0xf5),
};

static uint32_t color(uint32_t c, int is_fg)
{
	if (c == COL_DEFAULT) return is_fg ? FG : BG;
	if (c & COL_RGB) return c & 0xffffff;
	if (c < 16) return palette[c];
	if (c < 232) {
		static const int v[6] = { 0, 95, 135, 175, 215, 255 };
		c -= 16;
		return RGB(v[c / 36], v[(c / 6) % 6], v[c % 6]);
	}
	int l = 8 + (int)(c - 232) * 10;
	return RGB(l, l, l);
}

static uint32_t blend(uint32_t a, uint32_t b)
{
	return ((a >> 1) & 0x7f7f7f) + ((b >> 1) & 0x7f7f7f);
}

static void draw_row(struct screen *scr, const struct term *t, int ox, int oy, int y)
{
	const struct cell *row = term_row(t, y);
	int py = oy + y * FONT_H;
	for (int x = 0; x < t->cols; x++) {
		const struct cell *c = &row[x];
		uint32_t fg = color(c->fg, 1), bg = color(c->bg, 0);
		if (c->attr & A_REVERSE) { uint32_t s = fg; fg = bg; bg = s; }
		if (c->attr & A_DIM) fg = blend(fg, bg);
		if (c->attr & A_HIDDEN) fg = bg;
		int cursor = t->cursor_visible && !t->view && x == t->x && y == t->y;
		if (cursor) { uint32_t s = fg; fg = bg; bg = s; if (fg == bg) { fg = BG; bg = FG; } }
		int px = ox + x * FONT_W;
		draw_glyph(scr, px, py, c->ch ? c->ch : ' ', fg, bg, (c->attr & A_BOLD) != 0);
		if (c->attr & A_UNDERLINE) fill_rect(scr, px, py + FONT_H - 4, FONT_W, 2, fg);
		if (c->attr & A_STRIKE) fill_rect(scr, px, py + FONT_H / 2, FONT_W, 2, fg);
	}
}

void render_term(struct screen *scr, struct term *t, int ox, int oy, int all, int *old_cx, int *old_cy)
{
	if (all) { fill_rect(scr, 0, 0, scr->width, scr->height, BG); term_mark_all(t); }
	if (*old_cy >= 0 && *old_cy < t->rows && (*old_cx != t->x || *old_cy != t->y)) t->dirty[*old_cy] = 1;
	t->dirty[t->y] = 1;
	for (int y = 0; y < t->rows; y++)
		if (t->dirty[y]) { draw_row(scr, t, ox, oy, y); t->dirty[y] = 0; }
	*old_cx = t->x;
	*old_cy = t->y;
}
