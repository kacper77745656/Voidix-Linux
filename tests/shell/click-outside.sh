#!/bin/sh
# (2026-11-15) maintainer: "clicking or typing does nothing and I have to go into the emergency terminal and back" (the picture still
# moves). The real vshell in the headless compositor with a test window: the quick panel (and the home menu) is opened, a click
# on the window closes it ("click outside"), and after that
#   - a click on the window must reach the window (pointer button down/up in its log),
#   - typing must reach the window (key down/up in its log).
# Before the fix the panel kept the grab in the compositor: the shell forgot that it had it when it was told "dismissed" and so
# never gave it back; every later click was eaten and the keys went to the hidden panel.
# Usage: sh tests/shell/click-outside.sh   (after /home/claude/build/bhh.sh asan and bd.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}; VS=${VS:-$B/desktop/vshell/vshell}
HERE=$(cd "$(dirname "$0")" && pwd)
T=/tmp/claude-0/clickout; rm -rf $T; mkdir -p $T/sock $T/socks $T/state $T/sys $T/run $T/apps
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
python3 -I "$HERE/../settings/fakes.py" $T/socks > $T/fakes.log 2>&1 &
FP=$!
# logical screen 1440x900 (scale 2). The window (600x400) is placed by the compositor; the clicks go to its middle, found from
# hh's "info" lines below would be nicer, but a 600x400 window is centred: 720,450 is inside it.
cat > $T/script <<'S'
3000 info
4500 info
5000 click 720 450
6200 info
6500 click 720 450
6800 key 30
8500 info
9000 click 720 450
10200 info
10500 click 720 450
10800 key 48
11500 quit
S
E="env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0"
HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
T0=$(date +%s%N)
at() { n=$(( ($1 * 1000000 - ($(date +%s%N) - T0)) / 1000000 )); [ $n -gt 0 ] && sleep $(printf '%d.%03d' $((n / 1000)) $((n % 1000))); }
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
$E $VS --test --fonts /usr/share/fonts/inter --apps $T/apps --state $T/state --run $T/run --sys $T/sys --power $T/socks/power --launch $T/socks/launch > $T/vshell.log 2>&1 &
SP=$!
sleep 0.8
$E $TW win test 600 400 2a5a8a --secs 12 --title test > $T/win.log 2>&1 &
ctl() { $E $VS --run $T/run --ctl "$1"; }
at 4000; ctl quick > $T/c1.txt 2>&1
at 4700; ctl dump > $T/d1.txt 2>&1
at 5800; ctl dump > $T/d2.txt 2>&1
at 6400; n1=$(grep -c "pointer button" $T/win.log)
at 7500; n2=$(grep -c "pointer button" $T/win.log); k2=$(grep -c "key 30 " $T/win.log)
at 8000; ctl home > $T/c2.txt 2>&1
at 8700; ctl dump > $T/d3.txt 2>&1
at 9800; ctl dump > $T/d4.txt 2>&1
at 10400; n3=$(grep -c "pointer button" $T/win.log)
at 11300; n4=$(grep -c "pointer button" $T/win.log); k4=$(grep -c "key 48 " $T/win.log)
wait $HP
kill $SP $FP 2>/dev/null
grep -aq " quick 1 " $T/d1.txt && ok "the quick panel opens" || bad "the quick panel did not open: $(head -1 $T/d1.txt)"
grep -aq " quick 0 " $T/d2.txt && ok "a click on the window closes it" || bad "the quick panel is still open: $(head -1 $T/d2.txt)"
[ "$n1" = 0 ] && ok "that click itself is not passed to the window" || bad "the closing click reached the window ($n1 button events)"
[ "$n2" = 2 ] && ok "the next click reaches the window (down and up)" || bad "after the quick panel: the click did not reach the window ($n2 button events, wanted 2)"
[ "$k2" = 2 ] && ok "and typing reaches the window" || bad "after the quick panel: the key did not reach the window ($k2 key events, wanted 2)"
grep -aq "^home 1 " $T/d3.txt && ok "the home menu opens" || bad "the home menu did not open: $(head -1 $T/d3.txt)"
grep -aq "^home 0 " $T/d4.txt && ok "a click on the window closes it" || bad "the home menu is still open: $(head -1 $T/d4.txt)"
[ "$n3" = "$n2" ] && ok "that click itself is not passed to the window" || bad "the closing click reached the window"
[ "$n4" = $((n2 + 2)) ] && ok "the next click reaches the window (down and up)" || bad "after the home menu: the click did not reach the window ($n4 button events, wanted $((n2 + 2)))"
[ "$k4" = 2 ] && ok "and typing reaches the window" || bad "after the home menu: the key did not reach the window ($k4 key events, wanted 2)"
grep "kb focus" $T/hh.log | sed 's/^/     /'
grep -aq "ERROR: AddressSanitizer\|runtime error" $T/hh.log $T/vshell.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "click-outside: $pass passed, $fail failed"
[ $fail = 0 ]
