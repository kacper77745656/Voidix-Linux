#!/bin/sh
# (2026-12-15) The look redesign, step 3 (desktop/vapps/vwin.c vwin_dots_draw, vui.c vui_top_row): Voidix's apps draw the
# three plain round window buttons in their own top row ("titlebar = app" in desktop/apps/*.app, so the compositor draws
# none), and the row's free part moves the window. Activity in hh at 1440 x 900, scale 1 (its row: 40 high, buttons at
# 18, 39, 60 across and 20 down, since 2026-12-15 as near the corner as Terminal's); it opens at 280,130:
#   - a press on the row's free part, moved 100 right and 50 down: the window moved 100,50;
#   - its maximise button (the middle one since 2026-12-15: close, maximise, minimise): the window fills the screen at 0,0; a double click on the row's free part puts it back;
#   - its minimise button: minimised; Alt+Tab brings it back; its close button: the app goes.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/own-row.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VA=${VA:-$B/desktop/vapps}
APPS=${APPS:-$(cd "$(dirname "$0")/../../desktop/apps" && pwd)}
T=$(mktemp -d /tmp/claude-0/own-row.XXXXXX); mkdir -p $T/sock $T/home
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/script <<'S'
2500 info
2700 down 680 160
2800 move 730 185
2900 move 780 210
3000 up
3400 info
3800 click 419 200
4500 info
4900 click 700 30
5000 click 700 30
5700 info
6100 click 440 200
6700 info
7100 chord 56 15
7800 click 398 200
8800 info
9200 quit
S
VCOMP_APPS_DIR=$APPS HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 HOME=$T/home timeout 12 $VA/vactivity > $T/app.log 2>&1 &
AP=$!
wait $HP; kill $AP 2> /dev/null
awk '/hh: [0-9]+ windows/ { n++ } { print n+1 ": " $0 }' $T/hh.log | grep -E "window '|surface" > $T/info.txt
at() { awk -F': ' -v n=$1 '$1==n && /window \x27Activity\x27/ { sub(/.* at /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/info.txt; }
shown() { awk -F': ' -v n=$1 '$1==n && /surface/ { sub(/.*shown as /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/info.txt; }
[ "$(at 1)" = 280,130 ] && ok "opened at 280,130" || bad "opened at $(at 1), wanted 280,130"
[ "$(at 2)" = 380,180 ] && ok "a drag on the top row's free part moved it 100,50" || bad "the top row drag: at $(at 2), wanted 380,180"
[ "$(at 3)" = 0,0 ] && [ "$(shown 3)" = 1440x900 ] && ok "its maximise button: at 0,0, 1440x900" || bad "its maximise button: at $(at 3), $(shown 3)"
[ "$(at 4)" = 380,180 ] && ok "a double click on the top row put it back at 380,180" || bad "the double click: at $(at 4), wanted 380,180"
grep -q "wm minimize \"Activity\".*state=[a-z,]*minimized" $T/hh.log && ok "its minimise button: minimised" || bad "its minimise button: no minimised state in $T/hh.log"
[ -z "$(at 6)" ] && ok "its close button: the window is gone" || bad "its close button: still there at $(at 6)"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/hh.log $T/app.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
