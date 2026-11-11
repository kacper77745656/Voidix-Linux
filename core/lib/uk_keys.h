/* What the keys of a UK (gb) keyboard type. One table for everything of ours that turns Linux key codes into characters:
   the unlock screen, the terminal and the lock screen (kbd.c) and the desktop's own programs (desktop/vkit/vk_key.c), which
   get raw key codes from the compositor. (Until the review of 2026-11 the desktop had a copy of its own.) */
#ifndef VOIDIX_UK_KEYS_H
#define VOIDIX_UK_KEYS_H
#include <stdint.h>
#include <linux/input-event-codes.h>

/* UK layout: [key] = { normal, shift, altgr }. Letters are lower case here;
   Shift and Caps Lock make them upper case. */
static const uint32_t uk_keys[KEY_MAX + 1][3] = {
	[KEY_1] = { '1', '!' }, [KEY_2] = { '2', '"' }, [KEY_3] = { '3', 0xa3 /* £ */ },
	[KEY_4] = { '4', '$', 0x20ac /* € */ }, [KEY_5] = { '5', '%' }, [KEY_6] = { '6', '^' },
	[KEY_7] = { '7', '&' }, [KEY_8] = { '8', '*' }, [KEY_9] = { '9', '(' }, [KEY_0] = { '0', ')' },
	[KEY_MINUS] = { '-', '_' }, [KEY_EQUAL] = { '=', '+' },
	[KEY_Q] = { 'q' }, [KEY_W] = { 'w' }, [KEY_E] = { 'e' }, [KEY_R] = { 'r' }, [KEY_T] = { 't' },
	[KEY_Y] = { 'y' }, [KEY_U] = { 'u' }, [KEY_I] = { 'i' }, [KEY_O] = { 'o' }, [KEY_P] = { 'p' },
	[KEY_LEFTBRACE] = { '[', '{' }, [KEY_RIGHTBRACE] = { ']', '}' },
	[KEY_A] = { 'a' }, [KEY_S] = { 's' }, [KEY_D] = { 'd' }, [KEY_F] = { 'f' }, [KEY_G] = { 'g' },
	[KEY_H] = { 'h' }, [KEY_J] = { 'j' }, [KEY_K] = { 'k' }, [KEY_L] = { 'l' },
	[KEY_SEMICOLON] = { ';', ':' }, [KEY_APOSTROPHE] = { '\'', '@' },
	[KEY_GRAVE] = { '`', 0xac /* ¬ */, 0xa6 /* ¦ */ },
	[KEY_BACKSLASH] = { '#', '~' },          /* the key left of Enter on UK keyboards */
	[KEY_102ND] = { '\\', '|' },             /* the key left of Z */
	[KEY_Z] = { 'z' }, [KEY_X] = { 'x' }, [KEY_C] = { 'c' }, [KEY_V] = { 'v' }, [KEY_B] = { 'b' },
	[KEY_N] = { 'n' }, [KEY_M] = { 'm' },
	[KEY_COMMA] = { ',', '<' }, [KEY_DOT] = { '.', '>' }, [KEY_SLASH] = { '/', '?' },
	[KEY_SPACE] = { ' ', ' ' },
	/* Number pad (always as numbers). */
	[KEY_KP0] = { '0', '0' }, [KEY_KP1] = { '1', '1' }, [KEY_KP2] = { '2', '2' }, [KEY_KP3] = { '3', '3' },
	[KEY_KP4] = { '4', '4' }, [KEY_KP5] = { '5', '5' }, [KEY_KP6] = { '6', '6' }, [KEY_KP7] = { '7', '7' },
	[KEY_KP8] = { '8', '8' }, [KEY_KP9] = { '9', '9' }, [KEY_KPDOT] = { '.', '.' },
	[KEY_KPSLASH] = { '/', '/' }, [KEY_KPASTERISK] = { '*', '*' }, [KEY_KPMINUS] = { '-', '-' },
	[KEY_KPPLUS] = { '+', '+' },
};

#endif
