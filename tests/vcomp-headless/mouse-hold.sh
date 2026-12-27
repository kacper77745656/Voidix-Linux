#!/bin/bash
# (2026-12-25) Games take the mouse (vcomp/hold.c): a lock with movements far beyond the screen, the ways out of it (another window
# takes the keyboard), a confinement to a part of the window, giving the pointer back in another place, no second pointer, and an
# X11 game that puts the pointer back in the middle all the time. usage: bash tests/vcomp-headless/mouse-hold.sh (as root, for Xwayland)
# B: the build folder, after bd.sh and bhh.sh
B=${B:-$HOME/vwork/plain}; R=$(cd "$(dirname "$0")/../.." && pwd); P=$R/desktop/protocol
T=$(mktemp -d /tmp/mouse-hold.XXXXXX); chmod 755 "$T"; trap 'kill $(jobs -p) 2>/dev/null; rm -rf "$T"' EXIT
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1"; fi; }
for p in xdg-shell relative-pointer-unstable-v1 pointer-constraints-unstable-v1; do
	wayland-scanner client-header $P/$p.xml $T/$p-client-protocol.h; wayland-scanner private-code $P/$p.xml $T/$p.c; done
cc -O1 -I$T -o $T/game $R/tests/vcomp-headless/mouse-hold.c $T/*.c -lwayland-client || exit 1
cc -O1 -o $T/look $R/tests/xwayland/look.c -lX11 -lXi || exit 1
screen() {   # NAME, script on stdin: a screen of 1440x900 at two pixels for one
	D=$T/$1; mkdir -p $D/cg; chmod 755 $D; cat > $D/script
	HH_ANIM=0 HH_SCALE=2 HH_NO_GRAB=1 VCOMP_XWAYLAND_UID=65534 VCOMP_XWAYLAND_DISPLAY=$D/X VCOMP_APPS_CGROUP=$D/cg $B/hh $D /usr/share/fonts/inter $D/script 2880 1800 > $D/out 2> $D/err &
	eval "$1=$!"; for _ in $(seq 20); do [ -S $D/wayland-0 ] && break; sleep 0.1; done; }
wl() { D=$T/$1; shift; XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 "$@"; }
has() { grep -q -- "$2" $T/$1/$3; }

screen lock <<S
900 move 720 470
1000 pointer start
1100 rel -900 0
1120 rel -900 10
1140 rel -900 0
1200 pointer turned
1300 click 720 470
2700 pointer other
2800 rel 30 0
2900 pointer free
4400 move 720 480
4500 pointer again
4700 quit
S
screen confine <<S
900 move 700 470
1000 rel 3000 0
1100 pointer right
1200 rel -3000 -3000
1300 pointer corner
1500 quit
S
screen hint <<S
900 move 720 470
1000 rel 5 5
1200 pointer back
1300 rel 10 0
1400 pointer on
1600 quit
S
screen twice <<S
1200 quit
S
screen x11 <<S
2600 move 720 470
2800 click 720 470
2900 rel -150 0
2940 rel -150 0
2980 rel -150 0
3020 rel -150 0
3060 rel -150 0
3100 rel -150 0
3140 rel -150 0
3180 rel -150 0
3300 pointer x
3400 click 720 470
3700 quit
S
wl lock $T/game lock > $T/lock/app & wl confine $T/game confine > $T/confine/app & wl hint $T/game hint > $T/hint/app & wl twice $T/game twice > $T/twice/app 2>&1 &
# (there from about 1.6 to 3.9 s: well before "other" and "free" are asked for, and gone well before "again")
( sleep 1.5; wl lock $B/desktop/vtestwin/vtestwin win other 300 200 8a5a2a --secs 2.3 > /dev/null 2>&1 ) &
D=$T/x11
python3 -I - $D/X $D/wayland-0 > $D/xw.log 2>&1 <<'P' &
import os, socket, sys
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.bind(sys.argv[1]); os.chmod(sys.argv[1], 0o666); s.listen(16)
os.dup2(s.fileno(), 3); os.set_inheritable(3, True)
os.setgroups([]); os.setgid(65534); os.setuid(65534)
os.execve("/usr/bin/Xwayland", ["Xwayland", ":78", "-rootless", "-listenfd", "3", "-ac", "-shm"], {"PATH": "/usr/bin", "WAYLAND_DISPLAY": sys.argv[2]})
P
chmod 666 $D/wayland-0; for _ in $(seq 20); do [ -S $D/X ] && break; sleep 0.1; done
DISPLAY=unix:$D/X $T/look hold > $D/app 2>&1 &
wait $lock $confine $hint $twice $x11
ok "the window under the pointer gets its lock, and no pointer is shown" 'has lock "pointer start 720.0,470.0 hidden locked" out && [ "$(head -1 $T/lock/app)" = locked ]'
ok "the pointer stays while the mouse moves" 'has lock "pointer turned 720.0,470.0 hidden locked" out'
ok "the game hears all of it, further than the screen is wide, in whole frames" 'has lock "click: moved -2700,10 plain -1350, .*open 0" app'
ok "a window that takes the keyboard frees the pointer" 'has lock "^unlocked" app && has lock "pointer other 720.0,470.0 shown$" out && has lock "pointer free 750.0,470.0 shown$" out'
ok "back in the game the lock is back" 'has lock "pointer again .* hidden locked" out && [ "$(grep -c "^locked" $T/lock/app)" = 2 ]'
x0=$(sed -n "s/.*pointer corner \([0-9.]*\),.*/\1/p" $T/confine/out) x1=$(sed -n "s/.*pointer right \([0-9.]*\),.*/\1/p" $T/confine/out)
ok "a confined pointer stops at the edges of its part ($x0 to $x1)" '[ "$(echo "$x1 - $x0 == 299" | bc 2>/dev/null || python3 -c "print(int($x1-$x0==299))")" = 1 ]'
ok "it stays visible as long as the app does not hide it, and is not locked" '! has confine locked out'
ok "a lock given back puts the pointer where the game had its own" 'python3 - $T <<Q
import re,sys
o=open(sys.argv[1]+"/hint/out").read(); c=open(sys.argv[1]+"/confine/out").read()
b=[float(v) for v in re.search(r"back ([\d.]+),([\d.]+)",o).groups()]; k=[float(v) for v in re.search(r"corner ([\d.]+),([\d.]+)",c).groups()]
n=float(re.search(r"on ([\d.]+),",o)[1]); sys.exit(not(b[0]-k[0]==50 and b[1]-k[1]==60 and n==b[0]+10))
Q'
ok "two locks on one window are an error, as the protocol says" 'has twice "ended: error 1" app'
ok "an X11 game that recentres the pointer turns by all of it" 'has x11 "click: turned -2400" app'
ok "and hears the mouse's own steps" '[ "$(grep "^raw -" $T/x11/app | sort -u)" = "raw -75" ]'
ok "and its pointer is not shown" 'has x11 "pointer x .* hidden" out'
echo "$pass passed, $fail failed"
[ $fail = 0 ] || { [ -z "$KEEP" ] || { cp -r $T $KEEP; }; for n in lock confine hint twice x11; do echo "-- $n"; cat $T/$n/out $T/$n/app | grep -v '^$' | tail -12; done; exit 1; }
