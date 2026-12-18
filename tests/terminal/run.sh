#!/bin/sh
# (2026-11-14) The Terminal app (desktop/vapps/terminal.c) in the headless compositor (hh, built by bhh.sh), with a real bash:
# typing and Enter; paste with Ctrl+Shift+V (the clipboard set as by another app); a drag selects text and Ctrl+Shift+C copies
# it (read back as another app would); + opens a second tab ("Terminal 2"); a right click pastes; the second tab's X closes it;
# the maximise button makes the window full size and the shell is told the new size (stty size); `exit` in the last tab closes
# the window; no sanitizer reports. Also the screen model's resize test (tests/terminal/resize-test.c).
# Needs: the repo's desktop/apps/terminal.app (VCOMP_APPS_DIR: "titlebar = app", so the compositor draws no buttons), the
# terminfo entry built with tic.
HERE=$(cd "$(dirname "$0")" && pwd)
R=$HERE/../..
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}
VT=${VT:-$B/desktop/vapps/vterminal}
T=$(mktemp -d /tmp/claude-0/term.XXXXXX) || exit 1
mkdir -p $T/sock $T/terminfo $T/home
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cc -Wall ${SANITIZE:-} -I $R/core/vterm -o $T/rt $R/tests/terminal/resize-test.c $R/core/vterm/term.c && $T/rt > $T/rt.txt 2>&1 \
	&& ok "the screen model resizes ($(grep -c '^ok' $T/rt.txt) checks)" || bad "the screen model's resize test: $(grep FAIL $T/rt.txt | head -3)"
tic -x -o $T/terminfo $R/core/vterm/voidix.ti
cat > $T/script <<S
1500 type echo hello
1600 key 28
2300 shot $T/b.ppm
2400 cliptext echo pasted-text
2500 chord 29 42 47
2700 key 28
3300 shot $T/c.ppm
3400 down 274 248
3450 move 297 248
3500 move 312 248
3550 up
3600 chord 29 42 46
3900 clipsave $T/clip.txt
4000 click 545 196
4700 type echo tab2
4800 key 28
5300 shot $T/d.ppm
5400 rclick 600 400
5600 key 28
6100 shot $T/e.ppm
6300 click 691 196
6900 shot $T/f.ppm
7000 click 306 194
7800 type stty size
7900 key 28
8500 shot $T/g.ppm
8600 info
8800 type exit
8900 key 28
9800 info
10200 quit
S
VCOMP_APPS_DIR=$R/desktop/apps HH_SCALE=2 HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
sleep 0.6
(cd $T/home && env -i PATH=/usr/bin:/bin HOME=$T/home TERMINFO=$T/terminfo XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 \
	ASAN_OPTIONS=detect_leaks=0 timeout 15 $VT > $T/vt.log 2>&1; echo "exit $?" > $T/vt.exit) &
wait $HP
sleep 1
grep -q "^hello$" $T/clip.txt && ok "a drag selects text and Ctrl+Shift+C copies it (\"$(cat $T/clip.txt)\")" || bad "copy: the clipboard has [$(cat $T/clip.txt 2>/dev/null)]"
grep -q "window 'Terminal' app_id 'terminal' mapped=1 at 0," $T/hh.log && ok "the maximise button makes the window full size" || bad "maximise: $(grep "window 'Terminal'" $T/hh.log | tail -1)"
grep -q "hh: 0 windows" $T/hh.log && ok "exit in the last tab closes the window" || bad "the window is still there after exit"
grep -q "exit 0" $T/vt.exit && ok "the app ended by itself, cleanly" || bad "the app's end: $(cat $T/vt.exit)"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/vt.log && bad "sanitizer reports: $(grep -m1 'ERROR\|runtime error' $T/vt.log)" || ok "no sanitizer reports"
echo "pictures: $T/b.ppm .. g.ppm (look: hello; pasted-text; two tabs; right-click paste; one tab; stty size at full size)"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
