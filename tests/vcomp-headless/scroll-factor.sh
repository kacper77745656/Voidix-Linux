#!/bin/sh
# (2026-11-21) Two-finger touchpad scrolling can be less for one app: its .app file says "scroll = 0.5" (maintainer: half speed in
# Chromium only; the mouse wheel and every other app stay as they are). Three test windows under the headless compositor, the
# same scroll sent to each (hh's "finger 40": five steps of 40 pixels), the "pointer axis" lines the client received added up:
#   half   app id scrolltest-half  (scroll = 0.5)       must get half (100)
#   full   app id scrolltest-full  (no scroll line)      must get all (200)
#   bad    app id scrolltest-bad   (scroll = 7, then abc) is ignored: all (200)
# and a wheel click (hh "wheel 1") reaches the half window unchanged (10 units).
# The .app files are put in /usr/share/apps for the run and removed again.
# Usage: sh tests/vcomp-headless/scroll-factor.sh   (after /home/claude/build/bd.sh asan and bhh.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/scroll-factor.XXXXXX); mkdir -p $T/sock; chmod 777 $T $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
mkdir -p /usr/share/apps
printf 'name = Half\ncommand = /bin/true\nscroll = 0.5\n' > /usr/share/apps/scrolltest-half.app
printf 'name = Full\ncommand = /bin/true\n' > /usr/share/apps/scrolltest-full.app
printf 'name = Bad\ncommand = /bin/true\nscroll = 7\nscroll = abc\n' > /usr/share/apps/scrolltest-bad.app
cleanup() { rm -f /usr/share/apps/scrolltest-half.app /usr/share/apps/scrolltest-full.app /usr/share/apps/scrolltest-bad.app; }
trap cleanup EXIT
run() { env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0 timeout 20 $TW "$@"; }
one() {   # ID EXTRA-SCRIPT-LINES...: one window of its own in a fresh compositor, then the scroll lines
	id=$1; shift
	rm -rf $T/sock; mkdir -p $T/sock; chmod 777 $T/sock
	{ printf '3500 move 720 450\n'; i=0; for l in "$@"; do printf '%d %s\n' $((4000 + i * 300)) "$l"; i=$((i+1)); done; printf '8000 quit\n'; } > $T/script
	ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh-$id.log 2>&1 &
	HP=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
	run win $id 700 500 336699 --secs 7 --app-id scrolltest-$id > $T/$id.txt 2>&1
	wait $HP 2>/dev/null
	grep -q 'ERROR: \|runtime error' $T/hh-$id.log && bad "the memory checker found something ($id): $(grep -m1 'ERROR: \|runtime error' $T/hh-$id.log)"
}
sumaxis() { grep 'pointer axis [0-9]' $1 | awk '{s+=$NF} END {printf "%.1f", s+0}'; }
one half "finger 40"
a=$(sumaxis $T/half.txt)
[ "$a" = 100.0 ] && ok "scroll = 0.5: half of the 200 units arrive ($a)" || bad "scroll = 0.5: $a units (want 100)"
one full "finger 40"
a=$(sumaxis $T/full.txt)
[ "$a" = 200.0 ] && ok "no scroll line: all 200 units arrive ($a)" || bad "no scroll line: $a units (want 200)"
one bad "finger 40"
a=$(sumaxis $T/bad.txt)
[ "$a" = 200.0 ] && ok "scroll = 7 / abc is ignored: all 200 units arrive ($a)" || bad "wrong scroll lines: $a units (want 200)"
one half "wheel 1"
a=$(sumaxis $T/half.txt)
[ "$a" = 10.0 ] && ok "a wheel click is not changed by scroll = 0.5 ($a units)" || bad "wheel click: $a units (want 10)"
grep -q 'pointer axis_stop' $T/half.txt && ok "the stop still arrives" || { one half "finger 40"; grep -q 'pointer axis_stop' $T/half.txt && ok "the stop still arrives" || bad "no axis_stop for the half window"; }
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
