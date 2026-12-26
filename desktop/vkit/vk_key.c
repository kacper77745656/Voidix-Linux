/* What a key types on a UK or US keyboard: the compositor hands our own programs raw Linux key codes ("no keymap"; libxkbcommon
   is not used), and the table is core/lib's (keyboard.h: the same one vterm and vunlock use). See vk.h. */
#include "vk.h"
#include "keyboard.h"
#include <time.h>

/* Looked up again at most once a second: on the installer stick the layout is chosen while programs run. */
static int layout_us(void)
{
	static int us;
	static time_t at = -1;
	time_t now = time(NULL);
	if (now != at) { us = keyboard_us(); at = now; }
	return us;
}

uint32_t vk_key_char(unsigned code, int shift, int caps, int altgr)
{
	if (code > KEY_MAX) return 0;
	const uint32_t *m = keyboard_row(code, layout_us());
	if (altgr && m[2]) return m[2];
	if (m[0] >= 'a' && m[0] <= 'z') return (shift ^ !!caps) ? m[0] - 32 : m[0];
	if (shift && m[1]) return m[1];
	return m[0];
}

int vk_utf8(uint32_t cp, char *out, size_t room)
{
	if (cp < 0x80 && room >= 1) { out[0] = (char)cp; return 1; }
	if (cp < 0x800 && room >= 2) { out[0] = (char)(0xc0 | cp >> 6); out[1] = (char)(0x80 | (cp & 63)); return 2; }
	if (cp < 0x10000 && room >= 3) { out[0] = (char)(0xe0 | cp >> 12); out[1] = (char)(0x80 | ((cp >> 6) & 63)); out[2] = (char)(0x80 | (cp & 63)); return 3; }
	if (cp < 0x110000 && room >= 4) {
		out[0] = (char)(0xf0 | cp >> 18); out[1] = (char)(0x80 | ((cp >> 12) & 63)); out[2] = (char)(0x80 | ((cp >> 6) & 63)); out[3] = (char)(0x80 | (cp & 63));
		return 4;
	}
	return 0;
}
