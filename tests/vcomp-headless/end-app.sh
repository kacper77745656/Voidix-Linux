#!/bin/sh
# (2026-12-06) Ending apps that do not close (desktop/vcomp/wm.c window_end_app): asked to close (Alt+F4), an app that has
# not answered within 5 s is killed and its connection cut. Cutting it runs the destroy handlers of its windows; before
# srv_flush waited for libwayland to return, those flushed every client, and a flush to a client whose process had just
# died ended it a second time inside its own ending (the compositor crashed or spun; see srv.c, srv_flush). This test covers
# the path (now srv_client_destroy); it does not hit that crash, which needs the process gone before its connection is cut
# (the old compositor passes it too): tests/shell/tables.sh does, with 28 apps killed at once.
# Four stuck apps (wltest --no-close --no-pong), each asked to close right after it opens:
#   - each is ended by vcomp (its log says so, the process dies of SIGKILL), none earlier than 5 s after being asked;
#   - then 0 windows and 0 clients are left, a new window still opens, and the compositor quits on time by its script.
# Usage: sh tests/vcomp-headless/end-app.sh   (B = the build folder, after bd.sh and bhh.sh; default ~/vwork/plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/end-app.XXXXXX); mkdir -p $T/sock; chmod 777 $T $T/sock
cat > $T/script <<'S'
2000 chord 56 62
3200 chord 56 62
4400 chord 56 62
5600 chord 56 62
6500 info
12000 info
13500 info
14500 quit
S
HH_SCALE=1 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!; T0=$(date +%s%N)
at() { n=$(( ($1 * 1000000 - ($(date +%s%N) - T0)) / 1000000 )); [ $n -gt 0 ] && sleep $(printf '%d.%03d' $((n / 1000)) $((n % 1000))); }
win() { env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $TW win $1 300 200 2a5a8a --secs 30 --title "$1" $2 > $T/$1.log 2>&1 & }
at 1000; win e1 "--no-close --no-pong 60"; P1=$!
at 2200; win e2 "--no-close --no-pong 60"; P2=$!
at 3400; win e3 "--no-close --no-pong 60"; P3=$!
at 4600; win e4 "--no-close --no-pong 60"; P4=$!
at 12500; win ok ""; P5=$!
st=""; for p in $P1 $P2 $P3 $P4; do { wait $p; } 2>/dev/null; st="$st $?"; done
k=0; while kill -0 $HP 2>/dev/null && [ $k -lt 60 ]; do sleep 0.1; k=$((k+1)); done
kill -0 $HP 2>/dev/null && { hh_end="still running 2 s after its quit"; kill -9 $HP; } || { wait $HP; hh_end="exit $?"; }
kill $P5 2>/dev/null; wait 2>/dev/null

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
n=$(grep -a -c 'close requested (ignored: --no-close)' $T/e1.log $T/e2.log $T/e3.log $T/e4.log | grep -c ':1$')
[ "$n" = 4 ] && ok "all 4 were asked to close once and ignored it" || bad "asked: $(grep -a -c 'close requested' $T/e?.log | tr '\n' ' ')"
[ "$(grep -a -c '^vcomp: ending an app (process' $T/hh.log)" = 4 ] && ok "vcomp ended 4 apps" || bad "ended: $(grep -a '^vcomp: ending' $T/hh.log | tr '\n' ';')"
[ "$st" = " 137 137 137 137" ] && ok "each died of SIGKILL (exit 137)" || bad "exit statuses:$st"
[ "$(grep -a '^hh: [0-9]* windows' $T/hh.log | head -n 1 | cut -d, -f1-2)" = "hh: 4 windows, 4 clients" ] && ok "none was ended before its 5 s (all 4 there 0.9 s before the first is due)" || bad "at 6.5 s: $(grep -a '^hh: [0-9]* windows' $T/hh.log | head -n 1)"
grep -a -q "^hh: 0 windows, 0 clients" $T/hh.log && ok "then 0 windows and 0 clients were left" || bad "left: $(grep -a '^hh: [0-9]* windows' $T/hh.log | head -n 1)"
grep -a -q "^hh: window 'ok' app_id '[^']*' mapped=1" $T/hh.log && grep -a -q '^hh: 1 windows, 1 clients' $T/hh.log && ok "a new window opens after" || bad "after: $(grep -a '^hh: ' $T/hh.log | tail -n 3 | tr '\n' ';')"
[ "$hh_end" = "exit 0" ] && ok "the compositor quit by its script (exit 0)" || bad "the compositor: $hh_end"
echo "end-app: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
