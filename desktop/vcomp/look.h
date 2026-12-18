/* The desktop's look (maintainer, 2026-11-22: Settings' Personalisation page): pill or bar at the bottom, the apps centred or on
 * the left (bar only), the size of the pill or bar, how solid its background is, and the wallpaper. Kept in one small text
 * file, LOOK_DIR/look, written only by Settings (root); the shell (vshell) and the compositor (vcomp) read it at start and
 * again when it changes (inotify on LOOK_DIR). A wallpaper made from one of the user's pictures is LOOK_DIR/wallpaper, a
 * picture already decoded by Settings (see look_picture_*): the compositor never decodes the user's files itself.
 *
 *   style pill|bar
 *   apps centre|left
 *   size 40..80            (the height of the pill or bar in logical pixels; 56 is the mock-up's)
 *   icons 60..160          (the app icons in the pill or bar, in % of their normal size for that height; 100 is normal)
 *   opacity 0..100         (the background of the pill or bar; icons and text stay solid)
 *   palette 3              (m57 colours, explicit wallpaper choice)
 *   wallpaper ID           (smoke, one of the built-in ones below, or picture)
 *   theme light|dark       (2026-11-24, maintainer: Light/Dark in Personalisation; so far only Writer's paper follows it)
 *   picture PATH           (only for Settings: which of the user's pictures the wallpaper was made from)
 *
 * The redesign of 2026-12-15 (maintainer: no title strips, plain round window buttons, more to customise; BLUEPRINT):
 *   buttons cobalt|magenta (the window buttons' colours: Cobalt/Sky/Ice or Magenta/Amber/Turquoise)
 *   anim flow|scale|fade|off   (minimise, maximise and close; flow pours a window into its icon in the pill or bar)
 *   speed slow|normal|fast
 *   minimise icon|shared   (into the app's own icon, or into one spot: the middle of the pill or bar)
 *   maximise full|gap      (fill the screen above the pill or bar, or keep a small gap around the window)
 *   corners 0..3           (window corners: square, small, normal, large)
 *   autohide 0|1           (only with opacity 0: maximised windows reach the bottom edge, the pill or bar shows on hover/Super)
 *   pill RRGGBB, pilltext RRGGBB, accent RRGGBB, menus RRGGBB   (colours: the pill or bar, its text and icons, the accent
 *                          of every app and the shell, the menus and panels that open from the pill or bar)
 * Added the same day (maintainer, after trying it):
 *   symbols off|hover|always   (the window buttons' symbols: x, -, +; "hover": while the pointer is on one of the three)
 *   openmax 1|0            (an app's new main window opens maximised)
 *
 * Anything missing or out of range is the default: bar, centre, 56, 100, 92, smoke, light, cobalt, flow, normal, icon, full,
 * 2, 0, the colours below, off and 1. Shared by vcomp, vshell and Settings. */
#ifndef VCOMP_LOOK_H
#define VCOMP_LOOK_H
#include <stdint.h>
#include <stddef.h>

#define LOOK_DIR "/var/lib/voidix/look"
#define LOOK_SIZE_MIN 40
#define LOOK_SIZE_MAX 80
#define LOOK_SIZE_DEFAULT 56
#define LOOK_ICONS_MIN 60
#define LOOK_ICONS_MAX 160
#define LOOK_ICONS_DEFAULT 100

struct look {
	int bar;                       /* 0: the two pills, 1: one bar across the bottom */
	int left;                      /* bar only: the apps on the left (else centred) */
	int size;                      /* LOOK_SIZE_MIN..LOOK_SIZE_MAX */
	int icons;                     /* LOOK_ICONS_MIN..LOOK_ICONS_MAX: the app icons' size in % of normal */
	int opacity;                   /* 0..100 */
	char wallpaper[32];            /* an id of look_wallpapers[], or "picture" */
	int dark;                      /* theme dark (else light) */
	char picture[512];
	int buttons;                   /* LOOK_BTN_* */
	int anim;                      /* LOOK_ANIM_* */
	int speed;                     /* 0 slow, 1 normal, 2 fast */
	int min_shared;                /* minimise into one spot instead of the app's icon */
	int max_gap;                   /* maximise keeps a gap of LOOK_MAX_GAP around the window */
	int corners;                   /* 0..3: look_corner_radius */
	int autohide;                  /* asked for; in effect only while opacity is 0 (look_autohide) */
	uint32_t pill, pilltext, accent, menus;   /* 0xRRGGBB */
	int symbols;                   /* LOOK_SYM_* */
	int openmax;                   /* new main windows open maximised */
};
enum { LOOK_SYM_OFF, LOOK_SYM_HOVER, LOOK_SYM_ALWAYS };

enum { LOOK_BTN_COBALT, LOOK_BTN_MAGENTA };
enum { LOOK_ANIM_FLOW, LOOK_ANIM_SCALE, LOOK_ANIM_FADE, LOOK_ANIM_OFF };
#define LOOK_TOP 48
#define LOOK_SIDEBAR 216
#define LOOK_OPACITY 92
/* Fibonacci steps approximate the golden ratio in whole logical pixels. */
#define LOOK_TIGHT 5
#define LOOK_GAP 8
#define LOOK_INSET 13
#define LOOK_GROUP 21
#define LOOK_MARGIN 34

/* Width of a new floating window for a given height. Maximise, snap and
   user resize still own the actual geometry. */
#define LOOK_WIDTH(height) (((height) * 1618 + 500) / 1000)
#define LOOK_BG 0x0d0d0f
#define LOOK_PANEL 0x1d1d1f
#define LOOK_TILE 0x2c2c2e
#define LOOK_FIELD LOOK_TILE
/* vkit blends these over the actual fill. GPU-only solid colours below
   are the same strokes precomposed on the surface and elevated surface. */
#define LOOK_HAIRLINE 0x14ffffffu   /* 8% white */
#define LOOK_DIVIDER 0x0dffffffu    /* 5% white */
#define LOOK_LINE 0x2f2f31
#define LOOK_BORDER 0x3d3d3f
#define LOOK_TEXT 0xf5f5f7
#define LOOK_MUTED 0xa1a1a6
#define LOOK_DISABLED 0x6e6e73
#define LOOK_SELECTED 0x203047
#define LOOK_LIGHT 0x91afd1
#define LOOK_DANGER 0x933f46       /* destructive button fill */
#define LOOK_ERROR 0xffa6a6        /* error text and icons on charcoal */
#define LOOK_PILL_DEFAULT     LOOK_PANEL
#define LOOK_PILLTEXT_DEFAULT LOOK_TEXT
#define LOOK_ACCENT_DEFAULT   0x39597e
#define LOOK_MENUS_DEFAULT    LOOK_PANEL
#define LOOK_MAX_GAP 8                 /* logical pixels around a maximised window with "maximise gap" */

/* The window buttons (plain round dots, no symbols, on the left: close, maximise, minimise (maintainer 2026-12-15; the colours stay in their places)), in logical pixels:
   the first dot's centre is LOOK_DOT_X from the window's left edge, the next ones LOOK_DOT_STEP further on; LOOK_DOTS_W is
   the room an app leaves for them at the left of its top row. Shared by the compositor (apps it draws them for) and vwin. */
#define LOOK_DOT_D 13
#define LOOK_DOT_STEP LOOK_GROUP
#define LOOK_DOT_X 18
#define LOOK_DOTS_W 82
enum { LOOK_DOT_CLOSE, LOOK_DOT_MAX, LOOK_DOT_MIN };
/* A dot's colour (0xRRGGBB): its set's colour for the active window, a quiet grey for the others; hover lightens it. */
uint32_t look_dot_colour(const struct look *l, int dot, int active, int hover, int down);
/* The symbol on a dot, when look_symbols_on: up to 2 lines (x0, y0, x1, y1 in logical px from the dot's centre, 1.5 px
   thick), how many; and its colour, a dark shade of the dot's. any_hover: the pointer is on one of the window's three. */
int look_dot_symbol(int dot, float line[2][4]);
uint32_t look_symbol_colour(uint32_t dot_colour);
static inline int look_symbols_on(const struct look *l, int any_hover) { return l->symbols == LOOK_SYM_ALWAYS || (l->symbols == LOOK_SYM_HOVER && any_hover); }
#define LOOK_SYM_THICK 1.5f
int look_corner_radius(const struct look *l);      /* logical pixels: 0, 6, 10, 16 */
struct look_recoil {
	int peak;
	long long start;
};
int look_rebound(struct look_recoil *r, long long now, int duration, int excess, int limit);
int look_anim_ms(const struct look *l);            /* 0 when off */
static inline int look_autohide(const struct look *l) { return l->autohide && l->opacity == 0; }
/* The ready colours Settings offers for each colour (maintainer: swatches plus Custom), the default first. */
enum { LOOK_COL_PILL, LOOK_COL_PILLTEXT, LOOK_COL_ACCENT, LOOK_COL_MENUS };
extern const uint32_t look_swatches[4][10];

#define LOOK_ART_DIR "/usr/share/voidix/wallpapers"
enum { WP_COUNT = 6 };
struct look_wallpaper { const char *id, *name; };
extern const struct look_wallpaper look_wallpapers[WP_COUNT];
int look_wallpaper_kind(const char *id);

void look_defaults(struct look *l);
/* Read DIR/look (defaults for anything missing). 0 if the file was there. */
int look_read(const char *dir, struct look *l);
/* Write DIR/look in one go (a new file, then rename): readers never see half a file. 0 or -errno. */
int look_write(const char *dir, const struct look *l);

/* The prepared picture, DIR/wallpaper: "VXWP" w h (little-endian 32-bit), then w*h pixels 0x00RRGGBB, top row first. */
#define LOOK_PICTURE_MAX 8192
int look_picture_write(const char *path, const uint32_t *pix, int w, int h);
/* Read it; NULL (and errno) if it is missing, damaged or too big. The caller frees the pixels. */
uint32_t *look_picture_read(const char *path, int *w, int *h);

#endif
