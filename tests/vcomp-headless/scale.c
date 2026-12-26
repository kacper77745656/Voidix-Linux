/* The scale vcomp chooses for a screen (desktop/vcomp/scale.h), on a table of real ones. Run by scale.sh. */
#include "scale.h"
#include <stdio.h>

static const struct { const char *name; int w, h, mm_w, mm_h, want; } t[] = {
	{ "this laptop: 14 inch, 2880 x 1800", 2880, 1800, 302, 189, 2 },
	{ "the same, size in whole centimetres", 2880, 1800, 300, 190, 2 },
	{ "24 inch, 1920 x 1080", 1920, 1080, 531, 299, 1 },
	{ "27 inch, 1920 x 1080", 1920, 1080, 598, 336, 1 },
	{ "27 inch, 2560 x 1440", 2560, 1440, 597, 336, 1 },
	{ "24 inch, 3840 x 2160", 3840, 2160, 527, 296, 2 },
	{ "27 inch, 3840 x 2160", 3840, 2160, 597, 336, 2 },
	{ "32 inch, 3840 x 2160", 3840, 2160, 698, 393, 2 },
	{ "43 inch, 3840 x 2160", 3840, 2160, 941, 529, 1 },
	{ "34 inch, 3440 x 1440", 3440, 1440, 797, 334, 1 },
	{ "49 inch, 5120 x 1440", 5120, 1440, 1193, 336, 1 },
	{ "27 inch, 5120 x 2880", 5120, 2880, 597, 336, 2 },
	{ "15.6 inch laptop, 1920 x 1080", 1920, 1080, 344, 194, 1 },
	{ "14 inch laptop, 1920 x 1080", 1920, 1080, 309, 174, 1 },
	{ "13.3 inch laptop, 1920 x 1200", 1920, 1200, 286, 179, 1 },
	{ "13.3 inch laptop, 2560 x 1600", 2560, 1600, 286, 179, 2 },
	{ "15.6 inch laptop, 3840 x 2160", 3840, 2160, 344, 194, 3 },
	{ "13.4 inch laptop, 3840 x 2400", 3840, 2400, 288, 180, 3 },
	{ "size unknown, 1920 x 1080", 1920, 1080, 0, 0, 1 },
	{ "size unknown, 2560 x 1440", 2560, 1440, 0, 0, 1 },
	{ "size unknown, 3840 x 2160", 3840, 2160, 0, 0, 2 },
	{ "size unknown, 2880 x 1800", 2880, 1800, 0, 0, 2 },
	{ "the firmware's screen, 1024 x 768", 1024, 768, 0, 0, 1 },
	{ "the firmware's screen, 800 x 600", 800, 600, 0, 0, 1 },
	{ "a TV that says 160 x 90 mm, 1920 x 1080", 1920, 1080, 160, 90, 1 },
	{ "a TV that says 1600 x 900 mm, 3840 x 2160", 3840, 2160, 1600, 900, 2 },
	{ "a screen that says 16 x 9 mm, 1920 x 1080", 1920, 1080, 16, 9, 1 },
	{ "only a width", 1920, 1080, 531, 0, 1 },
	{ "not the picture's shape", 1920, 1080, 200, 300, 1 },
	{ "negative", 1920, 1080, -1, -1, 1 },
};

int main(void)
{
	int bad = 0, n = (int)(sizeof t / sizeof *t);
	for (int i = 0; i < n; i++) {
		int got = scale_for(t[i].w, t[i].h, t[i].mm_w, t[i].mm_h);
		if (got != t[i].want) { bad++; printf("FAIL %s: scale %d, not %d\n", t[i].name, got, t[i].want); }
	}
	printf("%d of %d screens right\n", n - bad, n);
	return bad != 0;
}
