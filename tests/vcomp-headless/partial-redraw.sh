#!/bin/sh
# (review 2026-12-06, item 5) In Writer, Files, Settings, Database and Spreadsheet a hover or a caret blink redraws only the
# rows that change (vwin_redraw_rows: the app's drawing is kept to those rows by the canvas's clip in vkit; until then each
# one drew and checked the whole picture, 5 million pixels for a full-screen window). Each app runs in hh (GPU-texture
# path, as on the laptop) while the pointer moves over buttons, list rows and switches in a scrolled list, or a caret blinks:
#   - the pictures made of parts are right: then a key the app does nothing with (F12) makes a whole picture, and not one
#     row of it differs (nothing is sent: texrows 0), and the compositor's picture before and after is the same;
#   - the hovers and blinks send few rows; and (item 6, 2026-12-06) of those rows only the tiles of 64 x 64 px that changed
#     (vkit/vk_dmg.c, vcomp's gpu_texture_update_rect): a blink is at most 2 tiles wide (hh "texpix": pixels sent);
#   - Writer's page caret and Database's search field blink (rows are sent while nothing else happens);
#   - Spreadsheet's text fields keep their caret lit: nothing is sent while nothing happens.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/partial-redraw.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-/home/claude/build/work-plain}
HH=${HH:-$B/hh}; VA=${VA:-$B/desktop/vapps}
T=/tmp/claude-0/partial-redraw; rm -rf $T; mkdir -p $T/sock $T/home/Documents $T/home/Downloads $T/home/Gallery
echo hello > $T/home/notes.txt
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
run() { # NAME APP SCRIPT (with \n between lines; @ is the test folder)
	printf "$3" | sed "s|@|$T|g" | sed 's/^\([0-9]*\) texrows \(.*\)$/&\n\1 texpix \2/' > $T/$1.s
	rm -f $T/sock/wayland-0*
	HH_GPU_TEX=1 HH_SCALE=2 $HH $T/sock /usr/share/fonts/inter $T/$1.s 2880 1800 > $T/$1.log 2>&1 & HP=$!
	for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 HOME=$T/home VWIN_CHECK=1 timeout 20 $VA/v$2 > $T/$1.app.log 2>&1 & AP=$!
	wait $HP; wait $AP 2> /dev/null
}
rows() { sed -n "s/^hh: texrows $2 //p" $T/$1.log; }
pix() { sed -n "s/^hh: texpix $2 //p" $T/$1.log; }
# The whole picture after F12 is the one made of parts: nothing sent, and the compositor shows the same before and after.
same() { # NAME LABEL
	r=$(rows $1 full)
	if [ "$r" = 0 ] && cmp -s $T/$1-a.ppm $T/$1-b.ppm; then ok "$1: $2: a whole picture is the same as the one made of parts"
	else bad "$1: $2: the whole picture differs (rows sent: '$r'; pictures $(cmp -s $T/$1-a.ppm $T/$1-b.ppm && echo same || echo differ))"; fi
}
few() { # NAME LABEL MAX [TILES]: at most MAX rows sent; with TILES, no wider than that many tiles of 64 px on average
	r=$(rows $1 $2); p=$(pix $1 $2)
	[ -n "$r" ] && [ "$r" -gt 0 ] && [ "$r" -le $3 ] && ok "$1: $2: $r rows sent (at most $3), $p pixels" || bad "$1: $2: rows sent '$r' (expected 1 to $3)"
	[ -z "$4" ] || { [ -n "$p" ] && [ "$p" -le $(($4 * 64 * r)) ] && ok "$1: $2: only the part that changed: $p pixels, at most $4 tiles wide" || bad "$1: $2: $p pixels for $r rows (more than $4 tiles wide)"; }
}

# ---- Files: the sidebar, a list row, a button --------------------------------------------------------------------------------
run files files '2400 move 800 650\n2600 texrows start\n2700 move 313 212\n2800 move 313 260\n2900 move 500 301\n3000 move 482 193\n3100 move 313 308\n3300 texrows hover\n3400 rshot @/files-a.ppm\n3500 key 88\n3800 texrows full\n3900 rshot @/files-b.ppm\n4000 quit\n'
few files hover 1200
same files "hovers"

# ---- Settings: the sidebar, then switches in the scrolled list of apps ------------------------------------------------------
run settings settings '2400 move 360 600\n2600 texrows start\n2700 move 313 232\n2800 move 357 280\n2900 move 988 318\n3000 move 988 382\n3100 move 1108 446\n3300 texrows hover\n3400 rshot @/settings-a.ppm\n3500 key 88\n3800 texrows full\n3900 rshot @/settings-b.ppm\n4000 quit\n'
few settings hover 1200
same settings "hovers in the sidebar and the scrolled list"

# ---- Writer: the page caret blinks, then toolbar hovers ----------------------------------------------------------------------
# Writer does nothing at all with F12; Right at the end of the text moves nothing but makes a whole picture (and lights the
# caret). Typed at 2500: the caret goes off at 3000, on at 3500, off at 4000; the pictures are taken while it is lit.
run writer writer '2300 move 1350 500\n2500 type x\n2700 texrows start\n3580 texrows blink\n3600 rshot @/writer-a.ppm\n3650 key 106\n3750 texrows full\n3760 rshot @/writer-b.ppm\n3900 quit\n'
few writer blink 200 2
same writer "the page caret's blinks"
# typed at 2300: lit until 2800 and from 3300 to 3800
run writer2 writer '2200 move 1350 500\n2300 type x\n2350 texrows start\n2400 move 391 96\n2500 move 429 96\n2600 move 208 96\n2700 move 1350 500\n2800 move 467 96\n3200 texrows hover\n3400 rshot @/writer2-a.ppm\n3410 texrows pre\n3450 key 106\n3550 texrows full\n3560 rshot @/writer2-b.ppm\n3700 quit\n'
few writer2 hover 600
same writer2 "toolbar hovers"

# ---- Database: hovers, then the search field's caret ------------------------------------------------------------------------
run database database '2300 move 700 500\n2400 texrows start\n2500 move 160 221\n2600 move 425 113\n2700 move 573 130\n2800 move 160 299\n2900 move 700 500\n3100 texrows hover\n3200 rshot @/database-a.ppm\n3300 key 88\n3500 texrows full\n3600 rshot @/database-b.ppm\n3700 click 1190 804\n3900 texrows start2\n4900 texrows blink\n5000 rshot @/database-c.ppm\n5050 key 88\n5200 texrows full2\n5250 rshot @/database-d.ppm\n5300 quit\n'
few database hover 1200
same database "hovers"
few database blink 200 2
r=$(rows database full2)
[ "$r" = 0 ] && cmp -s $T/database-c.ppm $T/database-d.ppm && ok "database: the search field's blinks: a whole picture is the same as the one made of parts" || bad "database: the search field's blinks: rows sent '$r'"

# ---- Spreadsheet: hovers; the filter field's caret stays lit ----------------------------------------------------------------
run spreadsheet spreadsheet '2300 move 700 500\n2400 texrows start\n2500 move 205 131\n2600 move 205 166\n2700 move 745 131\n2800 move 700 500\n3000 texrows hover\n3100 rshot @/spreadsheet-a.ppm\n3200 key 88\n3400 texrows full\n3500 rshot @/spreadsheet-b.ppm\n3600 click 841 145\n3900 texrows start2\n5000 texrows still\n5100 quit\n'
few spreadsheet hover 1200
same spreadsheet "hovers"
r=$(rows spreadsheet still)
[ "$r" = 0 ] && ok "spreadsheet: the filter field's caret does not blink (nothing sent for 1.1 s)" || bad "spreadsheet: rows sent while nothing happened: '$r'"

# (2026-12-26: these apps draw by way of vkit/vk_page now, where a key that changes nothing draws nothing: VWIN_CHECK compares every
# picture with one drawn whole)
grep -l WRONG $T/*.app.log && bad "a picture made of parts is not the whole one: $(grep -h WRONG $T/*.app.log | head -1)" || ok "every picture is the same as one drawn whole"
grep -l "ERROR: AddressSanitizer\|runtime error" $T/*.app.log > /dev/null 2>&1 && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
