/* scale.h: how many pixels one logical pixel gets on a screen of w x h pixels that is mm_w x mm_h millimetres big (0: unknown).
   Whole numbers only. Before 2026-12-25 it was always 2, for the laptop's 2880 x 1800 panel at 243 dots per inch; on a PC's
   1920 x 1080 monitor that left a desktop of 960 x 540.
     2  from 136 dots per inch on (96, where 1 is right, times the square root of 2: from there on 2 is nearer than 1), if the
        desktop still gets 1024 x 600: a 14 inch laptop with 1920 x 1080 stays at 1
     3  from 260 on, on a screen at least 3840 wide
   Some screens lie: a TV gives its shape (16 x 9) as its size, a projector gives nothing. When the size cannot be true (that
   shape, over 400 or under 30 dots per inch, or not the shape of the picture) the height decides. Header only, for the test
   (tests/vcomp-headless/scale.sh). */
#ifndef VCOMP_SCALE_H
#define VCOMP_SCALE_H

/* Dots per inch, 0 when the size is unknown or cannot be true. */
static inline double scale_dpi(int w, int h, int mm_w, int mm_h)
{
	if (w <= 0 || h <= 0 || mm_w <= 0 || mm_h <= 0) return 0;
	for (int k = 1; k <= 100; k *= 10)
		if (mm_w == 16 * k && (mm_h == 9 * k || mm_h == 10 * k)) return 0;
	double x = w * 25.4 / mm_w, y = h * 25.4 / mm_h;
	if (x > 1.3 * y || y > 1.3 * x) return 0;
	double dpi = (x + y) / 2;
	return dpi > 400 || dpi < 30 ? 0 : dpi;
}

static inline int scale_for(int w, int h, int mm_w, int mm_h)
{
	double dpi = scale_dpi(w, h, mm_w, mm_h);
	if (dpi == 0) return h >= 1700 ? 2 : 1;
	if (dpi >= 260 && w >= 3840) return 3;
	return dpi >= 136 && w >= 2 * 1024 && h >= 2 * 600 ? 2 : 1;
}

#endif
