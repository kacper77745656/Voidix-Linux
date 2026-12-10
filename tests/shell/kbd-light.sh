#!/bin/sh
# (2026-12-10) The keyboard light slider in the quick panel (maintainer: under the screen's brightness, 4 stops showing 0-3), in the
# headless compositor hh with the real vshell and the fake vpower of tests/settings/fakes.py (keyboard light at 2 of 3):
#   - the panel is 360x346 (one row taller), and opening it asks vpower "kbdlight get";
#   - the slider is drawn two thirds full (level 2 of 3);
#   - clicks on the track send the nearest level: 10% -> 0, 98% -> 3, 40% -> 1; the wheel raises it by one level (2);
#   - the volume and brightness sliders still work in their rows (volume moved down one row);
#   - with no keyboard light (FAKES_KBD_MAX=0) the row is grey, has no fill and a click sends nothing.
# Usage: B=~/vwork/plain sh tests/shell/kbd-light.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/claude-0/kbdl.XXXXXX)

# logical screen 1440x900 (scale 2); the panel: x 1068..1428, y 490..836; rows: brightness 699, keyboard light 739,
# volume 779 (each 40 high, the track in the middle); the track runs x 1115..1371. hh's pictures hold logical pixels
# (at the top left of a full-size picture).
run() {   # run NAME KBD_MAX SCRIPT
	mkdir -p $T/$1/sock $T/$1/socks $T/$1/state $T/$1/sys
	printf '%s\n' "$3" > $T/$1/script
	FAKES_KBD_MAX=$2 python3 -I "$HERE/../settings/fakes.py" $T/$1/socks > $T/$1/fakes.log 2>&1 &
	FP=$!
	sleep 0.5
	HH_GPU_TEX=1 HH_SCALE=2 $HH $T/$1/sock /usr/share/fonts/inter $T/$1/script 2880 1800 > $T/$1/hh.log 2>&1 &
	HP=$!
	for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -S $T/$1/sock/wayland-0 ] && break; sleep 0.1; done
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/$1/sock WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
		--apps /usr/share/apps --state $T/$1/state --run $T/$1/vsrun --sys $T/$1/sys --power $T/$1/socks/power \
		--launch $T/$1/socks/launch > $T/$1/vshell.log 2>&1 &
	SP=$!
	sleep 3.5
	$VS --run $T/$1/vsrun --ctl quick > $T/$1/ctl.txt 2>&1
	sleep 0.5
	$VS --run $T/$1/vsrun --ctl dump > $T/$1/dump.txt 2>&1
	wait $HP
	kill $SP $FP 2>/dev/null; wait 2>/dev/null
}

run on 3 "6000 shot $T/on/open.ppm
6300 click 1141 759
6800 click 1366 759
7300 click 1217 759
7800 move 1217 759
7900 wheel -10
8500 shot $T/on/after.ppm
8800 click 1179 799
9300 click 1307 719
10000 quit"

run none 0 "6000 shot $T/none/open.ppm
6300 click 1300 759
7000 quit"

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
sent() { grep '^power< ' $T/$1/socks/log.txt | sed 's/^power< //' | grep -v '^kbdlight get$' | tr '\n' ',' ; }
# px FILE X Y: the colour at logical X Y as rrggbb
px() { python3 -I -c '
import sys
d = open(sys.argv[1], "rb").read()
parts, i = [], 0
while len(parts) < 4:
    while d[i:i+1].isspace(): i += 1
    j = i
    while not d[j:j+1].isspace(): j += 1
    parts.append(d[i:j]); i = j
i += 1
w, h = int(parts[1]), int(parts[2])
x, y = int(sys.argv[2]), int(sys.argv[3])
o = i + (y * w + x) * 3
print("%02x%02x%02x" % tuple(d[o:o+3]))' "$@"; }
near() { python3 -I -c '
import sys
a, b = bytes.fromhex(sys.argv[1]), bytes.fromhex(sys.argv[2])
sys.exit(0 if max(abs(p - q) for p, q in zip(a, b)) <= 12 else 1)' "$1" "$2"; }
ACC=4a7ac4; BOR=323642

grep -q "quickrect 1068 490 360 346" $T/on/dump.txt && ok "the panel is 360x346 at 1068,490" || bad "panel: $(grep quickrect $T/on/dump.txt)"
grep -q '^power< kbdlight get$' $T/on/socks/log.txt && ok "opening the panel asks \"kbdlight get\"" || bad "no kbdlight get: $(cat $T/on/socks/log.txt)"
c1=$(px $T/on/open.ppm 1243 759); c2=$(px $T/on/open.ppm 1340 759)
near $c1 $ACC && near $c2 $BOR && ok "level 2 of 3: the track is filled to two thirds ($c1, $c2)" || bad "track colours $c1 $c2"
c3=$(px $T/on/open.ppm 1160 719); near $c3 $ACC && ok "the brightness slider is still in its row above ($c3)" || bad "brightness row $c3"
s=$(sent on)
[ "$s" = "kbdlight 0,kbdlight 3,kbdlight 1,kbdlight 2,volume 25,brightness 12," ] \
	&& ok "clicks send the nearest level (0, 3, 1), the wheel one up (2), then volume 25 and brightness 12" || bad "sent: $s"
c4=$(px $T/on/after.ppm 1243 759); near $c4 $ACC && ok "after the wheel the slider shows level 2 again ($c4)" || bad "after: $c4"
c5=$(px $T/none/open.ppm 1243 759)
near $c5 $BOR && ok "no keyboard light: the row has no fill ($c5)" || bad "no light: $c5"
s=$(sent none)
[ -z "$s" ] && ok "no keyboard light: a click on the row sends nothing" || bad "no light sent: $s"
echo "kbd-light: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
