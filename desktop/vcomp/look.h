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
 *   wallpaper ID           (slant, one of the built-in ones below, or picture)
 *   theme light|dark       (2026-11-24, maintainer: Light/Dark in Personalisation; so far only Writer's paper follows it)
 *   picture PATH           (only for Settings: which of the user's pictures the wallpaper was made from)
 *
 * Anything missing or out of range is the default: pill, centre, 56, 100, 100, slant, light. Shared by vcomp, vshell and Settings. */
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
};

/* The built-in wallpapers: the mock-up's slant (the default), Smoke and Night (maintainer, 2026-11-22: "dark themed and
   minimalistic"; of seven he kept these two, drawn sharp). `kind` is what draw_wallpaper() draws. An id that is no longer
   here (the removed "waves-..." ones, dunes, dusk, glow, shapes, hills) reads as the default. */
struct look_wallpaper { const char *id, *name; int kind; };
extern const struct look_wallpaper look_wallpapers[];
extern const int look_nwallpapers;
int look_wallpaper_kind(const char *id);          /* the kind of a built-in id; -1 for "picture" or an unknown id */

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
