#!/bin/sh
# Text fields without a window (field-test.c), natively on Voidix. VUI: another vui.c to compare with.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd) T=$(mktemp -d "${TMPDIR:-/tmp}/field.XXXXXX")
trap 'rm -rf "$T"' EXIT
cd "$R/desktop"
gcc -O2 -Wall -Wextra -std=gnu11 -Wno-unused-result -Wno-missing-field-initializers -Ivapps -Ivkit -Ivcomp -I../core/lib -o "$T/test" ../tests/apps/field-test.c \
	"${VUI:-vapps/vui.c}" vkit/*.c vcomp/text.c vcomp/ttf.c vcomp/draw.c vcomp/look.c ../core/lib/font_spleen16x32.c -lm
"$T/test" "${FONTS:-/usr/share/fonts/inter}"
