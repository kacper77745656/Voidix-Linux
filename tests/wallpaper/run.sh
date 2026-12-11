#!/bin/sh
# (2026-11-22) The look file, the prepared wallpaper and the built-in wallpapers, as the compositor reads and draws them
# (desktop/vcomp/look.c and draw.c; vcomp itself needs a real screen and GPU). Builds the two test programs with the
# memory checker, runs look-tests, and renders the wallpapers (render.c) to OUT for looking at.
# Usage: sh tests/wallpaper/run.sh [OUT]   (after /home/claude/build/bd.sh, for the Spleen font object)
R=$(cd "$(dirname "$0")/../.." && pwd)
SP=${SPLEEN:-/home/claude/build/work-asan/desktop/vcomp/spleen.o}
OUT=${1:-$(mktemp -d /tmp/claude-0/wallpaper.XXXXXX)}
B=$(mktemp -d /tmp/claude-0/wpbin.XXXXXX)
CF="-O1 -g -fsanitize=address,undefined -I$R/desktop/vcomp -I$R/core/lib"
cc $CF -o $B/look-tests $R/tests/wallpaper/look-tests.c $R/desktop/vcomp/look.c $R/desktop/vcomp/draw.c $SP -lm || exit 1
cc $CF -o $B/render $R/tests/wallpaper/render.c $R/desktop/vcomp/draw.c $SP -lm || exit 1
cc $CF -o $B/palette $R/tests/wallpaper/palette.c $R/desktop/vcomp/wp_palette.c $R/desktop/vcomp/draw.c $SP -lm || exit 1
D=$(mktemp -d /tmp/claude-0/lookt.XXXXXX)
ASAN_OPTIONS=detect_leaks=0 $B/look-tests $D; rc=$?
ASAN_OPTIONS=detect_leaks=0 $B/palette || exit 1
ASAN_OPTIONS=detect_leaks=0 $B/render $OUT > /dev/null && echo "wallpapers drawn into $OUT (wp0..wp2-small.ppm, each at the size the compositor makes it: draw_wallpaper_div)"
exit $rc
