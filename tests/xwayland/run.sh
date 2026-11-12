#!/bin/sh
# XWayland in the headless test compositor (hh, built from vcomp's own code by bhh.sh): vcomp as the X window manager.
# Plays vinit's part (a listening socket handed to Xwayland as descriptor 3, Xwayland run as an unprivileged user, -ac: who
# may connect is decided by who can reach the socket) and runs
# the small X11 app tests/xwayland/xclient. Checks: Xwayland is recognised and managed; the X11 window becomes a vcomp window
# with its title; the X server is told where it is in physical pixels (2x screen); a click lands at the right X pixel; keys
# reach it; a menu (override-redirect) is shown without a frame; the close button asks the app (WM_DELETE_WINDOW); Xwayland
# ends by itself about 10 s after its last app although vcomp stays connected (XFixes).
# Usage: tests/xwayland/run.sh [XWAYLAND-BINARY]     (as root; needs hh, xclient: see the end of this file)
XW=${1:-/usr/bin/Xwayland}
HH=${HH:-/home/claude/build/work-asan/hh}
CL=${XCLIENT:-/home/claude/build/xclient}
T=/tmp/xwtest; rm -rf $T; mkdir -p $T/cg; chmod 755 $T
DN=7; XS=/tmp/.X11-unix/X$DN
mkdir -p /tmp/.X11-unix; chmod 1777 /tmp/.X11-unix; rm -f $XS
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
# The test window (400x300 px = 200x150 logical) is placed in the middle of the 1440x900 logical screen: its frame is
# 202x176 at 619,362, its content at 620,387; the close button is at the right end of the title bar.
cat > $T/script.txt <<'S'
4000 info
4300 click 720 462
4800 type ab
5500 shot /tmp/xwtest/a.ppm
6000 click 806 375
7000 info
24000 quit
S
HH_SCALE=2 HH_NO_DEBUG= VCOMP_XWAYLAND_UID=65534 VCOMP_XWAYLAND_DISPLAY=$XS VCOMP_APPS_CGROUP=$T/cg \
	ASAN_OPTIONS=detect_leaks=0 $HH $T /usr/share/fonts/inter $T/script.txt 2880 1800 > $T/hh.log 2>&1 &
HP=$!
sleep 0.7
# vinit's part: listen on the X socket, start Xwayland with it as descriptor 3, as an unprivileged user.
python3 -I - "$XS" "$XW" "$T/wayland-0" > $T/xw.log 2>&1 <<'P' &
import os, socket, sys
path, xw, wl = sys.argv[1:4]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(path); os.chmod(path, 0o666); s.listen(16)
os.dup2(s.fileno(), 3); os.set_inheritable(3, True)
env = {"PATH": "/usr/bin", "WAYLAND_DISPLAY": wl, "LD_LIBRARY_PATH": os.environ.get("XW_LIBS", "")}
os.execvpe("setpriv", ["setpriv", "--reuid=65534", "--regid=65534", "--clear-groups", xw, ":7", "-rootless", "-terminate", "10",
                       "-listenfd", "3", "-ac", "-shm"], env)
P
XP=$!
sleep 1.2
DISPLAY=:$DN $CL > $T/client.txt 2>&1 &
CP=$!
X0=$(date +%s)
wait $CP
# Xwayland must end by itself (10 s after the app), while hh still runs.
for i in $(seq 1 30); do kill -0 $XP 2>/dev/null || break; sleep 1; done
XEND=$(( $(date +%s) - X0 ))
kill -0 $XP 2>/dev/null && { XALIVE=1; kill $XP; } || XALIVE=0
wait $HP
grep -q "Xwayland has started" $T/hh.log && ok "Xwayland is recognised by its user" || bad "Xwayland not recognised: $(tail -3 $T/hh.log | tr '\n' ' ')"
grep -q "X11 window manager running" $T/hh.log && ok "vcomp became the X window manager" || bad "no window manager: $(grep -i 'x11\|xwayland' $T/hh.log | head -3 | tr '\n' ' ')"
grep -q "window 'xtest window' app_id '' mapped=1 at 620,387" $T/hh.log && ok "the X11 window is a vcomp window with its title, placed at 620,387" || bad "window: $(grep 'hh: window' $T/hh.log | head -3 | tr '\n' ' ')"
grep -q "^screen 2880x1800" $T/client.txt && ok "the X server has the screen's real size (2880x1800: sharp)" || bad "screen: $(head -1 $T/client.txt)"
grep -q "^configure 1240 774 400 300" $T/client.txt && ok "the X server is told the window is at 1240,774 (physical pixels)" || bad "configure: $(grep configure $T/client.txt | tr '\n' ' ')"
grep -q "^focus in" $T/client.txt && ok "the X11 window gets the focus" || bad "no focus"
grep -q "^button 1 200 150" $T/client.txt && ok "a click at its middle arrives at X pixel 200,150" || bad "button: $(grep button $T/client.txt | tr '\n' ' ')"
[ "$(grep -c '^key ' $T/client.txt)" -ge 2 ] && ok "typed keys reach it" || bad "keys: $(grep key $T/client.txt | tr '\n' ' ')"
grep -q "window '' app_id '' mapped=1 at 50,50" $T/hh.log && ok "the menu (override-redirect) is shown at 50,50 (100,100 px)" || bad "menu: $(grep 'hh: window' $T/hh.log | tr '\n' ' ')"
grep -q "^delete" $T/client.txt && ok "the close button asks the app to close (WM_DELETE_WINDOW)" || bad "close: $(tail -2 $T/client.txt | tr '\n' ' ')"
[ "$XALIVE" = 0 ] && [ "$XEND" -le 16 ] && ok "Xwayland ended by itself after its last app ($XEND s)" || bad "Xwayland still running after $XEND s (alive=$XALIVE)"
grep -q "Xwayland has ended" $T/hh.log && ok "vcomp noticed Xwayland ending" || bad "end not noticed"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/hh.log && bad "memory checker: $(grep -m2 'ERROR\|runtime error' $T/hh.log | tr '\n' ' ')" || ok "no memory errors in the compositor"
echo "xwayland: $pass passed, $fail failed"
# Build: /home/claude/build/bhh.sh asan; gcc -o /home/claude/build/xclient tests/xwayland/xclient.c -lxcb
