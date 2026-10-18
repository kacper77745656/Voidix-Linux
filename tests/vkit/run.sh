#!/bin/sh
# vkit test (milestone 7, step 6): builds vktest in the Voidix dev root, runs it on generated PNG files, and judges the output.
# Usage: tests/vkit/run.sh OUTDIR       (writes OUTDIR/sheet.png, OUTDIR/results.txt)
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
OUT=$1
FONTS=${FONTS:-$WORK/inter-root/usr/share/fonts/inter}
FLAGS='-O2 -march=lunarlake -pipe -fstack-protector-strong -D_FORTIFY_SOURCE=3 -fcf-protection=full'
B=$REPO/tests/vkit/build
mkdir -p "$OUT" "$B/fonts"
cp "$FONTS"/Inter-Regular.ttf "$FONTS"/Inter-SemiBold.ttf "$B/fonts/"
python3 -I "$REPO/tests/vkit/make-pngs.py" "$B/png"
"$WORK/bin/dr" "cd /src/desktop && gcc $FLAGS -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-result -std=gnu11 -Ivkit -Ivcomp -I/usr/include/freetype2 -I/usr/include/harfbuzz -o /src/tests/vkit/build/vktest /src/tests/vkit/vktest.c vkit/vk_gfx.c vkit/vk_icon.c vkit/vk_png.c vkit/vk_text.c vkit/vk_key.c vcomp/text.c vcomp/draw.c /src/core/lib/font_spleen16x32.c -I/src/core/lib -lharfbuzz -lfreetype -lz -lm -Wl,-z,relro,-z,now"
"$WORK/bin/dr" "/src/tests/vkit/build/vktest /src/tests/vkit/build/fonts /src/tests/vkit/build/png /src/tests/vkit/build" > "$OUT/vktest.txt" || true
cp "$B/sheet.ppm" "$OUT/" 2>/dev/null || true
python3 -I "$REPO/tests/vkit/check.py" "$OUT/vktest.txt" "$B/png/expected.txt" "$OUT/sheet.ppm" "$OUT/sheet.png" | tee "$OUT/results.txt"
grep -q '^RESULT SUMMARY pass=[0-9]* fail=0' "$OUT/results.txt"
