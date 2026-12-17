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
	int ink = 0;
	for (int i = 0; i < width * height; i++) {
		if (blank[i] == blank[0]) continue;
		assert(abs(i % width - width / 2) < 40 && abs(i / width - height / 2) < 50);
		ink++;
	}
	assert(ink > 100);
	draw_unlock(&s, "x", 1, 0, 0, NULL, 0, 0);
	assert(memcmp(s.pix, blank, bytes));
	memcpy(one, s.pix, bytes);
	draw_unlock(&s, "\xc2\xa3", 2, 0, 0, NULL, 0, 0);
	assert(!memcmp(s.pix, one, bytes)); /* one dot per character */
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
