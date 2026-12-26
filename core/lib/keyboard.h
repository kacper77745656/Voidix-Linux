/* The keyboard layout, UK or US: which one it is, and what a key types on it. The installer writes "us" or "gb" to
   /etc/voidix/keyboard; without that file it is UK. At the password screen the disk is still closed, so there the kernel
   option voidix.keys=us says it (vunlock). VOIDIX_KEYBOARD: another file, for tests. */
#ifndef VOIDIX_KEYBOARD_H
#define VOIDIX_KEYBOARD_H
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#include "uk_keys.h"

#define KEYBOARD_FILE "/etc/voidix/keyboard"

static inline const char *keyboard_file(void)
{
	const char *e = getenv("VOIDIX_KEYBOARD");
	return e && *e ? e : KEYBOARD_FILE;
}

static inline int keyboard_us(void)
{
	char b[2] = "";
	int fd = open(keyboard_file(), O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, b, 2);
	close(fd);
	return n == 2 && b[0] == 'u' && b[1] == 's';
}

/* { normal, shift, altgr } of a key, as in uk_keys.h: a US keyboard differs in these seven. code: at most KEY_MAX. */
static inline const uint32_t *keyboard_row(unsigned code, int us)
{
	static const uint32_t two[3] = { '2', '@' }, three[3] = { '3', '#' }, four[3] = { '4', '$' }, quote[3] = { '\'', '"' },
		grave[3] = { '`', '~' }, back[3] = { '\\', '|' }, iso[3] = { '<', '>' };
	if (us) switch (code) {
	case KEY_2: return two;
	case KEY_3: return three;
	case KEY_4: return four;
	case KEY_APOSTROPHE: return quote;
	case KEY_GRAVE: return grave;
	case KEY_BACKSLASH: return back;
	case KEY_102ND: return iso;                      /* (US keyboards do not have it) */
	}
	return uk_keys[code];
}
#endif
