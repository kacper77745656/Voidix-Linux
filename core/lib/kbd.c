/* Keyboards via evdev with the UK or US layout. See kbd.h. */
#define _GNU_SOURCE
#include "kbd.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/input.h>
#include "keyboard.h"

static int us;                             /* the layout: US instead of UK */
void kbd_layout(int is_us) { us = is_us; }

static int test_bit(const unsigned long *a, int bit)
{
	return (a[bit / (8 * sizeof *a)] >> (bit % (8 * sizeof *a))) & 1;
}

static void set_led(int fd, int on)
{
	struct input_event ev[2] = { { .type = EV_LED, .code = LED_CAPSL, .value = on },
				     { .type = EV_SYN, .code = SYN_REPORT } };
	if (write(fd, ev, sizeof ev) < 0) { /* not every device has LEDs */ }
}

/* Open one event device if it is a keyboard. */
/* Is eventN a keyboard? Decided from sysfs without opening the device:
   opening an input device wakes it up (the touchscreen and touchpad power
   on over I2C), which costs time at startup for nothing. */
static int sysfs_is_keyboard(const char *name)
{
	char path[96], buf[1024];
	snprintf(path, sizeof path, "/sys/class/input/%s/device/capabilities/key", name);
	FILE *f = fopen(path, "r");
	if (!f) return 1;                         /* unknown: let EVIOCGBIT decide */
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = 0;
	/* Space-separated hex words, most significant first; the last word
	   holds key codes 0-63 (KEY_ENTER 28, KEY_A 30, KEY_SPACE 57). */
	char *last = buf;
	for (char *p = buf; *p; p++) if (*p == ' ' && p[1] && p[1] != '\n') last = p + 1;
	unsigned long long w = strtoull(last, NULL, 16);
	return (w >> KEY_ENTER & 1) && (w >> KEY_A & 1) && (w >> KEY_SPACE & 1);
}

static void try_add(struct kbd *k, const char *name)
{
	if (strncmp(name, "event", 5) || k->n >= KBD_MAX) return;
	if (!sysfs_is_keyboard(name)) return;
	char path[64];
	snprintf(path, sizeof path, "/dev/input/%s", name);
	int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) return;
	unsigned long keys[(KEY_MAX + 1) / (8 * sizeof(long)) + 1] = { 0 };
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 ||
	    !test_bit(keys, KEY_A) || !test_bit(keys, KEY_ENTER) || !test_bit(keys, KEY_SPACE)) {
		close(fd);
		return;
	}
	struct stat st, o;
	fstat(fd, &st);
	for (int i = 0; i < k->n; i++)             /* already open? */
		if (fstat(k->fd[i], &o) == 0 && o.st_rdev == st.st_rdev) { close(fd); return; }
	if (k->grab) ioctl(fd, EVIOCGRAB, 1);
	set_led(fd, k->caps);
	k->fd[k->n++] = fd;
}

int kbd_open(struct kbd *k, int grab)
{
	memset(k, 0, sizeof *k);
	k->grab = grab;
	k->watch = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (k->watch >= 0 && inotify_add_watch(k->watch, "/dev/input", IN_CREATE) < 0) {
		close(k->watch);
		k->watch = -1;
	}
	DIR *d = opendir("/dev/input");
	if (d) {
		struct dirent *e;
		while ((e = readdir(d))) try_add(k, e->d_name);
		closedir(d);
	}
	return k->n ? 0 : -1;
}

void kbd_close(struct kbd *k)
{
	for (int i = 0; i < k->n; i++) close(k->fd[i]);
	if (k->watch >= 0) close(k->watch);
	k->n = 0;
	k->watch = -1;
}

int kbd_pollfds(const struct kbd *k, struct pollfd *p, int max)
{
	int n = 0;
	for (int i = 0; i < k->n && n < max; i++) p[n++] = (struct pollfd){ .fd = k->fd[i], .events = POLLIN };
	if (k->watch >= 0 && n < max) p[n++] = (struct pollfd){ .fd = k->watch, .events = POLLIN };
	return n;
}

int kbd_shift_held(const struct kbd *k)
{
	return (k->held & MOD_SHIFT) != 0;
}

enum { D_LSHIFT, D_RSHIFT, D_LCTRL, D_RCTRL, D_ALT, D_ALTGR, D_LSUPER, D_RSUPER };

static int modifier_slot(int code)
{
	switch (code) {
	case KEY_LEFTSHIFT: return D_LSHIFT;
	case KEY_RIGHTSHIFT: return D_RSHIFT;
	case KEY_LEFTCTRL: return D_LCTRL;
	case KEY_RIGHTCTRL: return D_RCTRL;
	case KEY_LEFTALT: return D_ALT;
	case KEY_RIGHTALT: return D_ALTGR;
	case KEY_LEFTMETA: return D_LSUPER;
	case KEY_RIGHTMETA: return D_RSUPER;
	}
	return -1;
}

static void recompute(struct kbd *k)
{
	k->held = 0;
	if (k->down[D_LSHIFT] || k->down[D_RSHIFT]) k->held |= MOD_SHIFT;
	if (k->down[D_LCTRL] || k->down[D_RCTRL]) k->held |= MOD_CTRL;
	if (k->down[D_ALT]) k->held |= MOD_ALT;
	if (k->down[D_ALTGR]) k->held |= MOD_ALTGR;
	if (k->down[D_LSUPER] || k->down[D_RSUPER]) k->held |= MOD_SUPER;
}

static void handle(struct kbd *k, const struct input_event *e,
		   void (*fn)(void *, const struct kbd_event *), void *ctx)
{
	if (e->type != EV_KEY || e->code > KEY_MAX) return;
	int slot = modifier_slot(e->code);
	if (slot >= 0) {
		k->down[slot] = e->value != 0;
		recompute(k);
		return;
	}
	if (e->value == 0) return;                 /* release */
	if (e->code == KEY_CAPSLOCK) {
		if (e->value == 1) {
			k->caps = !k->caps;
			for (int i = 0; i < k->n; i++) set_led(k->fd[i], k->caps);
		}
		return;
	}
	struct kbd_event ev = { .key = e->code, .mods = k->held };
	const uint32_t *m = keyboard_row(e->code, us);
	int shift = (k->held & MOD_SHIFT) != 0;
	if (k->held & MOD_ALTGR) ev.cp = m[2];
	else if (m[0] >= 'a' && m[0] <= 'z') ev.cp = (shift ^ k->caps) ? m[0] - 32 : m[0];
	else ev.cp = shift && m[1] ? m[1] : m[0];
	fn(ctx, &ev);
}

void kbd_read(struct kbd *k, void (*fn)(void *, const struct kbd_event *), void *ctx)
{
	/* New devices first. */
	if (k->watch >= 0) {
		char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
		ssize_t len;
		while ((len = read(k->watch, buf, sizeof buf)) > 0) {
			for (char *p = buf; p < buf + len;) {
				struct inotify_event *ie = (struct inotify_event *)p;
				if (ie->len) try_add(k, ie->name);
				p += sizeof *ie + ie->len;
			}
		}
	}
	for (int i = 0; i < k->n; i++) {
		struct input_event ev[64];
		ssize_t r;
		while ((r = read(k->fd[i], ev, sizeof ev)) > 0)
			for (size_t j = 0; j < (size_t)r / sizeof ev[0]; j++) handle(k, &ev[j], fn, ctx);
		if (r < 0 && errno == ENODEV) {      /* unplugged */
			close(k->fd[i]);
			k->fd[i] = k->fd[--k->n];
			i--;
		}
	}
}
