/* The lock screen (see lock.h). */
#define _GNU_SOURCE
#include "lock.h"
#include "crypto.h"
#include "font.h"
#include "luks2.h"
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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
	l->typed = 1;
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

void lock_draw(struct lockscreen *l, struct screen *s, const struct kbd *kb, int xoff, int full)
{
	draw_unlock(s, l->pw, l->pwlen, l->busy, kb && kb->caps, l->msg, xoff, full);
}

/* ---- checking the password --------------------------------------------- */

/* What stands in the way of a check (NULL: nothing). */
static const char *ready(struct lockscreen *l)
{
	char uuid[64];
	if (!l->crypto_ready && crypto_init()) return "Cannot check the password";
	l->crypto_ready = 1;
	if (l->disk[0]) return NULL;
	luks2_boot_option("voidix.disk", uuid, sizeof uuid);
	return uuid[0] && !luks2_find(uuid, l->disk, sizeof l->disk) ? NULL : "Cannot find the Voidix disk";
}

void lock_prepare(struct lockscreen *l, long long now)
{
	if (l->typed && l->active && l->pwlen && !l->submit) {
		if (!l->memory_until && !ready(l)) luks2_prepare(l->disk);
		l->memory_until = now + 10000;
	} else if (l->memory_until && now >= l->memory_until) {
		argon2_forget();
		l->memory_until = 0;
	}
	l->typed = 0;
}

int lock_check(struct lockscreen *l)
{
	const char *why = ready(l);
	if (why) { l->msg = why; return 0; }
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
	l->memory_until = 0;                          /* (used up) */
	close(fd);
	wipe(key, sizeof key);
	if (kl < 0) { l->msg = "Not enough memory to check the password"; return 0; }
	if (kl == 0) { fprintf(stderr, "lock screen: wrong password\n"); return 0; }
	fprintf(stderr, "lock screen: unlocked\n");
	lock_clear(l);
	l->active = 0;
	return 1;
}
