#!/bin/sh
# Pass the staged usr/share/apps directory to exercise the actual Spotify entry.
set -eu
B=${B:-$HOME/vwork/plain}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
mkdir "$t/sock"
cat > "$t/script" <<'SCRIPT'
700 info
850 click 388 220
1100 click 551 232
1550 info
1750 click 202 32
2200 info
2350 chord 56 15
2900 click 160 32
3400 info
3600 quit
SCRIPT
VCOMP_APPS_DIR="$1" HH_NO_GRAB=1 "$B/hh" "$t/sock" /usr/share/fonts/inter "$t/script" 1440 900 >"$t/log" 2>&1 &
hp=$!
sleep .15
XDG_RUNTIME_DIR="$t/sock" WAYLAND_DISPLAY=wayland-0 timeout 6 "$B/desktop/vtestwin/vtestwin" win test 700 500 336699 --secs 5 --app-id spotify >"$t/client" 2>&1 &
cpid=$!
wait "$hp"
wait "$cpid"
grep -q 'pointer button .* down' "$t/client"
grep -q 'frame .* 0,0 1440x900' "$t/log"
grep -q 'wm minimize .*minimized' "$t/log"
[ "$(grep 'hh: [0-9]* windows' "$t/log" | tail -1 | cut -d' ' -f2)" = 0 ]
echo "Spotify navigation, maximise, minimise and close passed"
