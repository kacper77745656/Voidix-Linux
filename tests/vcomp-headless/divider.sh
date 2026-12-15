#!/bin/sh
# (2026-11-27) The seam between two snapped windows can be dragged (desktop/vcomp/wm.c: Z_DIVIDER, WM_DIVIDER, divider_move).
# maintainer: "when 2 apps are windowed and snapped into 1 full screen with 2 windows, you should be able to drag the centre to
# make one bigger and one smaller just like windows". hh at 1440 x 900, scale 1 (the whole screen is the work area):
#   - "left" snapped left (Windows+Left), "right" snapped right (Windows+Right): halves, the seam at x = 720;
#   - press on the seam (x = 721), drag to 900, let go: the seam moves 179 px to 899: left 899 wide, right 541, right window at x = 899
#     (no borders since the look redesign, 2026-12-15);
#   - drag far left / far right: stopped at the smallest size (200: seam at 200 / 1240);
#   - double click on the seam: back to the halves;
#   - a press 30 px from the seam does not move it (it goes to the window).
# Usage: sh tests/vcomp-headless/divider.sh   (after bd.sh plain and bhh.sh plain; B = the build folder)
R=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/divider.XXXXXX); mkdir -p $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/script <<'S'
1500 chord 125 105
3500 chord 125 106
4200 info
5000 down 721 400
5100 move 800 400
5200 move 900 400
5700 info
5800 up
6300 info
6400 down 901 400
6500 move 600 400
6600 move 100 400
7100 info
7200 up
7300 down 203 400
7400 move 1000 400
7500 move 1400 400
8000 info
8100 up
8600 click 1239 400
8700 click 1239 400
9300 info
9400 down 750 400
9500 move 1000 400
9600 up
10200 info
11000 quit
S
XDG_RUNTIME_DIR=$T/sock $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
run() { env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $TW win test $2 $3 $4 --secs 12 --app-id $5 --title $5 > $T/$5.log 2>&1 & }
run x 500 400 2a5a8a left
sleep 2.2
run x 500 400 8a5a2a right
wait $HP
# info blocks, in order: after the snaps (4200), mid drag (5700), after the drag (6300), ...
awk '/hh: [0-9]+ windows/ { n++ } { print n+1 ": " $0 }' $T/hh.log | grep -E "window '|surface" > $T/info.txt
# x of a window's content and the shown width of its surface in info block N
wx() { awk -F': ' -v n=$1 -v t="$2" '$1==n && index($0, "window \x27" t "\x27") { sub(/.* at /, "", $0); sub(/,.*/, "", $0); print $0; exit }' $T/info.txt; }
sw() { awk -F': ' -v n=$1 -v t="$2" '$1==n && index($0, "window \x27" t "\x27") { f=1; next } $1==n && f && /surface/ { sub(/.*shown as /, "", $0); sub(/x.*/, "", $0); print $0; exit } $1==n && /window \x27/ { f=0 }' $T/info.txt; }
check() { # BLOCK WHAT LEFT-X LEFT-W RIGHT-X RIGHT-W
	lx=$(wx $1 left); lw=$(sw $1 left); rx=$(wx $1 right); rw=$(sw $1 right)
	if [ "$lx" = "$3" ] && [ "$lw" = "$4" ] && [ "$rx" = "$5" ] && [ "$rw" = "$6" ]; then ok "$2 (left $lx/$lw, right $rx/$rw)"
	else bad "$2: left $lx/$lw right $rx/$rw, wanted $3/$4 $5/$6"; fi
}
check 1 "halves after the two snaps" 0 720 720 720
check 2 "dragged 179 px (721 to 900)" 0 899 899 541
check 3 "stays after let go" 0 899 899 541
check 4 "far left: stopped at the smallest" 0 200 200 1240
check 5 "far right: stopped at the smallest" 0 1240 1240 200
check 6 "after the drag back and a double click" 0 720 720 720
check 7 "a press 30 px from the seam does not move it" 0 720 720 720
grep -q "ERROR: AddressSanitizer\|runtime error" $T/hh.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
