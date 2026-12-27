#!/bin/sh
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
SP=${SPLEEN:-$B/desktop/vcomp/spleen.o}
OUT=${1:-$(mktemp -d /tmp/claude-0/wallpaper.XXXXXX)}
B=$(mktemp -d /tmp/claude-0/wpbin.XXXXXX)
CF="${CFLAGS:--O1 -g} ${SANITIZE:-} -I$R/desktop/vcomp -I$R/core/lib"
cc $CF -I$R/desktop/vkit -o "$B/pack" "$R/desktop/wallpapers/pack.c" "$R/desktop/vcomp/look.c" \
    "$R/desktop/vkit/vk_png.c" "$R/desktop/vkit/vk_z.c" "$R/desktop/vkit/vk_gfx.c" "$R/desktop/vkit/vk_page.c" "$R/desktop/vkit/vk_scale.c" -lm
OUT=$(cd "$OUT" && pwd)
(cd "$R/desktop" && "$B/pack" "$OUT")
cc $CF -o $B/look-tests $R/tests/wallpaper/look-tests.c $R/desktop/vcomp/look.c $R/desktop/vcomp/draw.c $SP -lm || exit 1
cc $CF -o $B/render $R/tests/wallpaper/render.c $R/desktop/vcomp/wp_palette.c $R/desktop/vcomp/look.c $R/desktop/vcomp/draw.c $SP -lm || exit 1
cc $CF -o $B/palette $R/tests/wallpaper/palette.c $R/desktop/vcomp/wp_palette.c $R/desktop/vcomp/draw.c $SP -lm || exit 1
D=$(mktemp -d /tmp/claude-0/lookt.XXXXXX)
ASAN_OPTIONS=detect_leaks=0 $B/look-tests $D; rc=$?
ASAN_OPTIONS=detect_leaks=0 $B/palette || exit 1
ASAN_OPTIONS=detect_leaks=0 "$B/render" "$OUT"
echo "wallpapers checked in $OUT"
exit $rc
