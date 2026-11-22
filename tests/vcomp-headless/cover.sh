#!/bin/sh
# (2026-11-22) srv_cover (desktop/vcomp/srv.c): which window hides everything under it in the part of the screen a frame
# draws, so that vcomp skips the wallpaper and the windows under it (maintainer: 40 % GPU while scrolling a maximised Terminal).
# hh with HH_GPU_TEX=1 (2880 x 1800, scale 2) asks srv_cover about rectangles ("cover X Y W H", physical pixels):
#   Terminal floating (at 540,340, 1800 x 1120): a part inside it -> terminal; a part crossing its edge -> none;
#   maximised: nearly the whole screen -> terminal;
#   Activity opened on top (compositor title bar, round corners): a part inside Activity -> terminal (Activity's corners
#   show what is under it, so it does not count; Terminal still hides the wallpaper);
#   Terminal minimised (its own button at 1364,18): the same part -> none.
# Usage: sh tests/vcomp-headless/cover.sh   (after bd.sh plain and bhh.sh plain)
R=$(cd "$(dirname "$0")/../.." && pwd)
HH=${HH:-/home/claude/build/work-plain/hh}
VT=${VT:-/home/claude/build/work-plain/desktop/vapps/vterminal}
VA=${VA:-/home/claude/build/work-plain/desktop/vapps/vactivity}
T=$(mktemp -d /tmp/claude-0/cover.XXXXXX); mkdir -p $T/sock $T/home
tic -x -o $T/terminfo $R/core/vterm/voidix.ti
mkdir -p /usr/share/apps; cp $R/desktop/apps/terminal.app /usr/share/apps/terminal.app
cat > $T/script <<S
2000 cover 600 400 100 100
2050 cover 500 400 200 100
2100 click 1122 188
2900 cover 10 10 2800 1700
4500 info
4600 cover 1300 800 200 100
4700 click 1364 18
5500 cover 1300 800 200 100
6000 quit
S
HH_GPU_TEX=1 HH_SCALE=2 HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
sleep 0.6
(cd $T/home && env -i PATH=/usr/bin:/bin HOME=$T/home TERMINFO=$T/terminfo XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $VT > $T/vt.log 2>&1) &
sleep 3
(env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $VA > $T/va.log 2>&1) &
wait $HP
pkill -f "^$VA" 2>/dev/null
grep "hh: cover\|wm frame" $T/hh.log
pass=0 fail=0
chk() { if grep -q "hh: cover $1: $2\$" $T/hh.log; then pass=$((pass+1)); echo "ok   $3"; else fail=$((fail+1)); echo "FAIL $3 ($(grep "hh: cover $1:" $T/hh.log))"; fi; }
chk "600 400 100 100" terminal "a part inside the floating Terminal: Terminal hides it"
chk "500 400 200 100" none "a part across its edge: nothing hides all of it"
chk "10 10 2800 1700" terminal "maximised: nearly the whole screen is hidden by Terminal"
chk "1300 800 200 100" terminal "Activity on top (round corners): it does not count, Terminal under it does"
[ "$(grep -c "hh: cover 1300 800 200 100: none" $T/hh.log)" = 1 ] && { pass=$((pass+1)); echo "ok   Terminal minimised: nothing hides that part"; } || { fail=$((fail+1)); echo "FAIL Terminal minimised"; }
echo "$pass passed, $fail failed (files in $T)"
