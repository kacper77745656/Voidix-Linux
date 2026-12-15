#!/bin/sh
# (2026-11-25) Dragging in the Files app (desktop/vapps/files.c, "dragging things onto folders"). maintainer: "File dragging in
# the files app doesnt work which means i cant sort things into folders"; he chose drops "everywhere": folder rows, the
# sidebar places (Trash = move to the Trash), the pieces of the path; Ctrl at the drop copies (not tested: hh cannot hold a key).
# Headless compositor 2880 x 1800, scale 2; the window's logical pixels + (220, 110) are hh's click coordinates.
# Home: Documents/{Sub/, a.txt, b.txt}, Downloads, Gallery, Projects, notes.txt, todo.txt. Steps:
#   1 todo.txt dragged onto the Projects row               -> Projects/todo.txt
#   2 notes.txt dragged onto Documents in the sidebar      -> Documents/notes.txt
#   3 in Documents, everything selected (Ctrl+A) and dragged onto Sub, which is part of what is dragged -> nothing moves
#   4 a.txt dragged onto "Home" in the path                -> a.txt back in Home
#   5 b.txt dragged onto the Trash in the sidebar          -> b.txt in the Trash
#   6 notes.txt dragged onto Sub, Esc before letting go    -> nothing moves
#   7 a plain click on a row after all that still selects it (the status bar says "1 of ...")
# (2026-12-07) Presses are on the names (x 480): since box select, a press on the blank part of a row starts a box.
# Usage: sh tests/files/drag.sh   (after bd.sh plain and bhh.sh plain, then bd.sh plain again)
B=${B:-$HOME/vwork/plain}
HH=$B/hh; VF=$B/desktop/vapps/vfiles
T=$(mktemp -d /tmp/claude-0/drag.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
H=$T/home
mkdir -p $T/sock $T/root/run/vinit $H/Documents/Sub $H/Downloads $H/Gallery $H/Projects
echo a > $H/Documents/a.txt; echo b > $H/Documents/b.txt; echo n > $H/notes.txt; echo t > $H/todo.txt
# drag FROM-X FROM-Y TO-X TO-Y START-MS: press, move in steps, let go
drag() { echo "$5 down $1 $2"; echo "$(($5+100)) move $(($1+12)) $(($2+12))"; echo "$(($5+200)) move $(( ($1+$3)/2 )) $(( ($2+$4)/2 ))"
	echo "$(($5+300)) move $3 $4"; echo "$(($5+400)) move $3 $(($4+1))"; }
{
	echo "1500 click 1400 900"
	drag 480 415 520 347 2000; echo "2500 up"                 # 1 todo.txt (row 5) onto Projects (row 3)
	drag 480 381 320 224 3500; echo "3950 shot $T/mid.ppm"; echo "4000 up"   # 2 notes.txt (row 4) onto sidebar Documents
	echo "5000 click 320 224"                                  # into Documents: Sub, a.txt, b.txt, notes.txt
	echo "5600 chord 29 30"
	drag 480 279 520 245 6000; echo "6500 up"                 # 3 a.txt (selected with the rest) onto Sub (also selected)
	echo "7200 click 900 700"                                  # (a click on nothing: nothing selected)
	drag 480 279 540 130 7600; echo "8100 up"                 # 4 a.txt onto "Home" in the path
	drag 480 279 320 368 9000; echo "9500 up"                 # 5 b.txt (now row 1) onto the Trash
	drag 480 279 520 245 10500; echo "10950 key 1"; echo "11100 up"   # 6 notes.txt onto Sub, Esc first
	echo "12000 click 520 279"
	echo "12400 shot $T/end.ppm"
	echo "12600 quit"
} > $T/script
HH_SCALE=2 HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
sleep 0.6
env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 VFILES_ROOT=$T/root VFILES_HOME=$H VFILES_DEBUG=1 $VF > $T/vf.log 2>&1 &
FP=$!
wait $HP
kill $FP 2>/dev/null
[ -f $H/Projects/todo.txt ] && [ ! -e $H/todo.txt ] && ok "1 a file dropped on a folder row moves into it" || bad "1 todo.txt not in Projects"
[ -f $H/Documents/notes.txt ] && [ ! -e $H/notes.txt ] && ok "2 dropped on a sidebar place moves there" || bad "2 notes.txt not in Documents"
[ -d $H/Documents/Sub ] && [ -z "$(ls $H/Documents/Sub)" ] && ! grep -q "drop 4" $T/vf.log && ok "3 a folder cannot take a drag it is part of" || bad "3 something went into Sub: $(ls $H/Documents/Sub)"
[ -f $H/a.txt ] && [ ! -e $H/Documents/a.txt ] && ok "4 dropped on a piece of the path moves there" || bad "4 a.txt not back in Home"
ls $H/Trash 2>/dev/null | grep -q "^b.txt" && [ ! -e $H/Documents/b.txt ] && ok "5 dropped on the Trash goes to the Trash" || bad "5 b.txt not in the Trash ($(ls $H/Trash 2>&1))"
[ -f $H/Documents/notes.txt ] && grep -c "^drag " $T/vf.log | grep -q 6 && ok "6 Esc cancels a drag" || bad "6 notes.txt moved or drags seen: $(grep -c '^drag ' $T/vf.log)"
[ "$(grep -c '^drop ' $T/vf.log)" = 4 ] && ok "four drops done ($(grep '^drop ' $T/vf.log | tr '\n' ';'))" || bad "drops: $(grep '^drop ' $T/vf.log | tr '\n' ';')"
grep -q "Sanitizer\|runtime error" $T/vf.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed (files in $T; screenshots mid.ppm and end.ppm)"
[ $fail = 0 ]
