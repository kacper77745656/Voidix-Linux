#!/bin/sh
# (2026-12-27) Is what a faster version makes still the same? Builds this tree's code and that of an earlier commit side by side and
# gives both the same random input: every pixel, every letter's place and every cell of the terminal must be equal.
#   draw   vkit's shapes, icons, pictures and text       shape   where vcomp/ttf.c puts letters       grid   core/vterm/term.c
# Usage: sh tests/same/run.sh COMMIT [draw|shape|grid...]     (about 20 s; a commit before 2026-12-26 is the code from before vk_page)
# This tree's code is built with traps for undefined behaviour. TRAP= leaves them out.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd); H=$R/tests/same
REF=${1:?usage: run.sh COMMIT [draw|shape|grid...]}; shift
[ $# = 0 ] && set -- draw shape grid
TRAP=${TRAP--fsanitize=undefined -fsanitize-trap=undefined}
T=$(mktemp -d /tmp/claude-0/same.XXXXXX); trap 'rm -rf "$T"' EXIT
mkdir "$T/old"
git -C "$R" archive "$REF" desktop/vkit desktop/vcomp core/lib core/vterm | tar -x -C "$T/old"
LIB="-w -std=gnu11 -O2 -shared -fPIC"
kit() { ( cd "$1/desktop"; cc $LIB $3 -I../core/lib -Ivkit -Ivcomp -I. -o "$T/$2.so" $(ls vkit/vk_*.c) vcomp/text.c vcomp/ttf.c vcomp/draw.c ../core/lib/font_spleen16x32.c -lm ); }
# Runs "$@ SEED" for four seeds at a time; the last line of each says what was compared.
seeds() { p=; for s in 1 2 3 4; do "$@" $s > "$T/out$s" 2>&1 & p="$p $!"; done; r=0; for q in $p; do wait $q || r=1; done; tail -qn 1 "$T"/out?; return $r; }
bad=0
for what in "$@"; do
	case $what in
	draw)
		kit "$T/old" old "" & kit "$R" new "$TRAP" & wait
		cc -w -O2 -DVKN="$(grep -c '\[VK_ICON_' "$T/old/desktop/vkit/vk_icon.c")" -o "$T/draw" "$H/draw.c" -ldl
		one() { "$T/draw" "$T/old.so" "$T/new.so" "$1" 12000; } ;;
	shape)
		cc $LIB -o "$T/s-old.so" "$T/old/desktop/vcomp/ttf.c" -lm; cc $LIB $TRAP -o "$T/s-new.so" "$R/desktop/vcomp/ttf.c" -lm
		cc -w -O2 -I"$R/desktop/vcomp" -o "$T/shape" "$H/shape.c" -ldl
		one() { cd "$R/desktop"; "$T/shape" "$T/s-old.so" "$T/s-new.so" "$1" 60000; } ;;
	grid)
		cc -O2 -w -DSIDE=o -I"$T/old/core/vterm" -c "$H/grid-side.c" -o "$T/o.o"; cc -O1 $TRAP -DGUARD -w -DSIDE=n -I"$R/core/vterm" -c "$H/grid-side.c" -o "$T/n.o"
		for x in o n; do objcopy --wildcard --localize-symbol='term_*' "$T/$x.o"; done
		cc -O2 -w "$H/grid.c" "$T/o.o" "$T/n.o" -o "$T/grid"
		one() { "$T/grid" 60 "$1"; } ;;
	*) echo "what is $what?"; exit 2 ;;
	esac
	if seeds one; then echo "ok   $what"; else echo "FAIL $what"; bad=1; fi
done
exit $bad
