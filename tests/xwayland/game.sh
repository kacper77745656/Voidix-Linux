#!/bin/sh
# Games in the window manager: the windows Steam's overlay marks with a game's number (STEAM_GAME; 769 is Steam itself). Checks: a
# game's window as large as the screen gets the whole screen (nothing of ours over its corners), also when the mark or the size
# comes later; Windows+Down makes it a window and Windows+Up the whole screen again; Steam's own window is maximised like any
# other; a game that does not close when asked has 20 s, and then only the game is ended.
# Usage: tests/xwayland/game.sh [XWAYLAND-BINARY]     (as root; HH and XCLIENT as in run.sh; about 40 s)
XW=${1:-/usr/bin/Xwayland}
HH=${HH:-$HOME/vwork/trap/hh}
CL=${XCLIENT:-/tmp/xclient}
T=/tmp/xwgame; rm -rf $T; mkdir -p $T/cg; chmod 755 $T
DN=9; XS=/tmp/.X11-unix/X$DN
mkdir -p /tmp/.X11-unix; chmod 1777 /tmp/.X11-unix; rm -f $XS
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/script.txt <<'S'
3500 info
4000 chord 125 108
4800 info
5000 chord 125 103
5800 info
6000 chord 56 62
8300 info
8400 chord 125 103
9200 info
9400 chord 56 62
10900 info
12500 info
12700 chord 56 62
14700 info
16500 info
16700 chord 56 62
23500 info
38500 info
39000 quit
S
HH_SCALE=2 HH_NO_DEBUG= VCOMP_XWAYLAND_UID=65534 VCOMP_XWAYLAND_DISPLAY=$XS VCOMP_APPS_CGROUP=$T/cg \
	$HH $T /usr/share/fonts/inter $T/script.txt 2880 1800 > $T/hh.log 2>&1 &
HP=$!
sleep 0.7
python3 -I - "$XS" "$XW" "$T/wayland-0" > $T/xw.log 2>&1 <<'P' &
import os, socket, sys
path, xw, wl = sys.argv[1:4]
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(path); os.chmod(path, 0o666); s.listen(16)
os.dup2(s.fileno(), 3); os.set_inheritable(3, True)
env = {"PATH": "/usr/bin", "WAYLAND_DISPLAY": wl, "LD_LIBRARY_PATH": os.environ.get("XW_LIBS", "")}
os.chmod(wl, 0o666)
os.setgroups([]); os.setgid(65534); os.setuid(65534)      # (Voidix has no setpriv)
os.execve(xw, [xw, ":9", "-rootless", "-listenfd", "3", "-ac", "-shm"], env)
P
XP=$!
export DISPLAY=:$DN
at() { sleep "$1"; shift; n=$1; shift; exec $CL --game "$n" "$@" > $T/$n.txt; }
at 1.4 filling 105600 2880 1800 &
at 6.4 steam 769 2880 1800 &
at 9.4 later 105600 2880 1800 late &
at 12.4 shop 769 1200 800 & SP=$!
at 12.9 grows 105600 2880 1800 grow deaf & GP=$!
wait $HP
kill -0 $GP 2>/dev/null && GAME=runs || GAME=ended
kill $SP $GP $XP 2>/dev/null
# state N TITLE: how the window was at the Nth info; frame N TITLE: where it was
state() { awk -v n="$1" -v t="'$2'" '/hh: reserved/ { k++ } k == n - 1 && $2 == "state" && $3 == t { print $4, $5, $6 }' $T/hh.log; }
frame() { awk -v n="$1" -v t="'$2'" '/hh: reserved/ { k++ } k == n - 1 && $2 == "frame" && $3 == t { print $4, $5 }' $T/hh.log; }
is() { [ "$1" = "$2" ] && ok "$3" || bad "$3: '$1', not '$2'"; }
is "$(state 1 filling) $(frame 1 filling)" "full=1 max=0 game=1 0,0 1440x900" "a game's window as large as the screen has the whole screen"
is "$(state 2 filling)" "full=0 max=0 game=1" "Windows+Down makes it a window"
case "$(frame 2 filling)" in *" 10"[0-9][0-9]x[67]*) ok "that window is three quarters of the screen ($(frame 2 filling))" ;; *) bad "the window's size: $(frame 2 filling)" ;; esac
is "$(state 3 filling) $(frame 3 filling)" "full=1 max=0 game=1 0,0 1440x900" "Windows+Up gives it the whole screen again"
grep -q "^delete" $T/filling.txt && ok "Alt+F4 asks the game to close" || bad "Alt+F4: $(tail -1 $T/filling.txt)"
case "$(state 4 steam)" in "full=0 "*"game=0") ok "Steam's own window is not taken for a game" ;; *) bad "Steam's window: $(state 4 steam)" ;; esac
is "$(state 5 steam)" "full=0 max=1 game=0" "Steam's own window is maximised like any other"
case "$(state 6 later)" in "full=0 "*"game=0") ok "without the mark a large window stays a window" ;; *) bad "before the mark: $(state 6 later)" ;; esac
is "$(state 7 later)" "full=1 max=0 game=1" "the mark a second later: the whole screen"
is "$(state 8 grows)" "full=0 max=0 game=1" "a small game window stays a window"
is "$(state 9 grows)" "full=1 max=0 game=1" "a game that then picks a size as large as the screen has the whole screen"
[ -n "$(state 10 grows)" ] && ok "a game that does not close is still there after 7 seconds" || bad "ended too early"
[ "$GAME" = ended ] && [ -z "$(state 11 grows)" ] && ok "after 20 seconds it is ended" || bad "not ended: $GAME $(state 11 grows)"
[ -n "$(state 11 shop)" ] && ok "Steam's window is still there then" || bad "Steam's window went with it"
grep -q "Illegal\|dumped\|ERROR: AddressSanitizer\|runtime error" $T/hh.log && bad "the compositor: $(grep -m2 'Illegal\|ERROR\|runtime error' $T/hh.log)" || ok "no errors in the compositor"
echo "game: $pass passed, $fail failed"
[ $fail = 0 ]
# Build: sh tools/voidix/bhh.sh trap; cc -o /tmp/xclient tests/xwayland/xclient.c -lxcb
