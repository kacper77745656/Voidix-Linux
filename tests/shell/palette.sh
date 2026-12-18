#!/bin/sh
# Run from the repository root. Use a private look file, independent of live settings.
set -eu
dir=$(mktemp -d)
trap 'rm -f "$dir/look" "$dir/test"; rmdir "$dir"' EXIT
cc -Idesktop/vcomp desktop/vcomp/look.c -x c -o "$dir/test" - <<'C'
#include <assert.h>
#include <stdio.h>
#include "look.h"

static struct look read_settings(const char *settings)
{
	FILE *f = fopen("look", "w");
	assert(f && fputs(settings, f) >= 0 && fclose(f) == 0);
	struct look l;
	assert(look_read(".", &l) == 0);
	return l;
}

int main(void)
{
	struct look l = read_settings("palette 2\npill 0c0d10\nmenus 131519\nopacity 100\n");
	assert(l.pill == LOOK_PILL_DEFAULT && l.menus == LOOK_MENUS_DEFAULT && l.opacity == 92);
	l = read_settings("palette 3\npill 1d1d1f\nmenus 1d1d1f\nopacity 100\n");
	assert(l.pill == LOOK_PILL_DEFAULT && l.menus == LOOK_MENUS_DEFAULT && l.opacity == 100);
	l = read_settings("palette 3\npill 123456\nmenus 1d1d1f\nopacity 73\n");
	assert(l.pill == 0x123456 && l.menus == LOOK_MENUS_DEFAULT && l.opacity == 73);
	l.pill = l.menus = 0x1d1d1f;
	assert(look_write(".", &l) == 0 && look_read(".", &l) == 0);
	assert(l.pill == 0x1d1d1f && l.menus == 0x1d1d1f && l.opacity == 73);
	puts("Palette migration and custom colours OK");
}
C
(cd "$dir" && ./test)
