#!/bin/sh
# (2026-11-14) The Terminal app (desktop/vapps/terminal.c) in the headless compositor (hh, built by bhh.sh), with a real bash:
# typing and Enter; paste with Ctrl+Shift+V (the clipboard set as by another app); a drag selects text and Ctrl+Shift+C copies
# it (read back as another app would); + opens a second tab ("Terminal 2"); a right click pastes; the second tab's X closes it;
# the maximise button makes the window full size and the shell is told the new size (stty size); `exit` in the last tab closes
# the window; no sanitizer reports. Also the screen model's resize test (tests/terminal/resize-test.c).
# Needs: the repo's desktop/apps/terminal.app (VCOMP_APPS_DIR: "titlebar = app", so the compositor draws no buttons), the
# terminfo entry built with tic.
# Usage: sh tests/terminal/run.sh   (after /home/claude/build/bd.sh asan vapps/vterminal and bhh.sh plain)
HERE=$(cd "$(dirname "$0")" && pwd)
R=$HERE/../..
HH=${HH:-/home/claude/build/work-plain/hh}
VT=${VT:-/home/claude/build/work-asan/desktop/vapps/vterminal}
T=/tmp/claude-0/term; rm -rf $T; mkdir -p $T/sock $T/terminfo $T/home
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cc -Wall -fsanitize=address,undefined -I $R/core/vterm -o $T/rt $R/tests/terminal/resize-test.c $R/core/vterm/term.c && $T/rt > $T/rt.txt 2>&1 \
	&& ok "the screen model resizes ($(grep -c '^ok' $T/rt.txt) checks)" || bad "the screen model's resize test: $(grep FAIL $T/rt.txt | head -3)"
tic -x -o $T/terminfo $R/core/vterm/voidix.ti
# The window (900 x 560 logical) is placed at 270,170. Text starts at 276,212; a cell is 8 x 16 logical. The + is at 548,190,
# the second tab's X at 694,190, the maximise button at 309,188 (the middle one since 2026-12-15) (since 2026-12-15 the buttons are at the tab row's left and
# the tabs start after them: + 74).
cat > $T/script <<'S'
1500 type echo hello
1600 key 28
2300 shot /tmp/claude-0/term/b.ppm
2400 cliptext echo pasted-text
2500 chord 29 42 47
2700 key 28
3300 shot /tmp/claude-0/term/c.ppm
3400 down 277 236
3450 move 300 236
3500 move 315 236
3550 up
3600 chord 29 42 46
3900 clipsave /tmp/claude-0/term/clip.txt
4000 click 548 190
4700 type echo tab2
4800 key 28
5300 shot /tmp/claude-0/term/d.ppm
5400 rclick 600 400
5600 key 28
6100 shot /tmp/claude-0/term/e.ppm
6300 click 694 190
6900 shot /tmp/claude-0/term/f.ppm
7000 click 309 188
7800 type stty size
7900 key 28
8500 shot /tmp/claude-0/term/g.ppm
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
python3 - $T <<'PY' > $T/check.txt
import sys
from PIL import Image
t = sys.argv[1]
def img(n): return Image.open('%s/%s.ppm' % (t, n)).convert('RGB').crop((0, 0, 1440, 900))
for n in 'bcdefg': img(n).save('%s/%s.png' % (t, n))
PY
grep -q "^hello$" $T/clip.txt && ok "a drag selects text and Ctrl+Shift+C copies it (\"$(cat $T/clip.txt)\")" || bad "copy: the clipboard has [$(cat $T/clip.txt 2>/dev/null)]"
grep -q "window 'Terminal' app_id 'terminal' mapped=1 at 0," $T/hh.log && ok "the maximise button makes the window full size" || bad "maximise: $(grep "window 'Terminal'" $T/hh.log | tail -1)"
grep -q "hh: 0 windows" $T/hh.log && ok "exit in the last tab closes the window" || bad "the window is still there after exit"
grep -q "exit 0" $T/vt.exit && ok "the app ended by itself, cleanly" || bad "the app's end: $(cat $T/vt.exit)"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/vt.log && bad "sanitizer reports: $(grep -m1 'ERROR\|runtime error' $T/vt.log)" || ok "no sanitizer reports"
echo "pictures: $T/b.png .. g.png (look: hello; pasted-text; two tabs; right-click paste; one tab; stty size at full size)"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
