/* The desktop's look: reading and writing LOOK_DIR/look and the prepared wallpaper picture (see look.h). */
#define _GNU_SOURCE
#include "look.h"
#include "draw.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const struct look_wallpaper look_wallpapers[WP_COUNT] = {
	{ "smoke", "Smoke" },
	{ "slant", "Slant" },
	{ "night", "Night" },
	{ "mountains", "Mountains" },
	{ "ridge", "Ridge" },
	{ "fold", "Fold" },
};

int look_wallpaper_kind(const char *id)
{
	for (int index = 0; index < WP_COUNT; index++)
		if (!strcmp(look_wallpapers[index].id, id)) return index;
	return -1;
}

void look_defaults(struct look *l)
{
	memset(l, 0, sizeof *l);
	l->size = LOOK_SIZE_DEFAULT;
	l->icons = LOOK_ICONS_DEFAULT;
	l->opacity = LOOK_OPACITY;
	l->bar = 1;
	snprintf(l->wallpaper, sizeof l->wallpaper, "%s", look_wallpapers[0].id);
	l->speed = 1;
	l->corners = 2;
	l->pill = LOOK_PILL_DEFAULT;
	l->pilltext = LOOK_PILLTEXT_DEFAULT;
	l->accent = LOOK_ACCENT_DEFAULT;
	l->menus = LOOK_MENUS_DEFAULT;
	l->openmax = 1;
}

const uint32_t look_swatches[4][10] = {
	{ LOOK_PILL_DEFAULT, 0x000000, 0x1b1d24, 0x22252d, 0x2b2b2e, 0x101a2e, 0x1a1030, 0x0f2422, 0x2a1418, 0x3a3f4d },   /* pill or bar: darks */
	{ LOOK_PILLTEXT_DEFAULT, 0xffffff, 0xc9ced9, 0x8fb4ee, 0x9fe3ff, 0xb5f0e6, 0xd9c8ff, 0xffc4e1, 0xffe0a3, 0x12141a },   /* its text: lights */
	{ LOOK_ACCENT_DEFAULT, 0x2456c9, 0x58b4ea, 0x2ec4b6, 0x3aa76d, 0x7d5bd6, 0xd6338f, 0xc0392b, 0xf2a93b, 0x8c93a3 },   /* accent */
	{ LOOK_MENUS_DEFAULT, 0x101114, 0x1e2026, 0x24272f, 0x2b2b2e, 0x141d30, 0x1e1630, 0x132826, 0x2a181c, 0x3a3f4d },   /* menus and panels */
};

/* Cobalt/Sky/Ice and Magenta/Amber/Turquoise (maintainer, 2026-12-15). */
static const uint32_t dot_sets[2][3] = {
	{ 0x4a729e, 0x7192b5, 0xa3b7cc },
	{ 0xd6338f, 0xf2a93b, 0x2ec4b6 },
};

static uint32_t mix(uint32_t a, uint32_t b, int t)      /* t/256 of the way from a to b */
{
	uint32_t r = 0;
	for (int sh = 0; sh < 24; sh += 8) {
		int x = (int)(a >> sh & 255), y = (int)(b >> sh & 255);
		r |= (uint32_t)(x + (y - x) * t / 256) << sh;
	}
	return r;
}

uint32_t look_dot_colour(const struct look *l, int dot, int active, int hover, int down)
{
	if (dot < 0 || dot > 2) dot = 0;
	uint32_t c = dot_sets[l->buttons == LOOK_BTN_MAGENTA][dot];
	if (!active && !hover) return LOOK_DISABLED;
	if (down) return mix(c, 0x000000, 60);
	if (hover) return mix(c, 0xffffff, 50);
	return c;
}

int look_dot_symbol(int dot, float line[2][4])
{
	static const float d = 3.0f, x = 2.6f;
	if (dot == LOOK_DOT_CLOSE) {
		line[0][0] = -x; line[0][1] = -x; line[0][2] = x; line[0][3] = x;
		line[1][0] = -x; line[1][1] = x; line[1][2] = x; line[1][3] = -x;
		return 2;
	}
	line[0][0] = -d; line[0][1] = 0; line[0][2] = d; line[0][3] = 0;
	if (dot == LOOK_DOT_MIN) return 1;
	line[1][0] = 0; line[1][1] = -d; line[1][2] = 0; line[1][3] = d;
	return 2;
}

uint32_t look_symbol_colour(uint32_t dot_colour) { return mix(dot_colour, 0x000000, 170); }

int look_corner_radius(const struct look *l)
{
	static const int r[4] = { 0, 6, 10, 16 };
	return r[l->corners >= 0 && l->corners <= 3 ? l->corners : 2];
}

/* Displace only the picture beyond the list end. Each push adds to the
   remaining displacement, then the next display frames ease it back to zero. */
int look_rebound(struct look_recoil *r, long long now, int duration, int excess, int limit)
{
	long long elapsed = now - r->start;
	int shift = 0;
	if (duration && elapsed < duration) {
		int left = duration - (int)elapsed;
		shift = r->peak * left * left / (duration * duration);
	}
	if (duration && excess) {
		shift -= excess / 3;
		if (shift < -limit) shift = -limit;
		if (shift > limit) shift = limit;
		r->peak = shift;
		r->start = now;
	}
	if (!shift) r->peak = 0;
	return shift;
}

int look_anim_ms(const struct look *l)
{
	if (l->anim == LOOK_ANIM_OFF) return 0;
	static const int base[3] = { 200, 250, 200 };            /* scale, fade: 0.2 s at normal; flow a little longer */
	int ms = l->anim == LOOK_ANIM_FLOW ? 380 : base[l->anim == LOOK_ANIM_FADE ? 2 : 0];
	return l->speed == 0 ? ms * 2 : l->speed == 2 ? ms * 3 / 5 : ms;
}

static int read_rgb(const char *v, uint32_t *out)
{
	if (strlen(v) != 6) return -1;
	char *end;
	unsigned long x = strtoul(v, &end, 16);
	if (*end) return -1;
	*out = (uint32_t)x;
	return 0;
}

int look_read(const char *dir, struct look *l)
{
	look_defaults(l);
	char p[600];
	snprintf(p, sizeof p, "%s/look", dir);
	FILE *f = fopen(p, "re");
	if (!f) return -1;
	char line[700];
	int palette = 1, legacy = 0;
	for (int n = 0; n < 64 && fgets(line, sizeof line, f); n++) {
		line[strcspn(line, "\n")] = 0;
		char *v = strchr(line, ' ');
		if (!v) continue;
		*v++ = 0;
		if (!strcmp(line, "style")) l->bar = strcmp(v, "pill") != 0;
		else if (!strcmp(line, "apps")) l->left = !strcmp(v, "left");
		else if (!strcmp(line, "size")) { int s = atoi(v); if (s >= LOOK_SIZE_MIN && s <= LOOK_SIZE_MAX) l->size = s; }
		else if (!strcmp(line, "icons")) { int s = atoi(v); if (s >= LOOK_ICONS_MIN && s <= LOOK_ICONS_MAX) l->icons = s; }
		else if (!strcmp(line, "opacity")) { int o = atoi(v); if (o >= 0 && o <= 100) l->opacity = o; }
		else if (!strcmp(line, "wallpaper")) {
			legacy = !strcmp(v, "slant") || !strcmp(v, "smoke") || !strcmp(v, "night");
			if (!strcmp(v, "picture") || look_wallpaper_kind(v) >= 0) snprintf(l->wallpaper, sizeof l->wallpaper, "%s", v);
		}
		else if (!strcmp(line, "palette")) palette = atoi(v);
		else if (!strcmp(line, "theme")) l->dark = !strcmp(v, "dark");
		else if (!strcmp(line, "picture")) snprintf(l->picture, sizeof l->picture, "%s", v);
		else if (!strcmp(line, "buttons")) l->buttons = !strcmp(v, "magenta") ? LOOK_BTN_MAGENTA : LOOK_BTN_COBALT;
		else if (!strcmp(line, "anim")) l->anim = !strcmp(v, "scale") ? LOOK_ANIM_SCALE : !strcmp(v, "fade") ? LOOK_ANIM_FADE : !strcmp(v, "off") ? LOOK_ANIM_OFF : LOOK_ANIM_FLOW;
		else if (!strcmp(line, "speed")) l->speed = !strcmp(v, "slow") ? 0 : !strcmp(v, "fast") ? 2 : 1;
		else if (!strcmp(line, "minimise")) l->min_shared = !strcmp(v, "shared");
		else if (!strcmp(line, "maximise")) l->max_gap = !strcmp(v, "gap");
		else if (!strcmp(line, "corners")) { if (v[0] >= '0' && v[0] <= '3' && !v[1]) l->corners = v[0] - '0'; }
		else if (!strcmp(line, "autohide")) l->autohide = !strcmp(v, "1");
		else if (!strcmp(line, "symbols")) l->symbols = !strcmp(v, "always") ? LOOK_SYM_ALWAYS : !strcmp(v, "hover") ? LOOK_SYM_HOVER : LOOK_SYM_OFF;
		else if (!strcmp(line, "openmax")) l->openmax = strcmp(v, "0") != 0;
		else if (!strcmp(line, "pill")) read_rgb(v, &l->pill);
		else if (!strcmp(line, "pilltext")) read_rgb(v, &l->pilltext);
		else if (!strcmp(line, "accent")) read_rgb(v, &l->accent);
		else if (!strcmp(line, "menus")) read_rgb(v, &l->menus);
	}
	fclose(f);
	/* Older Settings saved defaults as hex too. Once saved again, even an exact
	   match to an old colour (or a new choice of Fold) is a personal choice. */
	if (palette == 3) {
		if (l->pill == 0x1d1d1f) l->pill = LOOK_PILL_DEFAULT;
		if (l->menus == 0x1d1d1f) l->menus = LOOK_MENUS_DEFAULT;
	}
	if (palette < 3) {
		if (l->opacity == 100) l->opacity = LOOK_OPACITY;
		if (l->pill == 0x0c0d10) l->pill = LOOK_PILL_DEFAULT;
		if (l->pilltext == 0xe1e4e9) l->pilltext = LOOK_PILLTEXT_DEFAULT;
		if (l->menus == 0x131519) l->menus = LOOK_MENUS_DEFAULT;
	}
	if (palette < 2) {
		if (!strcmp(l->wallpaper, "fold")) strcpy(l->wallpaper, "smoke");
		if (l->pill == 0x191c21) l->pill = LOOK_PILL_DEFAULT;
		if (l->pilltext == 0xf1f4f9) l->pilltext = LOOK_PILLTEXT_DEFAULT;
		if (l->menus == 0x20242b) l->menus = LOOK_MENUS_DEFAULT;
		if (l->accent == 0x376ab1) l->accent = LOOK_ACCENT_DEFAULT;
	}
	if (palette < 2 && legacy) {
		if (l->pill == 0x12141a) l->pill = LOOK_PILL_DEFAULT;
		if (l->menus == 0x181a20) l->menus = LOOK_MENUS_DEFAULT;
		if (l->accent == 0x4a7ac4) l->accent = LOOK_ACCENT_DEFAULT;
	}
	return 0;
}

static int write_all(int fd, const void *buf, size_t n)
{
	const char *p = buf;
	while (n) {
		ssize_t w = write(fd, p, n);
		if (w < 0) { if (errno == EINTR) continue; return -1; }
		p += w; n -= (size_t)w;
	}
	return 0;
}

/* A new file next to the final one, then rename: the readers (inotify: IN_MOVED_TO) see the whole file or the old one. */
static int replace_file(const char *path, const void *a, size_t an, const void *b, size_t bn)
{
	char tmp[640];
	snprintf(tmp, sizeof tmp, "%s.new", path);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0) return -errno;
	if (write_all(fd, a, an) || (bn && write_all(fd, b, bn)) || fsync(fd)) { int e = errno; close(fd); unlink(tmp); return -e; }
	close(fd);
	if (rename(tmp, path)) { int e = errno; unlink(tmp); return -e; }
	return 0;
}

int look_write(const char *dir, const struct look *l)
{
	mkdir(dir, 0755);
	char p[600], text[1536];
	snprintf(p, sizeof p, "%s/look", dir);
	static const char *const anim[4] = { "flow", "scale", "fade", "off" }, *const speed[3] = { "slow", "normal", "fast" };
	int n = snprintf(text, sizeof text, "style %s\napps %s\nsize %d\nicons %d\nopacity %d\nwallpaper %s\ntheme %s\n"
	                 "buttons %s\nanim %s\nspeed %s\nminimise %s\nmaximise %s\ncorners %d\nautohide %d\nsymbols %s\nopenmax %d\n"
	                 "palette 4\npill %06x\npilltext %06x\naccent %06x\nmenus %06x\n%s%s%s",
	                 l->bar ? "bar" : "pill", l->left ? "left" : "centre", l->size, l->icons, l->opacity, l->wallpaper, l->dark ? "dark" : "light",
	                 l->buttons == LOOK_BTN_MAGENTA ? "magenta" : "cobalt", anim[l->anim >= 0 && l->anim < 4 ? l->anim : 0],
	                 speed[l->speed >= 0 && l->speed < 3 ? l->speed : 1], l->min_shared ? "shared" : "icon", l->max_gap ? "gap" : "full",
	                 l->corners >= 0 && l->corners <= 3 ? l->corners : 2, !!l->autohide,
	                 l->symbols == LOOK_SYM_ALWAYS ? "always" : l->symbols == LOOK_SYM_HOVER ? "hover" : "off", !!l->openmax,
	                 (unsigned)(l->pill & 0xffffff), (unsigned)(l->pilltext & 0xffffff), (unsigned)(l->accent & 0xffffff), (unsigned)(l->menus & 0xffffff),
	                 l->picture[0] ? "picture " : "", l->picture, l->picture[0] ? "\n" : "");
	if (n < 0 || (size_t)n >= sizeof text) return -EINVAL;
	return replace_file(p, text, (size_t)n, NULL, 0);
}

int look_picture_write(const char *path, const uint32_t *pix, int w, int h)
{
	if (w < 1 || h < 1 || w > LOOK_PICTURE_MAX || h > LOOK_PICTURE_MAX) return -EINVAL;
	uint8_t hd[12] = { 'V', 'X', 'W', 'P' };
	for (int i = 0; i < 4; i++) { hd[4 + i] = (uint8_t)((unsigned)w >> (8 * i)); hd[8 + i] = (uint8_t)((unsigned)h >> (8 * i)); }
	return replace_file(path, hd, sizeof hd, pix, (size_t)w * (size_t)h * 4);
}

uint32_t *look_picture_read(const char *path, int *w, int *h)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return NULL;
	uint8_t hd[12];
	struct stat st;
	if (fstat(fd, &st) || read(fd, hd, sizeof hd) != (ssize_t)sizeof hd || memcmp(hd, "VXWP", 4)) { close(fd); errno = EINVAL; return NULL; }
	unsigned W = 0, H = 0;
	for (int i = 0; i < 4; i++) { W |= (unsigned)hd[4 + i] << (8 * i); H |= (unsigned)hd[8 + i] << (8 * i); }
	if (W < 1 || H < 1 || W > LOOK_PICTURE_MAX || H > LOOK_PICTURE_MAX || st.st_size != (off_t)(12 + (size_t)W * H * 4)) {
		close(fd); errno = EINVAL; return NULL;
	}
	size_t n = (size_t)W * H * 4;
	uint32_t *pix = malloc(n);
	if (!pix) { close(fd); errno = ENOMEM; return NULL; }
	size_t got = 0;
	while (got < n) {
		ssize_t r = read(fd, (char *)pix + got, n - got);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) { free(pix); close(fd); errno = EINVAL; return NULL; }
		got += (size_t)r;
	}
	close(fd);
	*w = (int)W; *h = (int)H;
	return pix;
}
