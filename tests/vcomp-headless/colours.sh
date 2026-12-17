#!/bin/sh
# (2026-12-15) The look redesign, step 6: the shell's colours come from the look file (pill, pilltext, accent, menus; vshell
# bar.c shell_colours). hh 1440 x 900 scale 1 with vshell; the Windows key opens the start menu, then a picture:
#   - default look: many pixels of the old pill colour 0c0d10 at the bottom, and of the old menu colour 131519;
#   - pill 2a1418, menus 141d30: those colours instead, and none of the old ones;
#   - then the look file is changed while the shell runs (pill 0f2422): the pill is drawn again in the new colour.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/colours.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}
T=$(mktemp -d /tmp/claude-0/colours.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
# count FILE RRGGBB Y0 Y1: pixels of that colour in rows y0..y1
count() {
python3 -I - "$@" <<'P'
import sys
f, col, y0, y1 = sys.argv[1], bytes.fromhex(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4])
d = open(f, 'rb').read(); p = d.split(b'\n', 3); w, h = map(int, p[1].split()); px = p[3]
print(sum(1 for y in range(y0, min(y1, h)) for x in range(w) if px[(y * w + x) * 3:(y * w + x) * 3 + 3] == col))
P
}
run() {
D=$T/$1; mkdir -p $D/sock $D/look $D/state $D/sys $D/apps $D/run
printf "$2" > $D/look/look
cat > $D/script <<S
2500 key 125
3300 shot $D/a.ppm
3400 key 125
S
if [ -n "$3" ]; then echo "4400 shot $D/b.ppm" >> $D/script; fi
echo "4600 quit" >> $D/script
HH_NO_GRAB=1 HH_LOOK=$D/look $HH $D/sock /usr/share/fonts/inter $D/script 1440 900 > $D/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $D/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
	--apps $D/apps --state $D/state --run $D/run --sys $D/sys --look $D/look > $D/vshell.log 2>&1 &
SP=$!
if [ -n "$3" ]; then sleep 3.6; printf "$3" > $D/look/new; mv $D/look/new $D/look/look; fi
wait $HP; kill $SP 2> /dev/null; wait 2> /dev/null
}
run def ''
n=$(count $T/def/a.ppm 0c0d10 820 900); [ $n -gt 1000 ] && ok "default: the pill in 0c0d10 ($n px)" || bad "default: pill 0c0d10 $n px"
n=$(count $T/def/a.ppm 131519 400 820); [ $n -gt 20000 ] && ok "default: the start menu in 131519 ($n px)" || bad "default: menu 131519 $n px"
run own 'pill 2a1418\naccent d6338f\nmenus 141d30\n' 'pill 0f2422\naccent d6338f\nmenus 141d30\n'
n=$(count $T/own/a.ppm 2a1418 820 900); o=$(count $T/own/a.ppm 0c0d10 820 900)
[ $n -gt 1000 ] && [ $o = 0 ] && ok "own: the pill in 2a1418 ($n px, none of 0c0d10)" || bad "own: pill 2a1418 $n px, 0c0d10 $o px"
n=$(count $T/own/a.ppm 141d30 400 820); o=$(count $T/own/a.ppm 131519 400 820)
[ $n -gt 20000 ] && [ $o = 0 ] && ok "own: the start menu in 141d30 ($n px, none of 131519)" || bad "own: menu 141d30 $n px, 131519 $o px"
n=$(count $T/own/b.ppm 0f2422 820 900); [ $n -gt 1000 ] && ok "look changed while running: the pill drawn again in 0f2422 ($n px)" || bad "changed: pill 0f2422 $n px"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
