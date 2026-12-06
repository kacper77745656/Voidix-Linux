#!/bin/sh
# (review 2026-12-06) Two changes for minimised windows:
#  A: an app the background list keeps running while hidden no longer makes the compositor look at the sound and read the
#     list every second (the list is watched instead): while it is hidden the sound list is not opened at all; taken off
#     the list, it is frozen at once. Control: an app kept running by its sound is still looked at every second.
#  B: a minimised window of our own apps (vwin) is told it is suspended (xdg-shell 6) and lets its picture go (Terminal's
#     memfd:vwin); brought back, it has one again and draws itself whole.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/suspend-bg.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}; VT=${VT:-$B/desktop/vapps/vterminal}
T=/tmp/claude-0/suspend-bg; rm -rf $T; mkdir -p $T/sock $T/cg/apps/big
chmod a+x /tmp/claude-0; chmod 777 $T $T/sock; chmod -R 777 $T/cg
echo 0 > $T/cg/apps/big/cgroup.freeze; chmod 666 $T/cg/apps/big/cgroup.freeze
printf 'big 20002\n' > $T/uids
cp $TW $T/vtestwin && chmod 755 $T/vtestwin && TW=$T/vtestwin           # (the app's user may not reach the build folder)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
frz() { cat $T/cg/apps/big/cgroup.freeze; }
asuser() { # UID COMMAND...: setpriv where there is one; Voidix has only coreutils' chroot
	if command -v setpriv > /dev/null 2>&1; then u=$1; shift; setpriv --reuid $u --regid $u --clear-groups "$@"
	else u=$1; shift; chroot --userspec=$u:$u --groups=$u / "$@"; fi
}
startwin() { asuser 20002 env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $TW win test 1440 900 8a5a2a --secs 14 --app-id big --title big > $T/big.log 2>&1 & }
# how often FILE is opened in SECS seconds
cat > $T/opens.c <<'C'
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/inotify.h>
#include <time.h>
#include <unistd.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
int main(int argc, char **argv)
{
	int fd = inotify_init1(IN_NONBLOCK), n = 0;
	if (argc < 3 || fd < 0 || inotify_add_watch(fd, argv[1], IN_OPEN) < 0) { puts("-1"); return 1; }
	double end = now() + atof(argv[2]);
	char buf[4096];
	for (double left; (left = end - now()) > 0; ) {
		struct pollfd p = { fd, POLLIN, 0 };
		if (poll(&p, 1, (int)(left * 1000) + 1) > 0) { ssize_t r = read(fd, buf, sizeof buf); if (r > 0) n += (int)(r / sizeof(struct inotify_event)); }
	}
	printf("%d\n", n);
	return 0;
}
C
cc -O2 -o $T/opens $T/opens.c || exit 1
hhrun() { # SCRIPT-FILE: start hh with the test's list files
	VCOMP_APPS_CGROUP=$T/cg/apps VCOMP_APPS_UIDS=$T/uids VCOMP_BACKGROUND=$T/bg VCOMP_PLAYING=$T/playing HH_SCALE=2 \
	ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $1 2880 1800 > $1.log 2>&1 &
	HP=$!
	for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
	chmod 777 $T/sock/wayland-0
}
printf '2500 info\n3000 chord 125 108\n12000 quit\n' > $T/sa

# ---- A1: on the background list, minimised -------------------------------------------------------------------------------
printf '# test\nbig\n' > $T/bg; : > $T/playing
hhrun $T/sa; sleep 0.3; startwin
sleep 4.2; f1=$(frz)
n1=$($T/opens $T/playing 3); l1=$($T/opens $T/bg 0.1)
printf '# test\n' > $T/bg.new; mv $T/bg.new $T/bg                       # taken off the list (as Settings writes it)
sleep 0.7; f2=$(frz)
wait $HP; kill %1 2> /dev/null
grep -q "window 'big'\|big" $T/sa.log || echo "(note: no window named big in the log)"
[ "$f1" = 0 ] && ok "listed and minimised: not frozen" || bad "listed and minimised: frozen=$f1"
[ "$n1" = 0 ] && ok "listed and minimised: the sound list is not looked at (opened $n1 times in 3 s)" || bad "listed and minimised: the sound list was opened $n1 times in 3 s (want 0)"
[ "$f2" = 1 ] && ok "taken off the list: frozen within 0.7 s" || bad "taken off the list: frozen=$f2 after 0.7 s"

# ---- A2: kept running by its sound (control) ----------------------------------------------------------------------------
rm -f $T/sock/wayland-0*; echo 0 > $T/cg/apps/big/cgroup.freeze
: > $T/bg; printf 'big\n' > $T/playing
hhrun $T/sa; sleep 0.3; startwin
sleep 4.2; f3=$(frz)
n2=$($T/opens $T/playing 3.1)
: > $T/playing
sleep 1.8; f4=$(frz)
wait $HP; kill %1 2> /dev/null
[ "$f3" = 0 ] && ok "playing sound and minimised: not frozen" || bad "playing sound and minimised: frozen=$f3"
[ "$n2" -ge 2 ] 2> /dev/null && ok "playing sound: the sound is looked at every second ($n2 times in 3 s)" || bad "playing sound: the sound list opened $n2 times in 3 s (want 2 or more)"
[ "$f4" = 1 ] && ok "sound stopped: frozen" || bad "sound stopped: frozen=$f4"

# ---- B: Terminal minimised lets its picture go --------------------------------------------------------------------------
rm -f $T/sock/wayland-0*
printf '2500 info\n3000 chord 125 108\n5500 chord 56 15\n7000 shot %s/b.ppm\n8000 quit\n' $T > $T/sb
hhrun $T/sb; sleep 0.3
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 HOME=/root $VT --cmd 'sleep 30' > $T/vt.log 2>&1 &
TP=$!
sleep 2.4; m1=$(grep -c 'memfd:vwin' /proc/$TP/maps)
sleep 2.0; m2=$(grep -c 'memfd:vwin' /proc/$TP/maps)
sleep 2.0; m3=$(grep -c 'memfd:vwin' /proc/$TP/maps)
kill -0 $TP 2> /dev/null && alive=1 || alive=0                         # (before hh ends: then Terminal ends too)
wait $HP
kill $TP 2> /dev/null
px=$(python3 - $T/b.ppm <<'P'
import sys
d = open(sys.argv[1], 'rb').read()
parts, pos = [], 0
while len(parts) < 4:
    while d[pos:pos+1].isspace(): pos += 1
    s = pos
    while not d[pos:pos+1].isspace(): pos += 1
    parts.append(d[s:pos])
pix = d[pos+1:]
print(sum(1 for i in range(0, len(pix), 3) if pix[i:i+3] == b'\x1b\x1f\x2a'))
P
)
[ "$m1" -ge 1 ] && ok "Terminal shown: it has its picture ($m1)" || bad "Terminal shown: no picture ($m1)"
[ "$m2" = 0 ] && ok "Terminal minimised: its picture is gone" || bad "Terminal minimised: it still has its picture ($m2)"
[ "$m3" -ge 1 ] && ok "Terminal back: it has a picture again" || bad "Terminal back: no picture ($m3)"
[ "$alive" = 1 ] && ok "Terminal still running" || bad "Terminal ended"
[ "${px:-0}" -gt 100000 ] && ok "Terminal back: drawn whole on the screen ($px of its background pixels)" || bad "Terminal back: only $px of its background pixels on the screen"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/sa.log $T/sb.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
