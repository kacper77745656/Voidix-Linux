/* The lock screen (see lock.h). */
#define _GNU_SOURCE
#include "lock.h"
#include "crypto.h"
#include "font.h"
#include "luks2.h"
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define BG   RGB(0x1b, 0x1f, 0x2a)
#define DOT  RGB(0xd6, 0xdb, 0xe6)
#define DIM  RGB(0x78, 0x84, 0x9c)
#define BUSY RGB(0x4a, 0x54, 0x68)

void lock_clear(struct lockscreen *l)
{
	wipe(l->pw, sizeof l->pw);
	l->pwlen = 0;
}

void lock_show(struct lockscreen *l)
{
	lock_clear(l);
	l->active = 1;
	fprintf(stderr, "lock screen shown\n");
	l->busy = l->submit = 0;
	l->msg = NULL;
	l->shake_start = 0;
}

void lock_key(struct lockscreen *l, const struct kbd_event *e)
{
	if (l->busy || l->shake_start) return;
	if (e->key == KEY_ENTER || e->key == KEY_KPENTER) {
		if (l->pwlen) l->submit = 1;
		return;
	}
	if (e->key == KEY_BACKSPACE) {
		while (l->pwlen && ((unsigned char)l->pw[l->pwlen - 1] & 0xc0) == 0x80) l->pw[--l->pwlen] = 0;
		if (l->pwlen) l->pw[--l->pwlen] = 0;
		l->msg = NULL;
		return;
	}
	if (e->key == KEY_ESC || ((e->mods & MOD_CTRL) && e->cp == 'u')) { lock_clear(l); return; }
	if (!e->cp || (e->mods & (MOD_CTRL | MOD_ALT))) return;
	char b[4];
	int n;
	uint32_t c = e->cp;
	if (c < 0x80) { b[0] = c; n = 1; }
	else if (c < 0x800) { b[0] = 0xc0 | (c >> 6); b[1] = 0x80 | (c & 63); n = 2; }
	else { b[0] = 0xe0 | (c >> 12); b[1] = 0x80 | ((c >> 6) & 63); b[2] = 0x80 | (c & 63); n = 3; }
	if (l->pwlen + (size_t)n < sizeof l->pw - 1) { memcpy(l->pw + l->pwlen, b, n); l->pwlen += n; }
	l->msg = NULL;
}

static int count_chars(const char *s, size_t n)
{
	int c = 0;
	for (size_t i = 0; i < n; i++) if (((unsigned char)s[i] & 0xc0) != 0x80) c++;
	return c;
}

void lock_draw(struct lockscreen *l, struct screen *s, const struct kbd *kb, int xoff, int full)
{
	int cy = s->height / 2;
	int r = s->height / 150 > 6 ? s->height / 150 : 6;
	int gap = r * 16 / 5;
	if (full) fill_rect(s, 0, 0, s->width, s->height, BG);
	else fill_rect(s, 0, cy - 4 * r, s->width, 4 * r + 4 * FONT_H, BG);
	int n = count_chars(l->pw, l->pwlen);
	if (n > 24) n = 24;
	int w = n ? (n - 1) * gap : 0;
	for (int i = 0; i < n; i++)
		fill_circle(s, s->width / 2 - w / 2 + i * gap + xoff, cy, r, l->busy ? BUSY : DOT);
	int lw = 10 * gap;
	fill_rect(s, s->width / 2 - lw / 2, cy + 3 * r, lw, 2, BUSY);
	int ty = cy + 3 * r + FONT_H;
	if (l->msg) {
		draw_text(s, s->width / 2 - text_width(l->msg) / 2, ty, l->msg, DIM, NO_BG);
		ty += FONT_H + FONT_H / 2;
	}
	if (kb && kb->caps) draw_text(s, s->width / 2 - text_width("Caps Lock") / 2, ty, "Caps Lock", DIM, NO_BG);
}

/* ---- checking the password --------------------------------------------- */

static void get_cmdline_arg(const char *name, char *out, size_t n)
{
	out[0] = 0;
	FILE *f = fopen("/proc/cmdline", "r");
	if (!f) return;
	char buf[4096];
	size_t len = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[len] = 0;
	size_t nl = strlen(name);
	for (char *tok = strtok(buf, " \n"); tok; tok = strtok(NULL, " \n"))
		if (!strncmp(tok, name, nl) && tok[nl] == '=') { snprintf(out, n, "%s", tok + nl + 1); return; }
}

static int find_disk(const char *uuid, char *path, size_t n)
{
	DIR *d = opendir("/sys/class/block");
	if (!d) return -1;
	struct dirent *e;
	int found = -1;
	while (found && (e = readdir(d))) {
		const char *nm = e->d_name;
		if (nm[0] == '.' || !strncmp(nm, "dm-", 3) || !strncmp(nm, "loop", 4) ||
		    !strncmp(nm, "ram", 3) || !strncmp(nm, "zram", 4)) continue;
		char p[300];
		snprintf(p, sizeof p, "/dev/%s", nm);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		if (luks2_probe(fd, uuid) == 1) { snprintf(path, n, "%s", p); found = 0; }
		close(fd);
	}
	closedir(d);
	return found;
}

int lock_check(struct lockscreen *l)
{
	if (!l->crypto_ready) {
		if (crypto_init()) { l->msg = "Cannot check the password"; return 0; }
		l->crypto_ready = 1;
	}
	if (!l->disk[0]) {
		char uuid[64];
		get_cmdline_arg("voidix.disk", uuid, sizeof uuid);
		if (!uuid[0] || find_disk(uuid, l->disk, sizeof l->disk)) {
			l->msg = "Cannot find the Voidix disk";
			return 0;
		}
	}
	int fd = open(l->disk, O_RDONLY | O_CLOEXEC);
	if (fd < 0) { l->msg = "Cannot open the disk"; return 0; }
	static char err[160];
	struct luks2 h;
	if (luks2_read(fd, &h, err, sizeof err)) {
		fprintf(stderr, "lock: header: %s\n", err);
		close(fd);
		l->msg = "The disk's encryption header is damaged";
		return 0;
	}
	uint8_t key[LUKS2_MAX_KEY];
	int slot = -1;
	int kl = luks2_unlock(fd, &h, l->pw, l->pwlen, key, &slot);
	close(fd);
	wipe(key, sizeof key);
	if (kl < 0) { l->msg = "Not enough memory to check the password"; return 0; }
	if (kl == 0) { fprintf(stderr, "lock screen: wrong password\n"); return 0; }
	fprintf(stderr, "lock screen: unlocked\n");
	lock_clear(l);
	l->active = 0;
	return 1;
}
