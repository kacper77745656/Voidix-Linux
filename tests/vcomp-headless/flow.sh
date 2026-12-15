#!/bin/sh
# (2026-12-15) The look redesign, step 4 (desktop/vcomp/anim.c): the animation styles of Settings ("anim" in the look file).
# hh at 1440 x 900, scale 1, no shell (so a minimised window goes to the middle of the bottom: 700,852 40x40), animations
# 1 s long (HH_ANIM), pictures drawn as vcomp draws them (HH_GPU_TEX, HH_GPU_PIC, "rshot"). A 700 x 500 window (336699)
# opens at 370,200; its buttons are at 388 (close), 409 (minimise), 430 (maximise), y 218. Run twice, Flow and Scale:
#   - maximise, picture taken a third of the way: it is drawn between its old place and the whole screen;
#   - restore (the maximise button at 60,18), minimise, picture half way: Flow: the window narrows towards the bottom
#     (its lowest rows narrower than its top rows) and reaches below where it was; Scale: a smaller copy of it, the same
#     shape, lower down; after the animation nothing of it is drawn;
#   - Alt+Tab brings it back: half way it is still not at its place; a second later it is exactly at 370,200 700x500;
#   - the close button, picture half way: a smaller copy in the same middle (720,450), then nothing.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/flow.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/flow.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
# box FILE: "x y w h top_w bottom_w" of the window's colour in a picture (none: "-"), and the widths of its top and bottom rows
box() {
python3 -I - "$1" <<'P'
import sys
d = open(sys.argv[1], 'rb').read()
parts = d.split(b'\n', 3)
w, h = map(int, parts[1].split()); px = parts[3]
rows = {}
for y in range(h):
    row = px[y * w * 3:(y + 1) * w * 3]
    xs = [x for x in range(0, w) if row[x * 3:x * 3 + 3] == b'\x33\x66\x99']
    if xs: rows[y] = (min(xs), max(xs))
if not rows: print('-'); sys.exit()
ys = sorted(rows)
x0 = min(r[0] for r in rows.values()); x1 = max(r[1] for r in rows.values())
top = rows[ys[0] + 2] if ys[0] + 2 in rows else rows[ys[0]]
bot = rows[ys[-1] - 2] if ys[-1] - 2 in rows else rows[ys[-1]]
print(x0, ys[0], x1 - x0 + 1, ys[-1] - ys[0] + 1, top[1] - top[0] + 1, bot[1] - bot[0] + 1)
P
}
run() {
style=$1
D=$T/$style; mkdir -p $D/sock $D/look
echo "anim $style" > $D/look/look
cat > $D/script <<S
1500 info
1800 click 430 218
2130 rshot $D/m1.ppm
3000 info
3200 click 60 18
4400 info
4600 click 409 218
5100 rshot $D/g1.ppm
5800 rshot $D/g2.ppm
6000 chord 56 15
6500 rshot $D/g3.ppm
7400 rshot $D/g4.ppm
7600 click 388 218
8100 rshot $D/g5.ppm
8900 rshot $D/g6.ppm
9200 quit
S
HH_NO_GRAB=1 HH_GPU_TEX=1 HH_GPU_PIC=1 HH_ANIM=1000 HH_LOOK=$D/look $HH $D/sock /usr/share/fonts/inter $D/script 1440 900 > $D/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $D/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 timeout 12 $TW win t 700 500 336699 --secs 11 --app-id fl > $D/tw.log 2>&1 &
TP=$!
wait $HP; kill $TP 2> /dev/null
for f in m1 g1 g2 g3 g4 g5 g6; do [ -f $D/$f.ppm ] && echo "$f $(box $D/$f.ppm)" || echo "$f none"; done > $D/boxes.txt
b() { awk -v n=$1 '$1==n { $1=""; print substr($0, 2) }' $D/boxes.txt; }
set -- $(b m1); [ $# = 6 ] && [ $1 -gt 0 ] && [ $1 -lt 370 ] && [ $3 -gt 700 ] && [ $3 -lt 1440 ] \
	&& ok "$style: maximise a third of the way: drawn at $1,$2 $3x$4, between its place and the screen" || bad "$style: maximise a third of the way: $(b m1)"
set -- $(b g1)
if [ $style = flow ]; then
	[ $# = 6 ] && [ $(($2 + $4)) -gt 720 ] && [ $6 -lt $(($5 * 2 / 3)) ] \
		&& ok "flow: minimise half way: it pours down (bottom at $(($2 + $4))), its bottom row $6 wide under a top row $5 wide" || bad "flow: minimise half way: $(b g1)"
else
	[ $# = 6 ] && [ $3 -lt 600 ] && [ $3 -gt 50 ] && [ $2 -gt 200 ] && [ $6 = $5 ] \
		&& ok "scale: minimise half way: a smaller copy at $1,$2 $3x$4, lower down" || bad "scale: minimise half way: $(b g1)"
fi
[ "$(b g2)" = - ] && ok "$style: after minimising nothing of it is drawn" || bad "$style: after minimising: $(b g2)"
[ "$(b g3)" != - ] && [ "$(b g3)" != "370 200 700 500 700 700" ] && ok "$style: restoring half way: on its way back ($(b g3))" || bad "$style: restoring half way: $(b g3)"
set -- $(b g4); [ "$1 $2 $3 $4" = "370 200 700 500" ] && ok "$style: restored at 370,200 700x500" || bad "$style: restored: $(b g4)"
set -- $(b g5); [ $# = 6 ] && [ $3 -lt 700 ] && [ $3 -gt 500 ] && [ $(($1 * 2 + $3)) -ge 1438 ] && [ $(($1 * 2 + $3)) -le 1442 ] \
	&& ok "$style: closing half way: a smaller copy in the same middle ($1,$2 $3x$4)" || bad "$style: closing half way: $(b g5)"
[ "$(b g6)" = - ] && ok "$style: closed, nothing drawn" || bad "$style: closed: $(b g6)"
grep -q "ERROR: AddressSanitizer\|runtime error" $D/hh.log && bad "$style: sanitizer reports" || ok "$style: no sanitizer reports"
}
run flow
run scale

# With the shell (vshell, the pill at the bottom): it tells where the window's app button is (set_window_icon), and Flow's
# minimise pours the window into it: near the end it is a thin neck right above that button, going in under the pill
# (the shell's panels are drawn above windows and their animations).
D=$T/shell; mkdir -p $D/sock $D/look $D/state $D/sys $D/apps $D/run
VS=${VS:-$B/desktop/vshell/vshell}
echo "anim flow" > $D/look/look
printf '2600 info\n2800 click 409 218\n3680 rshot %s/e.ppm\n4300 quit\n' $D > $D/script
HH_NO_GRAB=1 HH_GPU_TEX=1 HH_GPU_PIC=1 HH_ANIM=1000 HH_LOOK=$D/look $HH $D/sock /usr/share/fonts/inter $D/script 1440 900 > $D/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $D/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
	--apps $D/apps --state $D/state --run $D/run --sys $D/sys > $D/vshell.log 2>&1 &
SP=$!
sleep 1
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 timeout 8 $TW win t 700 500 336699 --secs 7 --app-id fl > $D/tw.log 2>&1 &
TP=$!
wait $HP; kill $TP $SP 2> /dev/null; wait 2> /dev/null
icon=$(grep -m1 "hh: icon 't'" $D/hh.log | sed "s/.*'t' //")
ix=${icon%%,*}; rest=${icon#*,}; iy=${rest%% *}; iw=${rest#* }; iw=${iw%x*}
[ -n "$icon" ] && [ "$iy" -gt 800 ] && ok "shell: the window's app button is at $icon (set_window_icon)" || bad "shell: no app button told (hh.log: $(grep -c icon $D/hh.log) icon lines)"
set -- $(box $D/e.ppm)
[ $# = 6 ] && [ -n "$ix" ] && [ $(($2 + $4)) -gt $((iy - 20)) ] && [ $(($1 + $3 / 2)) -ge $ix ] && [ $(($1 + $3 / 2)) -le $((ix + iw)) ] \
	&& ok "shell: near the end of minimising it is over its button ($1,$2 $3x$4)" || bad "shell: near the end of minimising: $(box $D/e.ppm), button $icon"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
