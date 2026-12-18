/* Exercise the shared boot and lock screen without touching a disk or display. */
#include "../../core/lib/screen.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(int width, int height)
{
	struct screen s = { .width = width, .height = height };
	size_t bytes = (size_t)width * height * sizeof *s.pix;
	s.pix = malloc(bytes);
	uint32_t *blank = malloc(bytes), *one = malloc(bytes);
	assert(s.pix && blank && one);
	draw_unlock(&s, "", 0, 0, 0, NULL, 0, 1);
	memcpy(blank, s.pix, bytes);
	assert(blank[0] == 0x08090b);
	int cx = width / 2, cy = height / 2;
	int line = 0, left = width, right = 0, ink = 0;
	for (int i = 0; i < width * height; i++) {
		if (blank[i] == blank[0]) continue;
		int x = i % width, y = i / width;
		if (!ink) line = y;
		assert(y == line || y == line + 1);
		if (x < left) left = x;
		if (x > right) right = x;
		ink++;
	}
	assert(line > cy && line < cy + 40);
	assert(left + right == 2 * cx - 1 && right - left > 100);
	assert(ink == 2 * (right - left + 1)); /* only a solid, centred underline */
	draw_unlock(&s, "x", 1, 0, 0, NULL, 0, 0);
	assert(s.pix[cy * width + cx] == 0x91afd1);
	assert(!memcmp(s.pix + line * width, blank + line * width, 2 * width * sizeof *blank));
	memcpy(one, s.pix, bytes);
	draw_unlock(&s, "\xc2\xa3", 2, 0, 0, NULL, 0, 0);
	assert(!memcmp(s.pix, one, bytes)); /* one dot per character */
	draw_unlock(&s, "xy", 2, 0, 0, NULL, 0, 0);
	assert(s.pix[cy * width + cx] == blank[0]);
	int dots = 0;
	for (int x = 1; x < width; x++)
		if (s.pix[cy * width + x] != blank[0] && s.pix[cy * width + x - 1] == blank[0]) dots++;
	assert(dots == 2);
	draw_unlock(&s, "x", 1, 0, 0, NULL, 0, 0);
	assert(!memcmp(s.pix, one, bytes)); /* backspace */
	draw_unlock(&s, "x", 1, 1, 0, NULL, 0, 0);
	assert(memcmp(s.pix, one, bytes));
	draw_unlock(&s, "************************", 24, 0, 1, "Test status", 15, 0);
	draw_unlock(&s, "", 0, 0, 0, NULL, 0, 0);
	assert(!memcmp(s.pix, blank, bytes)); /* no stale dots, status or Caps Lock */
	free(one);
	free(blank);
	free(s.pix);
}

int main(void)
{
	check(800, 600);
	check(1920, 1080);
	check(2880, 1800);
	puts("unlock drawing passed at all three sizes");
}
