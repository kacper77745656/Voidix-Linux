#!/bin/sh
# (2026-12-15) The look redesign, step 2 (desktop/vcomp/wm.c): no title bar and no border. A window without its own top row
# (vtestwin) gets the three plain round buttons over its top left corner (close, maximise, minimise since 2026-12-15; LOOK_DOT_X 18,
# LOOK_DOT_STEP 21), and Windows key + drag anywhere on it moves it. hh at 1440 x 900, scale 1 (the whole screen is the
# work area); the 700 x 500 window opens at 370,200:
#   - its content is exactly where the window is (no title strip above, no border around);
#   - Windows key held, press in the middle of it, move 100 right and 50 down, let go: the window moved 100,50, and the app
#     got no press (it never saw the button);
#   - a click on the second button (maximise): the window fills the screen, at 0,0;
#   - a click on the third button (minimise): the window is minimised;
#   - Alt+Tab brings it back; a click on the first button (close): the app is asked to close and goes.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/frameless.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/frameless.XXXXXX); mkdir -p $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/script <<'S'
1500 info
2000 keydown 125
2100 down 720 450
2200 move 770 475
2300 move 820 500
2400 up
2500 keyup 125
2800 info
3200 click 509 268
3900 info
4300 click 60 18
4900 info
5300 chord 56 15
6000 click 18 18
7000 info
7500 quit
S
HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 timeout 10 $TW win t 700 500 336699 --secs 9 --app-id fl > $T/tw.log 2>&1 &
TP=$!
wait $HP; kill $TP 2> /dev/null
awk '/hh: [0-9]+ windows/ { n++ } { print n+1 ": " $0 }' $T/hh.log | grep -E "window '|surface" > $T/info.txt
at() { awk -F': ' -v n=$1 '$1==n && /window \x27t\x27/ { sub(/.* at /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/info.txt; }
surf() { awk -F': ' -v n=$1 '$1==n && /surface/ { sub(/.*surface [^ ]* at /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/info.txt; }
shown() { awk -F': ' -v n=$1 '$1==n && /surface/ { sub(/.*shown as /, "", $0); sub(/ .*/, "", $0); print $0; exit }' $T/info.txt; }
[ "$(at 1)" = 370,200 ] && [ "$(surf 1)" = 370,200 ] && ok "opened at 370,200 with its content there too (no title strip, no border)" || bad "opened: window at $(at 1), content at $(surf 1)"
[ "$(at 2)" = 470,250 ] && ok "Windows key + drag moved it 100,50 (now at $(at 2))" || bad "Windows key + drag: at $(at 2), wanted 470,250"
grep -q "button" $T/tw.log && bad "the app got a press during the Windows key drag ($(grep -m1 button $T/tw.log))" || ok "the app saw no press during the Windows key drag"
[ "$(at 3)" = 0,0 ] && [ "$(shown 3)" = 1440x900 ] && ok "the maximise button: at 0,0, 1440x900" || bad "the maximise button: at $(at 3), $(shown 3)"
grep -q "wm minimize \"t\".*state=[a-z,]*minimized" $T/hh.log && ok "the minimise button: minimised" || bad "the minimise button: no minimised state in $T/hh.log"
[ -z "$(at 5)" ] && ok "the close button: the window is gone" || bad "the close button: still there at $(at 5)"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/hh.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
