/* What a key types on a UK keyboard. The table is a copy of the one in core/lib/kbd.c (vterm and vunlock), because the
   compositor hands apps raw Linux key codes ("no keymap") and libxkbcommon is not part of milestone 7. See vk.h. */
#include "vk.h"
#include <linux/input-event-codes.h>

/* [key] = { normal, shift, altgr }; letters are lower case here and made capitals by Shift or Caps Lock. */
static const uint32_t uk[KEY_MAX + 1][3] = {
	[KEY_1] = { '1', '!' }, [KEY_2] = { '2', '"' }, [KEY_3] = { '3', 0xa3 /* pound */ },
	[KEY_4] = { '4', '$', 0x20ac /* euro */ }, [KEY_5] = { '5', '%' }, [KEY_6] = { '6', '^' },
	[KEY_7] = { '7', '&' }, [KEY_8] = { '8', '*' }, [KEY_9] = { '9', '(' }, [KEY_0] = { '0', ')' },
	[KEY_MINUS] = { '-', '_' }, [KEY_EQUAL] = { '=', '+' },
	[KEY_Q] = { 'q' }, [KEY_W] = { 'w' }, [KEY_E] = { 'e' }, [KEY_R] = { 'r' }, [KEY_T] = { 't' },
	[KEY_Y] = { 'y' }, [KEY_U] = { 'u' }, [KEY_I] = { 'i' }, [KEY_O] = { 'o' }, [KEY_P] = { 'p' },
	[KEY_LEFTBRACE] = { '[', '{' }, [KEY_RIGHTBRACE] = { ']', '}' },
	[KEY_A] = { 'a' }, [KEY_S] = { 's' }, [KEY_D] = { 'd' }, [KEY_F] = { 'f' }, [KEY_G] = { 'g' },
	[KEY_H] = { 'h' }, [KEY_J] = { 'j' }, [KEY_K] = { 'k' }, [KEY_L] = { 'l' },
	[KEY_SEMICOLON] = { ';', ':' }, [KEY_APOSTROPHE] = { '\'', '@' },
	[KEY_GRAVE] = { '`', 0xac /* not sign */, 0xa6 /* broken bar */ },
	[KEY_BACKSLASH] = { '#', '~' },
	[KEY_102ND] = { '\\', '|' },
	[KEY_Z] = { 'z' }, [KEY_X] = { 'x' }, [KEY_C] = { 'c' }, [KEY_V] = { 'v' }, [KEY_B] = { 'b' },
	[KEY_N] = { 'n' }, [KEY_M] = { 'm' },
	[KEY_COMMA] = { ',', '<' }, [KEY_DOT] = { '.', '>' }, [KEY_SLASH] = { '/', '?' },
	[KEY_SPACE] = { ' ', ' ' },
	[KEY_KP0] = { '0', '0' }, [KEY_KP1] = { '1', '1' }, [KEY_KP2] = { '2', '2' }, [KEY_KP3] = { '3', '3' },
	[KEY_KP4] = { '4', '4' }, [KEY_KP5] = { '5', '5' }, [KEY_KP6] = { '6', '6' }, [KEY_KP7] = { '7', '7' },
	[KEY_KP8] = { '8', '8' }, [KEY_KP9] = { '9', '9' }, [KEY_KPDOT] = { '.', '.' },
	[KEY_KPSLASH] = { '/', '/' }, [KEY_KPASTERISK] = { '*', '*' }, [KEY_KPMINUS] = { '-', '-' },
	[KEY_KPPLUS] = { '+', '+' },
};

uint32_t vk_key_char(unsigned code, int shift, int caps, int altgr)
{
	if (code > KEY_MAX) return 0;
	const uint32_t *m = uk[code];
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
