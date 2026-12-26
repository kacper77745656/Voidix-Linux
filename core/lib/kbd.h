/* Keyboard input straight from the kernel (evdev), with the UK or US layout.
   Shared by vunlock and vterm. */
#ifndef VOIDIX_KBD_H
#define VOIDIX_KBD_H
#include <stdint.h>
#include <poll.h>

#define KBD_MAX 16

enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_ALTGR = 8, MOD_SUPER = 16 };

struct kbd {
	int fd[KBD_MAX];
	int n;
	int watch;           /* inotify on /dev/input (keyboards plugged in later) */
	int grab;            /* take keyboards exclusively */
	int caps;            /* Caps Lock on */
	unsigned held;       /* MOD_* bits from the individual keys below */
	unsigned char down[8]; /* left/right shift, ctrl, alt, altgr(right alt), super */
};

struct kbd_event {
	uint32_t cp;         /* character typed (0 if none) */
	int key;             /* Linux KEY_* code */
	unsigned mods;       /* MOD_* held at the time */
};

/* US (1) or UK (0, as it is without this call): keyboard_us() in keyboard.h, or the kernel option at the password screen. */
void kbd_layout(int is_us);
/* Open all keyboards (and watch for new ones). grab: exclusive access. */
int kbd_open(struct kbd *k, int grab);
void kbd_close(struct kbd *k);
/* Fill pollfds for every keyboard plus the watcher; returns the count. */
int kbd_pollfds(const struct kbd *k, struct pollfd *p, int max);
/* Read pending input after poll. Calls fn for each key press or repeat. */
void kbd_read(struct kbd *k, void (*fn)(void *ctx, const struct kbd_event *ev), void *ctx);
/* 1 while either Shift key is held. */
int kbd_shift_held(const struct kbd *k);

#endif
