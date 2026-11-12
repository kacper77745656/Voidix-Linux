#!/bin/sh
# (2026-11-12, XWayland step 4) The X server's service file as it is (desktop/services/xwayland), with the real vinit as
# process 1 (as in tests/vinit/socket-test.sh) in the test root, the Xwayland of the test root, and the headless compositor
# hh (vcomp's own code) as the Wayland server and X window manager. Checks:
#   - after boot nothing X runs: vinit only listens; the user vxwayland exists already (vcomp looks for it)
#   - an X11 program of an app's user with the group x11 and DISPLAY=:0 (as vapp starts it) connects through the link in
#     /tmp/.X11-unix (the abstract name it tries first is the compositor's: refused); vinit starts Xwayland, which reaches the
#     compositor at /run/vcomp/wayland-0 and is recognised by its user; the window is shown and managed
#   - Xwayland runs as vxwayland with the extra group gpu only; no keyboard map files in the shared /tmp (they are written to
#     /run/vxwayland, made for it by vinit: seen with strace on 2026-11-12, server-0.xkm made there exclusively, read, deleted)
#   - a program of a user without the group x11 cannot connect
#   - when the X11 program is closed, Xwayland ends by itself and vinit listens again
# Needs the test root (tests/sandbox/README; the stand-in works), hh (bhh.sh) and xclient (see run.sh). About 35 s.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
V=${VROOT:-/home/claude/build/vroot}
HH=${HH:-/home/claude/build/work-asan/hh}
CL=${XCLIENT:-/home/claude/build/xclient}
T=$V/work/t13; rm -rf $T; mkdir -p $T/etcv/services $T/hh; chmod 755 $T $T/hh
OUT=/tmp/claude-0/t13; mkdir -p $OUT; rm -f $OUT/*
mkdir -p "$V/work/core" /etc/voidix
rsync -a --delete "$REPO/core/vinit/" "$V/work/core/vinit/"
cp "$CL" $T/xclient
chroot "$V" /usr/bin/env -i PATH=/usr/bin /bin/sh -c 'cd /work/t13 && cc -O1 -g -o vinit /work/core/vinit/main.c /work/core/vinit/service.c /work/core/vinit/launch.c' > $OUT/cc.log 2>&1
printf 'root:x:0:0:root:/root:/bin/sh\nnobody:x:65534:65534:nobody:/nonexistent:/usr/bin/false\n' > $T/passwd
printf 'root:x:0:\nnogroup:x:65534:\n' > $T/group
cp "$REPO/desktop/services/xwayland" $T/etcv/services/xwayland
: > $T/etcv/desktop
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }

unshare -p -f -m -u sh -c "
	mount --make-rprivate /
	mount --bind $T/passwd $V/etc/passwd; mount --bind $T/group $V/etc/group; mount --bind $T/etcv $V/etc/voidix
	mount -t tmpfs dev $V/dev && for n in null zero urandom random full tty; do cp -a /dev/\$n $V/dev/; done; : > $V/dev/kmsg
	mount -t proc proc $V/proc
	exec chroot $V /work/t13/vinit" > $OUT/vinit.out 2>&1 &
sleep 1.5
PID1=$(pgrep -f "^/work/t13/vinit" | tail -1)
IN() { nsenter -t "$PID1" -m -p -r --wd=/ -u /usr/bin/env -C / -i PATH=/usr/bin "$@"; }
IN /work/t13/vinit status | grep xwayland | grep -q "on demand" && [ -z "$(IN pgrep -x Xwayland)" ] &&
	ok "after boot vinit only listens for the X server (on demand)" || bad "boot: $(IN /work/t13/vinit status | grep xwayland)"
XU=$(IN grep '^vxwayland:' /etc/passwd | cut -d: -f3)
[ -n "$XU" ] && ok "the user vxwayland exists before anything connects ($XU)" || bad "no vxwayland user"

# The compositor (outside), its socket put where the service file says: /run/vcomp/wayland-0 inside vinit's world.
cat > $OUT/script.txt <<'S'
9000 info
12000 click 806 375
14000 info
36000 quit
S
HH_SCALE=2 HH_NO_DEBUG= VCOMP_XWAYLAND_UID=$XU VCOMP_XWAYLAND_DISPLAY=/proc/$PID1/root/run/xwayland/X0 VCOMP_APPS_CGROUP=$OUT \
	ASAN_OPTIONS=detect_leaks=0 $HH $T/hh /usr/share/fonts/inter $OUT/script.txt 2880 1800 > $OUT/hh.log 2>&1 &
HP=$!
sleep 1
IN sh -c 'mkdir -p /run/vcomp && chmod 711 /run/vcomp && : > /run/vcomp/wayland-0 && mount --bind /work/t13/hh/wayland-0 /run/vcomp/wayland-0'
# An X11 program as vapp would start it for an app with x11 = yes (its own user, the groups apps gpu x11, DISPLAY=:0) ...
IN setpriv --reuid=20077 --regid=20077 --groups=20000,19999,19998 env DISPLAY=:0 /work/t13/xclient > $OUT/client.txt 2>&1 &
CP=$!
sleep 4
XWP=$(IN pgrep -x Xwayland | head -1)
st=$(IN cat /proc/$XWP/status 2>/dev/null | grep -E '^(Uid|Groups)' | tr -s '\t ' ' ' | tr '\n' '|')
[ "$st" = "Uid: $XU $XU $XU $XU|Groups: 19999 |" ] && ok "vinit started Xwayland as vxwayland, extra group gpu only" || bad "Xwayland process: '$st' (pid '$XWP')"
IN ls /run/vxwayland > $OUT/xkb-own.txt 2>&1; IN sh -c 'ls /tmp/*.xkm 2>/dev/null' > $OUT/xkb-tmp.txt
# ... and one of a user without the group x11
IN setpriv --reuid=20078 --regid=20078 --groups=20000,19999 env DISPLAY=:0 /work/t13/xclient > $OUT/client2.txt 2>&1
wait $CP
X0=$(date +%s)
for i in $(seq 1 25); do [ -z "$(IN pgrep -x Xwayland)" ] && break; sleep 1; done
XEND=$(( $(date +%s) - X0 ))
IN /work/t13/vinit status | grep xwayland > $OUT/status-after.txt
IN cat /dev/kmsg > $OUT/kmsg.log 2>&1
kill $HP 2>/dev/null; wait $HP 2>/dev/null
kill -TERM "$PID1" 2>/dev/null; sleep 1

grep -q "^configure" $OUT/client.txt && grep -q "Xwayland has started" $OUT/hh.log && grep -q "X11 window manager running" $OUT/hh.log &&
	ok "DISPLAY=:0 with the group x11: the X11 program connects, vinit starts Xwayland, the compositor recognises it and manages it" ||
	bad "start: client '$(head -3 $OUT/client.txt | tr '\n' ' ')' hh: $(grep -i 'xwayland\|x11' $OUT/hh.log | head -3 | tr '\n' ' ') vinit: $(grep -i xwayland $OUT/kmsg.log | tail -3 | tr '\n' ' ')"
grep -q "window 'xtest window' app_id '' mapped=1" $OUT/hh.log && ok "its window is shown as a vcomp window" || bad "window: $(grep 'hh: window' $OUT/hh.log | head -2 | tr '\n' ' ')"
grep -q "^delete" $OUT/client.txt && ok "the close button closes it" || bad "close: $(tail -2 $OUT/client.txt | tr '\n' ' ')"
[ ! -s $OUT/xkb-tmp.txt ] && ok "no keyboard map files in the shared /tmp" || bad "keymaps in /tmp: $(cat $OUT/xkb-tmp.txt | tr '\n' ' ')"
grep -q "cannot connect" $OUT/client2.txt && ok "a program of a user without the group x11 cannot connect" || bad "user without x11: $(head -2 $OUT/client2.txt | tr '\n' ' ')"
[ "$XEND" -le 13 ] && grep -q "on demand" $OUT/status-after.txt && ok "Xwayland ended by itself $XEND s after the X11 program, and vinit listens again" ||
	bad "after: $XEND s, $(cat $OUT/status-after.txt)"
grep -q "ERROR: AddressSanitizer\|runtime error" $OUT/hh.log && bad "memory checker: $(grep -m2 'ERROR\|runtime error' $OUT/hh.log | tr '\n' ' ')" || ok "no memory errors in the compositor"
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
