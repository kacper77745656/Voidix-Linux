#!/bin/sh
# (2026-11-22) srv_cover (desktop/vcomp/srv.c): which window hides everything under it in the part of the screen a frame
# draws, so that vcomp skips the wallpaper and the windows under it.
# hh with HH_GPU_TEX=1 (2880 x 1800, scale 2) asks srv_cover about rectangles ("cover X Y W H", physical pixels):
#   Terminal floating (at 534,340, 1812 x 1120): a part inside it -> terminal; a part crossing its edge -> none;
#   maximised: nearly the whole screen -> terminal;
#   Activity opened on top (no title strip since 2026-12-15, four round corners; at 484,340, 2072 x 1280 physical): a
#   part inside it -> activity; a part along its bottom edge but clear of the corners -> activity (2026-11-22: before,
#   any window with round corners never counted); a part over its bottom left corner -> activity with one "hole" (the
#   corner square, where what is under it is drawn first; 2026-11-23, kit m15t's log: Activity sends whole rows down to
#   its bottom edge, so before the holes the whole wallpaper was drawn under it);
#   Terminal maximised with its own button (left in its tab row; the order close, maximise, minimise: 306,188 logical), minimised
#   (60,18): the same. (The app files come from the repo: VCOMP_APPS_DIR.)
# And "scenecheck X Y W H": that part drawn by srv_render_frame (the wallpaper, a made-up pattern here, and the windows
# under the hiding window only in its holes) into a picture full of junk must equal the whole screen drawn with
# everything (the stub cuts pictures to their round corners and to the clip): over the corner, a whole-width band along
# Activity's bottom (two holes), a part inside Activity, a part crossing its edges; with Terminal maximised, then minimised.
# Usage: sh tests/vcomp-headless/cover.sh   (after bd.sh plain and bhh.sh plain)
R=$(cd "$(dirname "$0")/../.." && pwd)
HH=${HH:-/home/claude/build/work-plain/hh}
VT=${VT:-/home/claude/build/work-plain/desktop/vapps/vterminal}
VA=${VA:-/home/claude/build/work-plain/desktop/vapps/vactivity}
[ ! -d "$VA" ] || VT=$VA/vterminal VA=$VA/vactivity      # a folder with the apps, as for the other tests
T=$(mktemp -d /tmp/claude-0/cover.XXXXXX); mkdir -p $T/sock $T/home
tic -x -o $T/terminfo $R/core/vterm/voidix.ti
cat > $T/script <<S
2000 cover 600 400 100 100
2050 cover 500 400 200 100
2100 click 306 188
2900 cover 10 10 2800 1700
4500 info
4600 cover 1300 800 200 100
4610 cover 1000 1536 400 84
4620 cover 484 1536 200 84
4630 scenecheck 484 1536 200 84
4640 scenecheck 484 1476 2072 144
4650 scenecheck 1300 800 200 100
4660 scenecheck 500 300 2000 1500
4700 click 60 18
5500 cover 484 1536 200 84
5510 cover 1300 800 200 100
5520 scenecheck 484 1536 200 84
5530 scenecheck 484 1476 2072 144
5540 scenecheck 500 300 2000 1500
6000 quit
S
VCOMP_APPS_DIR=$R/desktop/apps HH_GPU_TEX=1 HH_SCALE=2 HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
sleep 0.6
(cd $T/home && env -i PATH=/usr/bin:/bin HOME=$T/home TERMINFO=$T/terminfo XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $VT > $T/vt.log 2>&1) &
sleep 3
env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $VA > $T/va.log 2>&1 &
AP=$!
wait $HP
kill $AP 2>/dev/null      # only this one: by name it also ended the apps of other tests
grep "hh: cover\|wm frame" $T/hh.log
pass=0 fail=0
chk() { if grep -q "hh: cover $1: $2\$" $T/hh.log; then pass=$((pass+1)); echo "ok   $3"; else fail=$((fail+1)); echo "FAIL $3 ($(grep "hh: cover $1:" $T/hh.log))"; fi; }
chk "600 400 100 100" terminal "a part inside the floating Terminal: Terminal hides it"
chk "500 400 200 100" none "a part across its edge: nothing hides all of it"
chk "10 10 2800 1700" terminal "maximised: nearly the whole screen is hidden by Terminal"
chk "1000 1536 400 84" activity "Activity on top: a part along its bottom edge, clear of its round corners: Activity hides it"
[ "$(grep -c "hh: cover 484 1536 200 84: activity hole 484,1600 20x20\$" $T/hh.log)" = 2 ] && { pass=$((pass+1)); echo "ok   a part over Activity's bottom left corner: Activity, with the corner square as a hole (Terminal maximised and minimised)"; } || { fail=$((fail+1)); echo "FAIL the corner part ($(grep "hh: cover 484 1536" $T/hh.log | tr '\n' ' '))"; }
[ "$(grep -c "hh: cover 1300 800 200 100: activity\$" $T/hh.log)" = 2 ] && { pass=$((pass+1)); echo "ok   a part inside Activity: Activity hides it (with Terminal maximised and minimised)"; } || { fail=$((fail+1)); echo "FAIL a part inside Activity ($(grep "hh: cover 1300 800" $T/hh.log | tr '\n' ' '))"; }
sc() {   # RECT WANT-WINDOW WANT-HOLES COUNT TEXT
	if [ "$(grep -c "hh: scenecheck $1: $2, $3 holes, 0 pixels differ" $T/hh.log)" = "$4" ]; then pass=$((pass+1)); echo "ok   $5"; else fail=$((fail+1)); echo "FAIL $5 ($(grep "hh: scenecheck $1:" $T/hh.log | tr '\n' ' '))"; fi
}
sc "484 1536 200 84" activity 1 2 "drawn with the corner hole: the same as everything drawn (Terminal maximised and minimised)"
sc "484 1476 2072 144" activity 2 2 "a whole-width band along Activity's bottom: two holes, the same as everything drawn"
sc "1300 800 200 100" activity 0 1 "a part inside Activity: only Activity drawn, the same as everything drawn"
sc "500 300 2000 1500" terminal 0 1 "a part crossing Activity's edges: the maximised Terminal hides it, the same as everything drawn"
sc "500 300 2000 1500" none 0 1 "the same with Terminal minimised: the wallpaper and Activity, the same as everything drawn"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
