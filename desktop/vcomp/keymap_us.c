/* The US keyboard map for apps: the UK one (keymap_gb.c) with the seven keys and the name that differ. A map of its own would
   be another 60 kB of the same text. tests/vcomp-headless/keymap.py compares it with xkbcommon's own US map. */
#include "keymap.h"
#include <string.h>

unsigned long vcomp_keymap_us(char *out)
{
	static const struct { const char *at, *line; } us[] = {
		{ "\tname[Group1]=", "\tname[Group1]=\"English (US)\";" },
		{ "\tkey <AE02>", "\tkey <AE02>               {\t[               2,              at ] };" },
		{ "\tkey <AE03>", "\tkey <AE03>               {\t[               3,      numbersign ] };" },
		{ "\tkey <AE04>", "\tkey <AE04>               {\t[               4,          dollar ] };" },
		{ "\tkey <AC11>", "\tkey <AC11>               {\t[      apostrophe,        quotedbl ] };" },
		{ "\tkey <TLDE>", "\tkey <TLDE>               {\t[           grave,      asciitilde ] };" },
		{ "\tkey <BKSL>", "\tkey <BKSL>               {\t[       backslash,             bar ] };" },
		{ "\tkey <LSGT>", "\tkey <LSGT>               {\t[            less,         greater ] };" },
	};
	const char *p = strstr(vcomp_keymap, "xkb_symbols");       /* the lines before it name the same keys */
	char *o = out;
	memcpy(o, vcomp_keymap, (size_t)(p - vcomp_keymap));
	o += p - vcomp_keymap;
	while (*p) {
		const char *end = strchr(p, '\n'), *line = p;
		size_t n = end ? (size_t)(end - p) : strlen(p);
		p += n + (end != NULL);
		for (size_t i = 0; i < sizeof us / sizeof *us; i++)
			if (!strncmp(line, us[i].at, strlen(us[i].at))) { line = us[i].line; n = strlen(line); break; }
		memcpy(o, line, n);
		o += n;
		*o++ = '\n';
	}
	*o++ = 0;
	return (unsigned long)(o - out);
}
