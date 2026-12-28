#!/bin/sh
# XWayland in the headless test compositor (hh, built from vcomp's own code by bhh.sh): vcomp as the X window manager.
# Plays vinit's part (a listening socket handed to Xwayland as descriptor 3, Xwayland run as an unprivileged user, -ac: who
# may connect is decided by who can reach the socket) and runs
# the small X11 app tests/xwayland/xclient. Checks: Xwayland is recognised and managed; the X11 window becomes a vcomp window
# with its title; the X server is told where it is in physical pixels (2x screen); a click lands at the right X pixel; keys
# reach it; a menu (override-redirect) is shown without a frame; the clipboard both ways while an X11 window is the active
# one (text copied in an X11 program reaches the Wayland side; a Wayland clipboard is pasted in an X11 program), and neither
# way when none is; the close button asks the app (WM_DELETE_WINDOW); Xwayland ends by itself about 10 s after its last
# app although vcomp stays connected (XFixes).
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
# The test window (400x300 px = 200x150 logical) is placed in the middle of the 1440x900 logical screen, at 620,375;
# the close button is the first of the dots over its top left corner (look.h LOOK_DOT_X).
cat > $T/script.txt <<'S'
4000 info
4300 click 720 450
4800 type ab
5400 clipsave /tmp/xwtest/clip.txt
5600 cliptext voidix-paste
5700 shot /tmp/xwtest/a.ppm
7500 click 638 389
8000 info
9000 clipsave /tmp/xwtest/clip2.txt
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
os.chmod(wl, 0o666)
os.setgroups([]); os.setgid(65534); os.setuid(65534)      # (Voidix has no setpriv)
os.execve(xw, [xw, ":7", "-rootless", "-terminate", "10", "-listenfd", "3", "-ac", "-shm"], env)
P
XP=$!
sleep 1.2
# DISPLAY=:N makes X11 programs try an abstract socket of that name first: vcomp holds it, so no program can take it, and a
# connection there is refused at once (the X11 programs then use the real socket: xclient below connects with DISPLAY=:7).
python3 -I - > $T/abstract.txt 2>&1 <<'P'
import errno, socket
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
try:
    s.bind('\0/tmp/.X11-unix/X7'); print('bound')
except OSError as e:
    print('bind', errno.errorcode[e.errno])
c = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
try:
    c.connect('\0/tmp/.X11-unix/X7'); print('connected')
except OSError as e:
    print('connect', errno.errorcode[e.errno])
P
DISPLAY=:$DN $CL > $T/client.txt 2>&1 &
CP=$!
# The clipboard (vcomp's window manager bridges it). X11 to Wayland: an X11 program copies text while the X11 window is the
# active one (after the click at 4.3 s); the compositor reads it at 5.4 s (hh clipsave), as a Wayland app would (xclip, kept in the foreground, ends
# after two requests, TARGETS and the text, or when the clipboard changes). Wayland to X11: the clipboard is set at 5.6 s
# (hh cliptext, as by a Wayland app) and an X11 program pastes it at about 6.5 s. After the X11 window has closed (7.5 s)
# no X11 window is active: an X11 program pastes (gets nothing) and copies (the clipboard read at 9 s is unchanged).
(
	sleep 2.6; printf 'voidix-clip' | DISPLAY=:$DN timeout 8 xclip -quiet -selection clipboard -loops 2 2>/dev/null &
	sleep 2; DISPLAY=:$DN timeout 3 xclip -o -selection clipboard > $T/paste.txt 2> $T/paste.err
	sleep 1.7; DISPLAY=:$DN timeout 3 xclip -o -selection clipboard > $T/paste2.txt 2> $T/paste2.err
	printf 'background' | DISPLAY=:$DN timeout 1 xclip -quiet -selection clipboard -loops 1 2>/dev/null
	wait
) &
XJ=$!
wait $CP
wait $XJ
X0=$(date +%s)
# Xwayland must end by itself (10 s after the app), while hh still runs.
for i in $(seq 1 30); do kill -0 $XP 2>/dev/null || break; sleep 1; done
XEND=$(( $(date +%s) - X0 ))
kill -0 $XP 2>/dev/null && { XALIVE=1; kill $XP; } || XALIVE=0
wait $HP
grep -q "Xwayland has started" $T/hh.log && ok "Xwayland is recognised by its user" || bad "Xwayland not recognised: $(tail -3 $T/hh.log | tr '\n' ' ')"
grep -q "X11 window manager running" $T/hh.log && ok "vcomp became the X window manager" || bad "no window manager: $(grep -i 'x11\|xwayland' $T/hh.log | head -3 | tr '\n' ' ')"
grep -q "window 'xtest window' app_id '' mapped=1 at 620,375" $T/hh.log && ok "the X11 window is a vcomp window with its title, placed at 620,375" || bad "window: $(grep 'hh: window' $T/hh.log | head -3 | tr '\n' ' ')"
[ "$(tr '\n' ' ' < $T/abstract.txt)" = "bind EADDRINUSE connect ECONNREFUSED " ] && ok "the abstract name X11 programs try first is vcomp's: no program can take it, connecting is refused" || bad "abstract name: $(cat $T/abstract.txt | tr '\n' ' ')"
grep -q "^screen 2880x1800" $T/client.txt && ok "the X server has the screen's real size (2880x1800: sharp)" || bad "screen: $(head -1 $T/client.txt)"
grep -q "^configure 1240 750 400 300" $T/client.txt && ok "the X server is told the window is at 1240,750 (physical pixels)" || bad "configure: $(grep configure $T/client.txt | tr '\n' ' ')"
grep -q "^focus in" $T/client.txt && ok "the X11 window gets the focus" || bad "no focus"
grep -q "^button 1 200 150" $T/client.txt && ok "a click at its middle arrives at X pixel 200,150" || bad "button: $(grep button $T/client.txt | tr '\n' ' ')"
[ "$(grep -c '^key ' $T/client.txt)" -ge 2 ] && ok "typed keys reach it" || bad "keys: $(grep key $T/client.txt | tr '\n' ' ')"
grep -q "window '' app_id '' mapped=1 at 50,50" $T/hh.log && ok "the menu (override-redirect) is shown at 50,50 (100,100 px)" || bad "menu: $(grep 'hh: window' $T/hh.log | tr '\n' ' ')"
grep -q "^delete" $T/client.txt && ok "the close button asks the app to close (WM_DELETE_WINDOW)" || bad "close: $(tail -2 $T/client.txt | tr '\n' ' ')"
[ "$XALIVE" = 0 ] && [ "$XEND" -le 13 ] && ok "Xwayland ended by itself after its last app ($XEND s)" || bad "Xwayland still running after $XEND s (alive=$XALIVE)"
grep -q "Xwayland has ended" $T/hh.log && ok "vcomp noticed Xwayland ending" || bad "end not noticed"
[ "$(cat $T/clip.txt 2>/dev/null)" = voidix-clip ] && ok "text copied in an X11 program reaches the Wayland clipboard" || bad "clipboard: '$(cat $T/clip.txt 2>/dev/null)' $(grep 'hh: clipboard\|x11 clipboard' $T/hh.log | tr '\n' ' ')"
[ "$(cat $T/paste.txt 2>/dev/null)" = voidix-paste ] && ok "a Wayland clipboard is pasted in an X11 program" || bad "paste: '$(cat $T/paste.txt 2>/dev/null)' $(cat $T/paste.err 2>/dev/null) $(grep 'x11 clipboard' $T/hh.log | tr '\n' ' ')"
[ -f $T/paste2.txt ] && [ ! -s $T/paste2.txt ] && ok "with no X11 window active, an X11 program gets nothing from the clipboard" || bad "pasted with no X11 window active: '$(cat $T/paste2.txt 2>/dev/null)'"
[ "$(cat $T/clip2.txt 2>/dev/null)" = voidix-paste ] && ok "with no X11 window active, what an X11 program copies does not reach the clipboard" || bad "clipboard after a background copy: '$(cat $T/clip2.txt 2>/dev/null)'"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/hh.log && bad "memory checker: $(grep -m2 'ERROR\|runtime error' $T/hh.log | tr '\n' ' ')" || ok "no memory errors in the compositor"
command -v xclip > /dev/null || echo "     (no xclip here: the clipboard checks cannot pass)"
echo "xwayland: $pass passed, $fail failed"
# Build: /home/claude/build/bhh.sh asan; gcc -o /home/claude/build/xclient tests/xwayland/xclient.c -lxcb
