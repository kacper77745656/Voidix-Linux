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

const struct look_wallpaper look_wallpapers[] = {
	{ "slant", "Slant", WP_SLANT },
	{ "smoke", "Smoke", WP_SMOKE },
	{ "night", "Night", WP_NIGHT },
};
const int look_nwallpapers = sizeof look_wallpapers / sizeof look_wallpapers[0];

int look_wallpaper_kind(const char *id)
{
	for (int i = 0; i < look_nwallpapers; i++) if (!strcmp(look_wallpapers[i].id, id)) return look_wallpapers[i].kind;
	return -1;
}

void look_defaults(struct look *l)
{
	memset(l, 0, sizeof *l);
	l->size = LOOK_SIZE_DEFAULT;
	l->icons = LOOK_ICONS_DEFAULT;
	l->opacity = 100;
	snprintf(l->wallpaper, sizeof l->wallpaper, "slant");
}

int look_read(const char *dir, struct look *l)
{
	look_defaults(l);
	char p[600];
	snprintf(p, sizeof p, "%s/look", dir);
	FILE *f = fopen(p, "re");
	if (!f) return -1;
	char line[700];
	for (int n = 0; n < 32 && fgets(line, sizeof line, f); n++) {
		line[strcspn(line, "\n")] = 0;
		char *v = strchr(line, ' ');
		if (!v) continue;
		*v++ = 0;
		if (!strcmp(line, "style")) l->bar = !strcmp(v, "bar");
		else if (!strcmp(line, "apps")) l->left = !strcmp(v, "left");
		else if (!strcmp(line, "size")) { int s = atoi(v); if (s >= LOOK_SIZE_MIN && s <= LOOK_SIZE_MAX) l->size = s; }
		else if (!strcmp(line, "icons")) { int s = atoi(v); if (s >= LOOK_ICONS_MIN && s <= LOOK_ICONS_MAX) l->icons = s; }
		else if (!strcmp(line, "opacity")) { int o = atoi(v); if (o >= 0 && o <= 100) l->opacity = o; }
		else if (!strcmp(line, "wallpaper")) { if (!strcmp(v, "picture") || look_wallpaper_kind(v) >= 0) snprintf(l->wallpaper, sizeof l->wallpaper, "%s", v); }
		else if (!strcmp(line, "theme")) l->dark = !strcmp(v, "dark");
		else if (!strcmp(line, "picture")) snprintf(l->picture, sizeof l->picture, "%s", v);
	}
	fclose(f);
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
	char p[600], text[1024];
	snprintf(p, sizeof p, "%s/look", dir);
	int n = snprintf(text, sizeof text, "style %s\napps %s\nsize %d\nicons %d\nopacity %d\nwallpaper %s\ntheme %s\n%s%s%s",
	                 l->bar ? "bar" : "pill", l->left ? "left" : "centre", l->size, l->icons, l->opacity, l->wallpaper, l->dark ? "dark" : "light",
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
