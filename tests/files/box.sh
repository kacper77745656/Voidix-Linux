#!/bin/sh
# (2026-12-07) Box select in the Files app (desktop/vapps/files.c, "box select"). maintainer: "add a feature so i can drag and
# select multable things such as files and drag them to places"; he chose "Like Windows Explorer": a press on a row's icon or
# name drags the file, a press on the rest of the row (or on empty list space) and a move draws a box that selects every row
# it touches. Each case is its own run of the headless compositor on a fresh home; the selection is checked by pressing
# Delete at the end (the selected files go to the Trash) and looking at what is left.
# Headless compositor 2880 x 1800, scale 2; the window's logical pixels + (220, 122) are hh's click coordinates.
# Home: Documents, Downloads, Gallery (rows 0-2), then f01.txt ... (row 3 on). Row R's middle is at y = 267 + 34 R;
# x 1100 is the Modified column (the blank part of a row), x 480 is on the name.
#   1 a box from the blank part of f01 down to f03                -> f01 f02 f03 selected
#   2 a press on f01's name and a move drags it (no box)          -> "drag 1", no box, nothing moves
#   3 a box from empty space under the last row up to f05         -> f05 f06
#   4 f01 clicked, then Ctrl held: a box over f01 and f02         -> f01 flips off, f02 on: f02
#   5 f01 clicked, then Shift held: a box over f04 and f05        -> added: f01 f04 f05
#   6 f01 clicked, then a box over f03 and f04, Esc before letting go -> the old selection: f01
#   7 40 files: a box from f01 held at the list's bottom edge     -> the list scrolls: all 40
#   8 a box over f01-f03, then f02 dragged by its name onto Documents -> all three in Documents
# Usage: sh tests/files/box.sh   (after bd.sh plain and bhh.sh plain, then bd.sh plain again)
B=${B:-$HOME/vwork/plain}
HH=$B/hh; VF=$B/desktop/vapps/vfiles
T=$(mktemp -d /tmp/claude-0/box.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }

# run NAME NFILES: the script is on stdin; the home is $T/NAME/home afterwards
run() {
	D=$T/$1; H=$D/home
	mkdir -p $D/sock $D/root/run/vinit $H/Documents $H/Downloads $H/Gallery
	i=1; while [ $i -le $2 ]; do echo $i > $H/f$(printf %02d $i).txt; i=$((i+1)); done
	{ echo "1500 click 1400 900"; cat; } > $D/script
	HH_SCALE=2 HH_NO_GRAB=1 $HH $D/sock /usr/share/fonts/inter $D/script 2880 1800 > $D/hh.log 2>&1 &
	HP=$!
	sleep 0.6
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 VFILES_ROOT=$D/root VFILES_HOME=$H VFILES_DEBUG=1 $VF > $D/vf.log 2>&1 &
	FP=$!
	wait $HP
	kill $FP 2>/dev/null
	wait $FP 2>/dev/null
}
# left NAME: the f files still in the home, on one line
left() { ls $T/$1/home | grep '^f' | sed 's/\.txt//' | tr '\n' ' ' | sed 's/ $//'; }
# box X0 Y0 X1 Y1 START-MS: press, move in steps, stay (the caller lets go)
box() { echo "$5 down $1 $2"; echo "$(($5+100)) move $(($1+12)) $(($2+12))"; echo "$(($5+200)) move $(( ($1+$3)/2 )) $(( ($2+$4)/2 ))"
	echo "$(($5+300)) move $3 $4"; echo "$(($5+400)) move $3 $(($4+1))"; }
DEL="key 111"

{ box 1100 369 1100 437 2000; echo "2500 up"; echo "2800 $DEL"; echo "4500 shot $T/c1/end.ppm"; echo "4600 quit"; } | run c1 6
[ "$(left c1)" = "f04 f05 f06" ] && ok "1 a box from a row's blank part selects the rows it touches" || bad "1 left: $(left c1)"

{ box 480 369 480 437 2000; echo "2350 shot $T/c2/mid.ppm"; echo "2500 up"; echo "3000 quit"; } | run c2 6
grep -q "^drag 1" $T/c2/vf.log && ! grep -q "^box" $T/c2/vf.log && [ "$(left c2)" = "f01 f02 f03 f04 f05 f06" ] && ok "2 a press on the name drags the file, no box" || bad "2 log: $(grep '^drag\|^box' $T/c2/vf.log | tr '\n' ';') left: $(left c2)"

{ box 1100 650 1100 505 2000; echo "2500 up"; echo "2800 $DEL"; echo "4500 quit"; } | run c3 6
[ "$(left c3)" = "f01 f02 f03 f04" ] && ok "3 a box from empty space under the rows" || bad "3 left: $(left c3)"

{ echo "2000 click 1100 369"; echo "2400 keydown 29"; box 1100 369 1100 403 2600; echo "3100 up"; echo "3200 keyup 29"; echo "3500 $DEL"; echo "5000 quit"; } | run c4 6
[ "$(left c4)" = "f01 f03 f04 f05 f06" ] && ok "4 Ctrl: the rows in the box flip" || bad "4 left: $(left c4)"

{ echo "2000 click 1100 369"; echo "2400 keydown 42"; box 1100 471 1100 505 2600; echo "3100 up"; echo "3200 keyup 42"; echo "3500 $DEL"; echo "5000 quit"; } | run c5 6
[ "$(left c5)" = "f02 f03 f06" ] && ok "5 Shift: the rows in the box are added" || bad "5 left: $(left c5)"

{ echo "2000 click 1100 369"; box 1100 437 1100 471 2400; echo "2900 key 1"; echo "3000 up"; echo "3300 $DEL"; echo "5000 quit"; } | run c6 6
[ "$(left c6)" = "f02 f03 f04 f05 f06" ] && grep -q "^box cancelled" $T/c6/vf.log && ok "6 Esc puts back the selection from before the box" || bad "6 left: $(left c6)"

{ box 1100 369 1100 740 2000; echo "6500 move 1100 741"; echo "6600 shot $T/c7/held.ppm"; echo "6700 up"; echo "7000 $DEL"; echo "10000 quit"; } | run c7 40
[ -z "$(left c7)" ] && ok "7 held at the bottom edge the list scrolls and the box takes all 40" || bad "7 left: $(left c7)"

{ box 1100 369 1100 437 2000; echo "2500 up"; box 480 403 480 267 3000; echo "3500 up"; echo "5000 quit"; } | run c8 6
[ "$(left c8)" = "f04 f05 f06" ] && [ "$(ls $T/c8/home/Documents | tr '\n' ' ')" = "f01.txt f02.txt f03.txt " ] && ok "8 the boxed files dragged by a name onto Documents all move there" || bad "8 left: $(left c8); Documents: $(ls $T/c8/home/Documents | tr '\n' ' ')"

grep -q "Sanitizer\|runtime error" $T/*/vf.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
