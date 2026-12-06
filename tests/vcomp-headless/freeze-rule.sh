#!/bin/sh
# (2026-11-15) The freezing rule (desktop/vcomp/apps.c), maintainer: "Apps are frozen when minimised" (fewer mistakes and bugs).
# Two apps, each its own user (as vapp runs them), in the headless compositor with made-up app groups:
#   - app "small" is fully covered by app "big"'s window: NOT frozen any more (before 2026-11-15 it was);
#   - "big" minimised (Windows key + Down): "big" frozen, "small" (visible again) not;
#   - "big" brought back with Alt+Tab: thawed.
# Checked against the old rule too: there "small" was frozen while covered (the first check fails).
# Usage: sh tests/vcomp-headless/freeze-rule.sh   (after /home/claude/build/bhh.sh asan and bd.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=/tmp/claude-0/freeze; rm -rf $T; mkdir -p $T/sock $T/cg/apps/small $T/cg/apps/big
chmod 777 $T $T/sock; chmod -R 777 $T/cg
for a in small big; do echo 0 > $T/cg/apps/$a/cgroup.freeze; chmod 666 $T/cg/apps/$a/cgroup.freeze; done
printf 'small 20001\nbig 20002\n' > $T/uids
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/script <<'S'
2500 info
4000 info
4100 chord 125 108
5000 info
6500 info
6600 chord 56 15
7500 info
9000 info
9500 quit
S
VCOMP_APPS_CGROUP=$T/cg/apps VCOMP_APPS_UIDS=$T/uids HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
chmod a+x /tmp/claude-0
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done; chmod 777 $T/sock/wayland-0
cp $TW $T/vtestwin && chmod 755 $T/vtestwin && TW=$T/vtestwin           # (the apps' users may not reach the build folder)
asuser() { # UID COMMAND...: setpriv where there is one; Voidix (2026-12-06) has only coreutils' chroot
	if command -v setpriv > /dev/null 2>&1; then u=$1; shift; setpriv --reuid $u --regid $u --clear-groups "$@"
	else u=$1; shift; chroot --userspec=$u:$u --groups=$u / "$@"; fi
}
run() { asuser $1 env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0 $TW win test $2 $3 $4 --secs 12 --app-id $5 --title $5 > $T/$5.log 2>&1 & }
run 20001 300 200 2a5a8a small
sleep 0.5
run 20002 1440 900 8a5a2a big
sleep 3.2; s1=$(cat $T/cg/apps/small/cgroup.freeze); b1=$(cat $T/cg/apps/big/cgroup.freeze)
sleep 1.6; s2=$(cat $T/cg/apps/small/cgroup.freeze); b2=$(cat $T/cg/apps/big/cgroup.freeze)
sleep 2.0; s3=$(cat $T/cg/apps/small/cgroup.freeze); b3=$(cat $T/cg/apps/big/cgroup.freeze)
wait $HP
echo "states: covered s=$s1 b=$b1; big minimised s=$s2 b=$b2; big back s=$s3 b=$b3"
grep "window '" $T/hh.log | head -4
[ "$s1" = 0 ] && [ "$b1" = 0 ] && ok "a fully covered app is not frozen" || bad "covered: small=$s1 big=$b1"
[ "$b2" = 1 ] && [ "$s2" = 0 ] && ok "the minimised app is frozen, the other is not" || bad "minimised: small=$s2 big=$b2"
[ "$b3" = 0 ] && ok "brought back with Alt+Tab: thawed" || bad "after Alt+Tab: big=$b3"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/hh.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
