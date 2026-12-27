/* The lock screen: shown when the lid is closed (vpower asks for it) and
   kept until the disk password is typed again. Looks like the start-up
   password screen. The password is checked against the encryption header
   of the system disk (the same check as at start-up), so there is no
   second password. */
#ifndef VOIDIX_LOCK_H
#define VOIDIX_LOCK_H
#include "kbd.h"
#include <stddef.h>
#include "screen.h"

struct lockscreen {
	int active;
	char pw[512];
	size_t pwlen;
	int busy;                  /* checking the password */
	int submit;                /* Enter pressed */
	const char *msg;
	long long shake_start;     /* 0 = not shaking */
	char disk[300];            /* the encrypted partition, found when first needed */
	int crypto_ready;
	int typed;                 /* a key was typed since lock_prepare looked */
	long long memory_until;    /* the check's memory is fetched, and given back then (0: it is not) */
};

void lock_show(struct lockscreen *l);
void lock_clear(struct lockscreen *l);
/* Typing on the lock screen. */
void lock_key(struct lockscreen *l, const struct kbd_event *e);
/* Draw the lock screen (does not flush). full: everything; otherwise only
   the band with the dots. xoff: sideways shake offset. */
void lock_draw(struct lockscreen *l, struct screen *s, const struct kbd *kb, int xoff, int full);
/* Between two looks at the keyboard: fetches the memory for the check when the first key is typed, and gives it back when nothing
   more is typed for 10 s. */
void lock_prepare(struct lockscreen *l, long long now);
/* Check the typed password. Returns 1 if right (the screen is unlocked and
   the password wiped), 0 if wrong or not checkable (msg says why if so). */
int lock_check(struct lockscreen *l);

#endif
