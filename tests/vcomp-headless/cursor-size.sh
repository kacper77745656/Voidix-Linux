#!/bin/sh
# (2026-11-21) A surface with no role is never shown, so the compositor does not check its picture's size against its scale
# (Chromium's pointer picture is 9x16 pixels at scale 2; the old check ended Chromium a few seconds after it opened). A window
# (a surface with a role) is still refused when its size is not a multiple of the scale.
#   cursor-odd-size   no role, scale 2, 9x16: the client must be left alone (this failed before)
#   wrong-scale       a window, 101x100 at scale 2: must still be refused
# Usage: sh tests/vcomp-headless/cursor-size.sh   (after /home/claude/build/bd.sh asan and bhh.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/cursor-size.XXXXXX); mkdir -p $T/sock; chmod 777 $T $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
printf '9000 quit\n' > $T/script
ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
run() { env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0 timeout 30 $TW "$@"; }
run abuse cursor-odd-size > $T/cursor.txt 2>&1; rc=$?
[ $rc = 0 ] && grep -q 'survived' $T/cursor.txt && ok "a role-less 9x16 picture at scale 2 is left alone" || bad "cursor-odd-size: rc $rc: $(tail -2 $T/cursor.txt | tr '\n' '|')"
run abuse wrong-scale > $T/wrong.txt 2>&1; rc=$?
[ $rc = 0 ] && grep -q 'refused' $T/wrong.txt && ok "a window with a size that does not fit its scale is still refused" || bad "wrong-scale: rc $rc: $(tail -2 $T/wrong.txt | tr '\n' '|')"
run win after 200 150 336699 --secs 1 > $T/after.txt 2>&1
grep -q 'mapped-request' $T/after.txt && ok "a window still opens afterwards" || bad "the compositor does not answer afterwards"
kill $HP 2>/dev/null; wait $HP 2>/dev/null
grep -q 'ERROR: \|runtime error' $T/hh.log && bad "the memory checker found something: $(grep -m1 'ERROR: \|runtime error' $T/hh.log)" || ok "nothing found by the memory checker"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
