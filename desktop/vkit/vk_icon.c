/* Icons drawn from path data, see vk.h. The drawings are the mock-up's own (24 x 24 units, a stroke 1.7 or 1.8 units wide
   with round ends and corners); the ones the mock-up did not draw (muted speaker, generic app) are Claude's own and marked.
   An icon is turned into a picture of coverage values once for each size, and kept: the strokes are line pieces, and each
   pixel's coverage is how near the nearest piece is. A piece is only compared with the pixels it can reach. */
#include "vk.h"
#include "vk_page.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the drawings ------------------------------------------------------------------------------------------------------ */

/* Ops, separated by '|': "P<path>" stroked path, "R x y w h rx" stroked rectangle, "C cx cy r" stroked circle, "D cx cy r"
   filled circle, "F x y w h rx" filled rounded rectangle, "G x y x y ..." one filled polygon (up to 12 corners). */
struct def { const char *name; float stroke; const char *ops; };

#define PATH_HOME "PM3 10.4L12 3L21 10.4M4.9 9V18.5a2 2 0 0 0 2 2H9.8V15.3a1.1 1.1 0 0 1 1.1-1.1h2.2a1.1 1.1 0 0 1 1.1 1.1V20.5h2.9a2 2 0 0 0 2-2V9"
#define PATH_FILES "PM2.7 6.1a1.9 1.9 0 0 1 1.9-1.9h5.2a1.9 1.9 0 0 1 1.9 1.9h7.6a2 2 0 0 1 2 2v9.8a2 2 0 0 1-2 2H4.7a2 2 0 0 1-2-2zM2.7 9.2h18.6"
static const struct def defs[VK_ICON_COUNT] = {
	[VK_ICON_BAR]         = { "bar", 1.7f, "R3 5 18 14 3|PM7 15h10" },
	[VK_ICON_COLOURS]     = { "colours", 1.7f, "C5 12 3.1|C12 12 3.1|C19 12 3.1" },
	[VK_ICON_WINDOWS]     = { "windows", 1.7f, "R8 3 14 13 2.5|PM5 8a2.5 2.5 0 0 0-2.5 2.5v8a2.5 2.5 0 0 0 2.5 2.5h9a2.5 2.5 0 0 0 2.5-2.5" },
	[VK_ICON_MINIMISE]    = { "minimise", 1.7f, "PM5 12h14" },
	[VK_ICON_MAXIMISE]    = { "maximise", 1.7f, "R6 6 12 12 1.5" },
	[VK_ICON_CLOSE]       = { "close", 1.8f, "PM6.5 6.5l11 11M17.5 6.5l-11 11" },
	[VK_ICON_SEARCH]      = { "search", 1.8f, "C11 11 6.5|PM16 16l4.5 4.5" },
	[VK_ICON_BROWSER]     = { "browser", 1.7f, "C12 12 8.5|PM3.5 12h17M12 3.5c2.5 2.5 3.5 5.5 3.5 8.5s-1 6-3.5 8.5c-2.5-2.5-3.5-5.5-3.5-8.5s1-6 3.5-8.5z" },
	[VK_ICON_WIND]        = { "wind", 1.7f, "PM4 8.5H11a2.6 2.6 0 1 0-2.5-3.3M2 12H18.2a3.1 3.1 0 1 0-3-3.9M6 15.5H14a2.7 2.7 0 1 1-2.6 3.4" },
	[VK_ICON_FILES]       = { "files", 1.7f, PATH_FILES },
	[VK_ICON_FOLDER]      = { "folder", 1.7f, PATH_FILES },
	[VK_ICON_CUT]         = { "cut", 1.7f, "C6 17.5 3|C18 17.5 3|PM8 15l9-12M16 15L7 3" },
	[VK_ICON_COPY]        = { "copy", 1.7f, "R8 8 13 13 2|PM5 16H4a1 1 0 0 1-1-1V5a2 2 0 0 1 2-2h10a1 1 0 0 1 1 1v1" },
	[VK_ICON_PASTE]       = { "paste", 1.7f, "R8 3 8 4 1|PM8 5H6a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7a2 2 0 0 0-2-2h-2" },
	[VK_ICON_RENAME]      = { "rename", 1.7f, "PM4 16L16 4l4 4L8 20H4zM13 7l4 4" },
	[VK_ICON_SETTINGS]    = { "settings", 1.7f, "PM4 7h9M17 7h3M4 17h3M11 17h9|C15 7 2|C9 17 2" },
	[VK_ICON_SNIP]        = { "snip", 1.7f, "PM7 3.5v13.5h13.5M3.5 7H17v13.5" },
	[VK_ICON_TERMINAL]    = { "terminal", 1.7f, "R2.5 4.1 19 15.8 2.5|PM6.7 8.8L10.1 12L6.7 15.2M12.7 15.2h4.1" },
	[VK_ICON_TEXT]        = { "text", 1.7f, "R4.6 2.7 14.8 18.6 2.3|PM8.3 7.8h7.4M8.3 12.2h7.4M8.3 16h5" },
	[VK_ICON_LOCK]        = { "lock", 1.7f, "R5 10.5 14 9.5 2|PM8 10.5V8a4 4 0 0 1 8 0v2.5" },
	[VK_ICON_SLEEP]       = { "sleep", 1.7f, "PM19 14.5A7.5 7.5 0 0 1 9.5 5a7.5 7.5 0 1 0 9.5 9.5z" },
	[VK_ICON_RESTART]     = { "restart", 1.7f, "PM19.5 12a7.5 7.5 0 1 1-2.4-5.5M19.5 4.5v4h-4" },
	[VK_ICON_POWER]       = { "power", 1.7f, "PM12 3.5v8M7 6.5a7.5 7.5 0 1 0 10 0" },
	[VK_ICON_HOME]        = { "home", 1.7f, "R4 4 6.5 6.5 1.5|R13.5 4 6.5 6.5 1.5|R4 13.5 6.5 6.5 1.5|R13.5 13.5 6.5 6.5 1.5" },
	[VK_ICON_WIFI]        = { "wifi", 1.8f, "PM3.5 9.5a12 12 0 0 1 17 0M6.5 12.8a8 8 0 0 1 11 0M9.4 16a4 4 0 0 1 5.2 0|D12 19 1" },
	[VK_ICON_WIFI_OFF]    = { "wifi-off", 1.7f, "PM3.5 9.5a12 12 0 0 1 17 0M6.5 12.8a8 8 0 0 1 11 0M9.4 16a4 4 0 0 1 5.2 0|PM4 4l16 16" },
	[VK_ICON_VOLUME]      = { "volume", 1.8f, "PM4 9.5h3.5L12 5.5v13l-4.5-4H4z|PM15.5 9a4.5 4.5 0 0 1 0 6M18 6.5a8 8 0 0 1 0 11" },
	/* Claude's own: the speaker with a cross instead of the waves. */
	[VK_ICON_VOLUME_MUTE] = { "volume-mute", 1.8f, "PM4 9.5h3.5L12 5.5v13l-4.5-4H4z|PM16 9.5l5 5M21 9.5l-5 5" },
	[VK_ICON_BATTERY]     = { "battery", 1.7f, "R2.5 7.5 16.5 9 2.2|PM21 10.5v3" },
	/* Claude's own: a lightning bolt, drawn left of the battery while it charges. Since 2026-12-15 a small solid one, about as tall as the battery's
	   body (y 6..18, centred on it) and x 9..15. */
	[VK_ICON_BOLT]        = { "bolt", 1.7f, "G13.6 6 9 12.9 11.9 12.9 10.4 18 15 11.1 12.1 11.1" },
	/* Claude's own (2026-11-24): "i" in a circle, for Settings' About page. */
	[VK_ICON_INFO]        = { "info", 1.7f, "C12 12 8.5|PM12 11v5.5|D12 7.8 1.1" },
	/* Claude's own (2026-11-24): a grid, for the Spreadsheet; a stack of discs, for the Database. */
	[VK_ICON_SHEET]       = { "sheet", 1.7f, "R4 4.5 16 15 2|PM4 9.5h16M4 14.5h16M9.5 4.5v15" },
	[VK_ICON_DATABASE]    = { "database", 1.7f, "PM5 6.5c0-1.7 3.1-3 7-3s7 1.3 7 3-3.1 3-7 3-7-1.3-7-3zM5 6.5v11c0 1.7 3.1 3 7 3s7-1.3 7-3v-11M5 12c0 1.7 3.1 3 7 3s7-1.3 7-3" },
	/* Claude's own (2026-12-10): a keyboard (a row of keys and a space bar), for the quick panel's keyboard light slider. */
	[VK_ICON_KEYBOARD]    = { "keyboard", 1.7f, "R2.5 6 19 12 2.5|D6.75 10 1|D10.25 10 1|D13.75 10 1|D17.25 10 1|PM8 14.5h8" },
	/* Claude's own (2026-12-22), for V-Music's library, V-Media and the viewers. */
	[VK_ICON_NOTE]        = { "note", 1.7f, "C6.4 18 2.6|C17.4 16 2.6|PM9 18V5.9l11-2.4V16" },
	/* Claude's own (2026-12-24), for Apps: a bag; a gamepad, a cube, a flame and three shapes for kinds of apps. */
	[VK_ICON_STORE]       = { "store", 1.7f, "PM5.2 8.5h13.6l1 10a2 2 0 0 1-2 2.2H6.2a2 2 0 0 1-2-2.2zM8.5 11V7.2a3.5 3.5 0 0 1 7 0V11" },
	[VK_ICON_GAMEPAD]     = { "gamepad", 1.7f, "PM7.5 7h9a5 5 0 0 1 4.9 4.1l.9 4.6a2.5 2.5 0 0 1-4.4 2L15.8 15H8.2l-2.1 2.7a2.5 2.5 0 0 1-4.4-2l.9-4.6A5 5 0 0 1 7.5 7zM8.4 9.6v3M6.9 11.1h3|D14.6 12.1 1|D17 10.1 1" },
	[VK_ICON_CUBE]        = { "cube", 1.7f, "PM12 3l7.8 4.5v9L12 21l-7.8-4.5v-9zM4.2 7.5L12 12l7.8-4.5M12 12v9" },
	[VK_ICON_FLAME]       = { "flame", 1.7f, "PM12 3c.6 3.4 5.8 5.6 5.8 11a5.8 5.8 0 0 1-11.6 0c0-2.2 1-3.8 2.3-5 .2 1.7.9 2.6 1.8 3C10 8.900 10.400 5.600 12 3z" },
	[VK_ICON_SHAPES]      = { "shapes", 1.7f, "C7.6 16.400 3.9|R13.2 12.900 7.4 7.4 1.4|PM12 3.500l4 6.500H8z" },
	[VK_ICON_DISC]        = { "disc", 1.7f, "C12 12 8.5|C12 12 2.4" },
	[VK_ICON_PERSON]      = { "person", 1.7f, "C12 8 3.8|PM4.7 20c.5-3.7 3.3-5.9 7.3-5.9s6.8 2.2 7.3 5.9" },
	[VK_ICON_TAG]         = { "tag", 1.7f, "PM4 5.6A1.6 1.6 0 0 1 5.6 4H11.4a2 2 0 0 1 1.4.6l6.8 6.8a2 2 0 0 1 0 2.8l-5.4 5.4a2 2 0 0 1-2.8 0L4.6 12.8a2 2 0 0 1-.6-1.4z|D8.3 8.3 1.2" },
	[VK_ICON_STAR]        = { "star", 1.7f, "PM12 3.7l2.6 5.2 5.7.8-4.1 4 1 5.7-5.2-2.7-5.2 2.7 1-5.7-4.1-4 5.7-.8z" },
	[VK_ICON_CLOCK]       = { "clock", 1.7f, "C12 12 8.5|PM12 7.3V12l3.2 2" },
	[VK_ICON_LEVELS]      = { "levels", 1.8f, "PM5 19.5v-4M9.7 19.5v-7.5M14.3 19.5V8.5M19 19.5V4.5" },
	[VK_ICON_LIST]        = { "list", 1.7f, "PM9 6.5h11M9 12h11M9 17.5h11|D4.8 6.5 1.2|D4.8 12 1.2|D4.8 17.5 1.2" },
	[VK_ICON_WAVE]        = { "wave", 1.8f, "PM3.5 10.5v3M7.8 7v10M12 3.8v16.4M16.2 7.8v8.4M20.5 10.5v3" },
	[VK_ICON_NEXT]        = { "next", 1.8f, "PM5 12h14M13 6l6 6-6 6" },
	[VK_ICON_MINUS]       = { "minus", 1.8f, "PM5 12h14" },
	[VK_ICON_EYE]         = { "eye", 1.7f, "PM2.8 12C5 7.8 8.2 5.8 12 5.8s7 2 9.2 6.2c-2.2 4.2-5.4 6.2-9.2 6.2S5 16.2 2.8 12z|C12 12 2.7" },
	[VK_ICON_SIDE]        = { "side", 1.7f, "R3 4.5 18 15 2.5|PM9 4.5v15" },
	[VK_ICON_LEFT]        = { "left", 1.8f, "PM14.5 6l-6 6 6 6" },
	[VK_ICON_RIGHT]       = { "right", 1.8f, "PM9.5 6l6 6-6 6" },
	[VK_ICON_DOWN]        = { "down", 1.8f, "PM6 9.5l6 6 6-6" },
	[VK_ICON_FIRST]       = { "first", 1.8f, "PM17 6l-6 6 6 6M7 6v12" },
	[VK_ICON_LAST]        = { "last", 1.8f, "PM7 6l6 6-6 6M17 6v12" },
	[VK_ICON_BRIGHTNESS]  = { "brightness", 1.7f, "C12 12 3.8|PM12 3v2M12 19v2M3 12h2M19 12h2M5.6 5.6l1.4 1.4M17 17l1.4 1.4M5.6 18.4L7 17M17 7l1.4-1.4" },
	[VK_ICON_FLIGHT]      = { "flight", 1.7f, "PM12 3.5c.8 0 1.4.7 1.4 1.5v5l7.1 4.3v2l-7.1-2v4.4l1.8 1.4v1.4L12 20l-3.2.9v-1.4l1.8-1.4v-4.4l-7.1 2v-2L10.6 10V5c0-.8.6-1.5 1.4-1.5z" },
	[VK_ICON_BLUETOOTH]   = { "bluetooth", 1.7f, "PM7 7.5l10 9-5 4.5V3l5 4.5-10 9" },
	[VK_ICON_DOWNLOAD]    = { "download", 1.7f, "PM12 4v11M7.5 10.5L12 15l4.5-4.5M5 19.5h14" },
	/* Claude's own: a rounded square, for an app that has no icon of its own. */
	[VK_ICON_APP]         = { "app", 1.7f, "R4 4 16 16 4.5|PM9 12h6" },
	/* Claude's own, for the files app: a picture, a bin, an arrow back, an arrow up, a plus and a house. */
	[VK_ICON_IMAGE]       = { "image", 1.7f, "R3 3.9 18 16.2 2.7|D8.3 8.9 1.85|PM3.3 17.2L8.1 12.9L11.4 15.6L16.2 10.6L21 15.4" },
	[VK_ICON_TRASH]       = { "trash", 1.7f, "PM3.4 6.4h17.2M8.8 6.4V3.5a1.4 1.4 0 0 1 1.4-1.4h3.6a1.4 1.4 0 0 1 1.4 1.4v2.9M5.3 6.4v12.5a2.1 2.1 0 0 0 2.1 2.1h9.2a2.1 2.1 0 0 0 2.1-2.1V6.4M9.8 10.7v6M14.2 10.7v6" },
	[VK_ICON_BACK]        = { "back", 1.8f, "PM19 12H5M11 6l-6 6 6 6" },
	[VK_ICON_UP]          = { "up", 1.8f, "PM12 19V5M6 11l6-6 6 6" },
	[VK_ICON_PLUS]        = { "plus", 1.8f, "PM12 5v14M5 12h14" },
	/* Claude's own, for the microphone tile and the "is recording" card: a capsule on a stand. */
	[VK_ICON_MIC]         = { "mic", 1.7f, "R9 3.5 6 11 3|PM5.5 11a6.5 6.5 0 0 0 13 0M12 17.5v3M8.5 20.5h7" },
	[VK_ICON_HOUSE]       = { "house", 1.7f, PATH_HOME },
	/* Claude's own, for Activity (the task manager, 2026-11-14): a pulse line in a rounded frame. */
	[VK_ICON_ACTIVITY]    = { "activity", 1.7f, "R3.5 4.5 17 15 2.5|PM6 12.5h2.5l1.5-3.5 2.5 6.5 2-4.5 1 1.5H18" },
};

int vk_icon_by_name(const char *name)
{
	for (int i = 0; i < VK_ICON_COUNT; i++)
		if (defs[i].name && !strcmp(defs[i].name, name)) return i;
	return VK_ICON_NONE;
}

/* ---- turning a drawing into line pieces --------------------------------------------------------------------------------- */

#define MAX_SEG 768
struct seg { float x0, y0, x1, y1; };
struct shape { int kind; float a, b, c, d, r; };    /* kind 'D' filled circle, 'F' filled rrect */

struct work {
	struct seg seg[MAX_SEG];
	int nseg;
	struct shape sh[8];
	int nsh;
	float poly[12][2];                               /* the 'G' polygon, in pixels */
	int npoly;
	float k;                                         /* pixels per drawing unit */
};

static void add_seg(struct work *w, float x0, float y0, float x1, float y1)
{
	if (w->nseg < MAX_SEG) w->seg[w->nseg++] = (struct seg){ x0 * w->k, y0 * w->k, x1 * w->k, y1 * w->k };
}

static int number(const char **p, float *out)
{
	const char *s = *p;
	while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t') s++;
	if (!(isdigit((unsigned char)*s) || *s == '-' || *s == '+' || *s == '.')) return 0;
	char *end;
	float v = strtof(s, &end);
	if (end == s) return 0;
	*out = v;
	*p = end;
	return 1;
}

static int flag(const char **p, int *out)
{
	const char *s = *p;
	while (*s == ' ' || *s == ',') s++;
	if (*s != '0' && *s != '1') return 0;
	*out = *s - '0';
	*p = s + 1;
	return 1;
}

static void cubic(struct work *w, float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3)
{
	float px = x0, py = y0;
	for (int i = 1; i <= 12; i++) {
		float t = (float)i / 12, u = 1 - t;
		float x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
		float y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
		add_seg(w, px, py, x, y);
		px = x; py = y;
	}
}

/* An elliptical arc from (x0, y0) to (x, y), as the drawing format describes it (centre found as in its appendix). */
static void arc(struct work *w, float x0, float y0, float rx, float ry, float rot, int large, int sweep, float x, float y)
{
	if (rx == 0 || ry == 0 || (x0 == x && y0 == y)) { add_seg(w, x0, y0, x, y); return; }
	rx = fabsf(rx); ry = fabsf(ry);
	float phi = rot * (float)M_PI / 180, cp = cosf(phi), sp = sinf(phi);
	float dx = (x0 - x) / 2, dy = (y0 - y) / 2;
	float x1p = cp * dx + sp * dy, y1p = -sp * dx + cp * dy;
	float lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
	if (lam > 1) { float s = sqrtf(lam); rx *= s; ry *= s; }
	float num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
	float den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
	float co = den > 0 ? sqrtf(fmaxf(0, num / den)) : 0;
	if (large == sweep) co = -co;
	float cxp = co * rx * y1p / ry, cyp = -co * ry * x1p / rx;
	float cx = cp * cxp - sp * cyp + (x0 + x) / 2, cy = sp * cxp + cp * cyp + (y0 + y) / 2;
	float th1 = atan2f((y1p - cyp) / ry, (x1p - cxp) / rx);
	float th2 = atan2f((-y1p - cyp) / ry, (-x1p - cxp) / rx);
	float dth = th2 - th1;
	if (sweep && dth < 0) dth += 2 * (float)M_PI;
	if (!sweep && dth > 0) dth -= 2 * (float)M_PI;
	int n = (int)ceilf(fabsf(dth) / 0.2f);
	if (n < 4) n = 4;
	float px = x0, py = y0;
	for (int i = 1; i <= n; i++) {
		float th = th1 + dth * (float)i / (float)n;
		float ex = rx * cosf(th), ey = ry * sinf(th);
		float qx = cp * ex - sp * ey + cx, qy = sp * ex + cp * ey + cy;
		if (i == n) { qx = x; qy = y; }
		add_seg(w, px, py, qx, qy);
		px = qx; py = qy;
	}
}

static void path(struct work *w, const char *d, const char *end)
{
	float cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;   /* current point, start of the piece, last control point */
	char cmd = 0, prev = 0;
	const char *p = d;
	while (p < end) {
		while (p < end && (*p == ' ' || *p == ',')) p++;
		if (p >= end) break;
		if (isalpha((unsigned char)*p)) cmd = *p++;
		else if (!cmd) return;
		int rel = islower((unsigned char)cmd) != 0;
		char C = (char)toupper((unsigned char)cmd);
		float v[7];
		switch (C) {
		case 'Z':
			add_seg(w, cx, cy, sx, sy);
			cx = sx; cy = sy;
			prev = 'Z';
			cmd = 0;
			continue;
		case 'M': case 'L':
			if (!number(&p, &v[0]) || !number(&p, &v[1])) return;
			if (rel) { v[0] += cx; v[1] += cy; }
			if (C == 'M') { sx = v[0]; sy = v[1]; cmd = rel ? 'l' : 'L'; }
			else add_seg(w, cx, cy, v[0], v[1]);
			cx = v[0]; cy = v[1];
			break;
		case 'H':
			if (!number(&p, &v[0])) return;
			if (rel) v[0] += cx;
			add_seg(w, cx, cy, v[0], cy);
			cx = v[0];
			break;
		case 'V':
			if (!number(&p, &v[0])) return;
			if (rel) v[0] += cy;
			add_seg(w, cx, cy, cx, v[0]);
			cy = v[0];
			break;
		case 'C': case 'S': {
			int n = C == 'C' ? 6 : 4;
			for (int i = 0; i < n; i++) if (!number(&p, &v[i])) return;
			if (rel) for (int i = 0; i < n; i += 2) { v[i] += cx; v[i + 1] += cy; }
			float x1, y1, x2, y2, x3, y3;
			if (C == 'C') { x1 = v[0]; y1 = v[1]; x2 = v[2]; y2 = v[3]; x3 = v[4]; y3 = v[5]; }
			else {
				x1 = (prev == 'C' || prev == 'S') ? 2 * cx - lcx : cx;
				y1 = (prev == 'C' || prev == 'S') ? 2 * cy - lcy : cy;
				x2 = v[0]; y2 = v[1]; x3 = v[2]; y3 = v[3];
			}
			cubic(w, cx, cy, x1, y1, x2, y2, x3, y3);
			lcx = x2; lcy = y2; cx = x3; cy = y3;
			break;
		}
		case 'A': {
			int large, sweep;
			if (!number(&p, &v[0]) || !number(&p, &v[1]) || !number(&p, &v[2]) || !flag(&p, &large) || !flag(&p, &sweep) ||
			    !number(&p, &v[3]) || !number(&p, &v[4])) return;
			if (rel) { v[3] += cx; v[4] += cy; }
			arc(w, cx, cy, v[0], v[1], v[2], large, sweep, v[3], v[4]);
			cx = v[3]; cy = v[4];
			break;
		}
		default:
			return;
		}
		prev = C;
	}
}

static void polygon_rrect(struct work *w, float x, float y, float rw, float rh, float r)
{
	if (r > rw / 2) r = rw / 2;
	if (r > rh / 2) r = rh / 2;
	if (r <= 0) {
		add_seg(w, x, y, x + rw, y); add_seg(w, x + rw, y, x + rw, y + rh);
		add_seg(w, x + rw, y + rh, x, y + rh); add_seg(w, x, y + rh, x, y);
		return;
	}
	char d[400];
	snprintf(d, sizeof d, "M%g %gh%gA%g %g 0 0 1 %g %gv%gA%g %g 0 0 1 %g %gh%gA%g %g 0 0 1 %g %gv%gA%g %g 0 0 1 %g %gz",
	         x + r, y, rw - 2 * r, r, r, x + rw, y + r, rh - 2 * r, r, r, x + rw - r, y + rh, -(rw - 2 * r), r, r, x, y + rh - r,
	         -(rh - 2 * r), r, r, x + r, y);
	path(w, d, d + strlen(d));
}

static void parse_ops(struct work *w, const char *ops)
{
	const char *p = ops;
	while (*p) {
		const char *end = strchr(p, '|');
		if (!end) end = p + strlen(p);
		char kind = *p;
		const char *a = p + 1;
		float v[5] = { 0 };
		switch (kind) {
		case 'P':
			path(w, a, end);
			break;
		case 'R': case 'F': {
			int n = 0;
			while (n < 5 && number(&a, &v[n])) n++;
			if (n < 4) break;
			if (kind == 'R') polygon_rrect(w, v[0], v[1], v[2], v[3], n > 4 ? v[4] : 0);
			else if (w->nsh < 8) w->sh[w->nsh++] = (struct shape){ 'F', v[0], v[1], v[2], v[3], n > 4 ? v[4] : 0 };
			break;
		}
		case 'G': {
			float x, y;
			while (w->npoly < 12 && number(&a, &x) && number(&a, &y)) { w->poly[w->npoly][0] = x * w->k; w->poly[w->npoly][1] = y * w->k; w->npoly++; }
			break;
		}
		case 'C': case 'D': {
			int n = 0;
			while (n < 3 && number(&a, &v[n])) n++;
			if (n < 3) break;
			if (kind == 'C') {
				float px = v[0] + v[2], py = v[1];
				for (int i = 1; i <= 48; i++) {
					float t = (float)i / 48 * 2 * (float)M_PI, x = v[0] + v[2] * cosf(t), y = v[1] + v[2] * sinf(t);
					add_seg(w, px, py, x, y);
					px = x; py = y;
				}
			} else if (w->nsh < 8) w->sh[w->nsh++] = (struct shape){ 'D', v[0], v[1], v[2], 0, 0 };
			break;
		}
		}
		p = *end ? end + 1 : end;
	}
}

/* ---- the coverage pictures, kept ---------------------------------------------------------------------------------------- */

struct cached { int icon, size; uint8_t *cov; };
#define CACHE 96
static struct cached cache[CACHE];
static int cache_next;

/* The square of the distance to a line piece (ql: one part of the length squared; 0 for a point). */
static inline float seg_d2(float qx, float qy, float dx, float dy, float ql)
{
	float t = (qx * dx + qy * dy) * ql;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	float ex = qx - t * dx, ey = qy - t * dy;
	return ex * ex + ey * ey;
}

/* The pixels from A to B, with REACH around them, inside 0..SIZE. */
static void reached(float a, float b, float reach, int size, int *from, int *to)
{
	float l = fminf(a, b) - reach - 0.5f, h = fmaxf(a, b) + reach + 0.5f;
	*from = l <= 0 ? 0 : l >= (float)size ? size : (int)l;
	*to = h <= 0 ? 0 : h >= (float)size ? size : (int)h;
}

static uint8_t *make_coverage(int icon, int size)
{
	size_t n = (size_t)size * (size_t)size;
	uint8_t *cov = malloc(n);
	float *near = malloc(n * sizeof *near);                      /* for each pixel: the nearest line piece, squared; then the coverage */
	struct work *w = calloc(1, sizeof *w);
	if (!cov || !near || !w) { free(cov); free(near); free(w); return NULL; }
	w->k = (float)size / 24.0f;
	parse_ops(w, defs[icon].ops);
	float reach = defs[icon].stroke * w->k / 2 + 0.5f;           /* a pixel this far from every piece has nothing of the stroke */
	for (size_t i = 0; i < n; i++) near[i] = 1e9f;
	for (int i = 0; i < w->nseg; i++) {                          /* each piece only where it reaches */
		const struct seg *s = &w->seg[i];
		float dx = s->x1 - s->x0, dy = s->y1 - s->y0, l2 = dx * dx + dy * dy, ql = l2 > 0 ? 1 / l2 : 0;
		int x0, x1, y0, y1;
		reached(s->x0, s->x1, reach, size, &x0, &x1);
		reached(s->y0, s->y1, reach, size, &y0, &y1);
		for (int y = y0; y < y1; y++) {
			float *row = near + (size_t)y * (size_t)size, qy = (float)y + 0.5f - s->y0;
			for (int x = x0; x < x1; x++) {
				float d2 = seg_d2((float)x + 0.5f - s->x0, qy, dx, dy, ql);
				row[x] = d2 < row[x] ? d2 : row[x];
			}
		}
	}
	for (size_t i = 0; i < n; i++) near[i] = near[i] < reach * reach ? reach - sqrtf(near[i]) : 0;
	for (int i = 0; i < w->nsh; i++) {
		const struct shape *s = &w->sh[i];
		float k = w->k, hx = s->c * k / 2, hy = s->d * k / 2, r = fminf(s->r * k, fminf(hx, hy));
		int disc = s->kind == 'D', x0, x1, y0, y1;
		reached((s->a - (disc ? s->c : 0)) * k, (s->a + s->c) * k, 0.5f, size, &x0, &x1);
		reached((s->b - (disc ? s->c : 0)) * k, (s->b + (disc ? s->c : s->d)) * k, 0.5f, size, &y0, &y1);
		for (int y = y0; y < y1; y++)
			for (int x = x0; x < x1; x++) {
				float *at = near + (size_t)y * (size_t)size + x, fx = (float)x + 0.5f, fy = (float)y + 0.5f, d;
				if (disc) d = hypotf(fx - s->a * k, fy - s->b * k) - s->c * k;
				else {
					float qx = fabsf(fx - (s->a * k + hx)) - (hx - r), qy = fabsf(fy - (s->b * k + hy)) - (hy - r);
					d = hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - r;
				}
				if (0.5f - d > *at) *at = 0.5f - d;
			}
	}
	for (int y = 0; w->npoly >= 3 && y < size; y++)              /* the polygon: inside by crossings, soft edge by the distance to it */
		for (int x = 0; x < size; x++) {
			float *at = near + (size_t)y * (size_t)size + x, fx = (float)x + 0.5f, fy = (float)y + 0.5f, d2 = 1e9f;
			int in = 0;
			for (int i = 0, j = w->npoly - 1; i < w->npoly; j = i++) {
				float x0 = w->poly[j][0], y0 = w->poly[j][1], x1 = w->poly[i][0], y1 = w->poly[i][1];
				if ((y1 > fy) != (y0 > fy) && fx < (x0 - x1) * (fy - y1) / (y0 - y1) + x1) in = !in;
				float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
				d2 = fminf(d2, seg_d2(fx - x0, fy - y0, dx, dy, l2 > 0 ? 1 / l2 : 0));
			}
			*at = fmaxf(*at, in ? 0.5f + sqrtf(d2) : 0.5f - sqrtf(d2));
		}
	for (size_t i = 0; i < n; i++) cov[i] = (uint8_t)((near[i] < 1 ? near[i] : 1) * 255.0f + 0.5f);
	free(near);
	free(w);
	return cov;
}

void vk_icon(struct vk_canvas *c, int icon, int x, int y, int size, uint32_t col)
{
	if (icon < 0 || icon >= VK_ICON_COUNT || !defs[icon].ops || size < 4 || size > 512) return;
	struct vk_clip b = { x, y, x + size, y + size }, k;
	if (c->page && vk_note(c, vk_mix(8, vk_two(icon, size)), b, (struct vk_clip){ 0 }, col)) return;
	if (!vk_next(c, &(int){ 0 }, b, &k)) return;                 /* nothing of it is to be seen: its drawing is not made */
	for (int i = 0; i < CACHE; i++)
		if (cache[i].cov && cache[i].icon == icon && cache[i].size == size) { vk_mask_put(c, cache[i].cov, size, size, x, y, col); return; }
	uint8_t *cov = make_coverage(icon, size);
	if (!cov) return;
	struct cached *slot = &cache[cache_next];
	cache_next = (cache_next + 1) % CACHE;
	free(slot->cov);
	*slot = (struct cached){ icon, size, cov };
	vk_mask_put(c, cov, size, size, x, y, col);
}

void vk_battery(struct vk_canvas *c, int x, int y, int size, int percent, uint32_t col)
{
	vk_icon(c, VK_ICON_BATTERY, x, y, size, col);
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	float k = (float)size / 24.0f;
	float w = 11.5f * (float)percent / 100.0f;
	if (percent > 0 && w < 1.2f) w = 1.2f;
	if (w > 0) vk_rrect(c, (float)x + 4.5f * k, (float)y + 9.5f * k, w * k, 5.0f * k, 1.0f * k, col);
}
