#!/bin/sh
# (2026-11-22) srv_cover (desktop/vcomp/srv.c): which window hides everything under it in the part of the screen a frame
# draws, so that vcomp skips the wallpaper and the windows under it (maintainer: 40 % GPU while scrolling a maximised Terminal).
# hh with HH_GPU_TEX=1 (2880 x 1800, scale 2) asks srv_cover about rectangles ("cover X Y W H", physical pixels):
#   Terminal floating (at 540,340, 1800 x 1120): a part inside it -> terminal; a part crossing its edge -> none;
#   maximised: nearly the whole screen -> terminal;
#   Activity opened on top (compositor title bar, round bottom corners; its content at 640,364, 1760 x 1280 physical): a
#   part inside it -> activity; a part along its bottom edge but clear of the corners -> activity (2026-11-22: before,
#   any window with round corners never counted); a part over its bottom left corner -> terminal (the corner shows what
#   is under it; the maximised Terminal hides the wallpaper there);
#   Terminal minimised (its own button at 1364,18): the corner part -> none; the inside part -> still activity.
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
4610 cover 1000 1560 400 84
4620 cover 640 1560 200 84
4700 click 1364 18
5500 cover 640 1560 200 84
5510 cover 1300 800 200 100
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
chk "1000 1560 400 84" activity "Activity on top: a part along its bottom edge, clear of its round corners: Activity hides it"
chk "640 1560 200 84" terminal "a part over Activity's bottom left corner: the corner shows the maximised Terminal, which hides it"
[ "$(grep -c "hh: cover 1300 800 200 100: activity" $T/hh.log)" = 2 ] && { pass=$((pass+1)); echo "ok   a part inside Activity: Activity hides it (with Terminal maximised and minimised)"; } || { fail=$((fail+1)); echo "FAIL a part inside Activity ($(grep "hh: cover 1300 800" $T/hh.log | tr '\n' ' '))"; }
[ "$(grep -c "hh: cover 640 1560 200 84: none" $T/hh.log)" = 1 ] && { pass=$((pass+1)); echo "ok   Terminal minimised: nothing hides the corner part"; } || { fail=$((fail+1)); echo "FAIL Terminal minimised ($(grep "hh: cover 640 1560" $T/hh.log | tr '\n' ' '))"; }
echo "$pass passed, $fail failed (files in $T)"
