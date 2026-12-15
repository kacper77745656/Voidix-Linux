#!/bin/sh
# (2026-12-15) After the look redesign, maintainer: "grabbing a window by anywhere at the top should work" and "Make it so
# opening a app automaticly fulls screens it". In hh at 1440 x 900, scale 1:
#   - Files (opens at 220,110): a press on its "New folder" button (in the head, under the top row) dragged 100,50 moves
#     the window 100,50; a press in its search field dragged the same way does not (it selects text);
#   - Terminal (opens at 270,170): a press on its tab dragged 100,50 moves the window 100,50;
#   - with "openmax" (the look's default; hh turns it off unless HH_OPENMAX): Activity opens maximised (0,0, 1440x900);
#     a double click on its top row puts it back, centred at its own size (280,130).
# Usage: B=~/vwork/plain sh tests/vcomp-headless/top-drag.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VA=${VA:-$B/desktop/vapps}
APPS=${APPS:-$(cd "$(dirname "$0")/../../desktop/apps" && pwd)}
T=$(mktemp -d /tmp/claude-0/top-drag.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
# run NAME APP ENV: runs $T/NAME.script with the app; its window's places in $T/NAME.info
run() {
	D=$T/$1; mkdir -p $D/sock $D/home
	env $3 VCOMP_APPS_DIR=$APPS HH_NO_GRAB=1 $HH $D/sock /usr/share/fonts/inter $T/$1.script 1440 900 > $D/hh.log 2>&1 &
	HP=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $D/sock/wayland-0 ] && break; sleep 0.2; done
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 HOME=$D/home timeout 12 $VA/$2 > $D/app.log 2>&1 &
	AP=$!
	wait $HP; kill $AP 2> /dev/null
	awk '/hh: [0-9]+ windows/ { n++ } { print n+1 ": " $0 }' $D/hh.log | grep -E "window '|surface" > $T/$1.info
	grep -q "ERROR: AddressSanitizer\|runtime error" $D/hh.log $D/app.log && bad "$1: sanitizer reports" || ok "$1: no sanitizer reports"
}
at() { awk -F': ' -v n=$2 '$1==n && /window \x27/ { sub(/.* at /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/$1.info; }
shown() { awk -F': ' -v n=$2 '$1==n && /surface/ { sub(/.*shown as /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/$1.info; }

cat > $T/files.script <<'S'
2500 info
2700 down 480 170
2800 move 530 195
2900 move 580 220
3000 up
3400 info
3700 down 1200 180
3800 move 1250 205
3900 move 1300 230
4000 up
4400 info
4600 quit
S
run files vfiles ""
[ "$(at files 1)" = 220,110 ] && ok "Files opened at 220,110" || bad "Files opened at $(at files 1), wanted 220,110"
[ "$(at files 2)" = 320,160 ] && ok "a drag from its New folder button moved it 100,50" || bad "drag from a button: at $(at files 2), wanted 320,160"
[ "$(at files 3)" = 320,160 ] && ok "a drag in its search field did not move it" || bad "drag in the field: at $(at files 3), wanted 320,160"

cat > $T/term.script <<'S'
2500 info
2700 down 400 189
2800 move 450 214
2900 move 500 239
3000 up
3400 info
3600 quit
S
run term vterminal ""
[ "$(at term 1)" = 270,170 ] && ok "Terminal opened at 270,170" || bad "Terminal opened at $(at term 1), wanted 270,170"
[ "$(at term 2)" = 370,220 ] && ok "a drag from its tab moved it 100,50" || bad "drag from the tab: at $(at term 2), wanted 370,220"

cat > $T/max.script <<'S'
2500 info
2900 click 700 20
3000 click 700 20
3800 info
4000 quit
S
run max vactivity "HH_OPENMAX=1"
[ "$(at max 1)" = 0,0 ] && [ "$(shown max 1)" = 1440x900 ] && ok "openmax: Activity opened maximised (0,0, 1440x900)" || bad "openmax: at $(at max 1), $(shown max 1)"
[ "$(at max 2)" = 280,130 ] && ok "a double click put it back, centred at its own size (280,130)" || bad "put back: at $(at max 2), $(shown max 2), wanted 280,130"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
