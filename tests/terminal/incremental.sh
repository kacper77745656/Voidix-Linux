#!/bin/sh
# (2026-11-22) Terminal draws only what changed and scrolls on the GPU (desktop/vapps/terminal.c draw, vwin_moved,
# voidix_scroll_v1 in vcomp: the band of text rows is kept turned round in the texture). maintainer: scrolling a maximised
# Terminal cost over 10 % of the processor and 40 % of the GPU. The same script runs three times in the headless compositor
# at 2880 x 1800, scale 2:
#   gpu   textures as on the laptop (HH_GPU_TEX=1), the app drawing as it normally does (moves sent to the compositor);
#   full  the same, but with VTERMINAL_FULL=1 (everything drawn and sent every time, as before);
#   cpu   without textures (hh keeps its own copy: the compositor ignores the moves and takes the whole band).
# Every screenshot must be the same to the pixel in all three: after scrolling back by touchpad in small and big steps, up
# and down, past the top, after typing a command, a drag selection, and the pointer over the + button; after each scrolling
# step also the windows as vcomp's own drawing code places them (srv_render_surface, the band drawn in pieces; "rshot",
# gpu and full only). While scrolling, the
# rows sent to the GPU are counted (in small steps of 3 lines, at most an eighth of full) and the app's processor time is compared (at most two thirds: each picture still moves the whole band in the app's own memory).
# Usage: sh tests/terminal/incremental.sh   (after bd.sh plain and bhh.sh plain)
R=$(cd "$(dirname "$0")/../.." && pwd)
HH=${HH:-/home/claude/build/work-plain/hh}
VT=${VT:-/home/claude/build/work-plain/desktop/vapps/vterminal}
T=$(mktemp -d /tmp/claude-0/tinc.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
tic -x -o $T/terminfo $R/core/vterm/voidix.ti 2>/dev/null || { mkdir -p $T/terminfo; tic -x -o $T/terminfo $R/core/vterm/voidix.ti; }
mkdir -p /usr/share/apps; cp $R/desktop/apps/terminal.app /usr/share/apps/terminal.app
run() {   # run MODE-DIR ENV...
	O=$T/$1; shift; mkdir -p $O/sock $O/home
	{
	echo "1500 click 1122 188"
	echo "2500 type seq 1 3000"
	echo "2600 key 28"
	echo "4000 move 700 450"
	echo "4900 texrows start"
	t=5000; k=0
	for dir in -4 -4 -40 15 40 -7 -40 -40 -40 -40 -40 10; do
		i=0; while [ $i -lt 12 ]; do echo "$t finger $dir"; t=$((t+16)); i=$((i+1)); done
		t=$((t+400)); echo "$t shot $O/s$k.ppm"; echo "$t rshot $O/r$k.ppm"; [ $k = 1 ] && echo "$t texrows small"; k=$((k+1)); t=$((t+100))
	done
	echo "$t texrows scroll"; t=$((t+10))
	echo "$t type echo hi"; t=$((t+100)); echo "$t key 28"; t=$((t+500)); echo "$t shot $O/s$k.ppm"; k=$((k+1))
	t=$((t+100)); echo "$t down 300 600"; t=$((t+50)); echo "$t move 500 640"; t=$((t+50)); echo "$t up"; t=$((t+400)); echo "$t shot $O/s$k.ppm"; k=$((k+1))
	t=$((t+100)); echo "$t move 204 20"; t=$((t+400)); echo "$t shot $O/s$k.ppm"; k=$((k+1))
	echo "$((t+500)) quit"
	} > $O/script
	HH_SCALE=2 HH_NO_GRAB=1 $HHENV $HH $O/sock /usr/share/fonts/inter $O/script 2880 1800 > $O/hh.log 2>&1 &
	HP=$!
	sleep 0.6
	(cd $O/home && env -i PATH=/usr/bin:/bin HOME=$O/home TERMINFO=$T/terminfo XDG_RUNTIME_DIR=$O/sock WAYLAND_DISPLAY=wayland-0 "$@" $VT > $O/vt.log 2>&1) &
	sleep 1
	VP=$(pgrep -n -f "^$VT")
	sleep 3.8                                       # the scrolling starts at 5 s
	a=$(awk '{print $14+$15}' /proc/$VP/stat)
	sleep 6                                         # 12 bursts of about 0.7 s
	b=$(awk '{print $14+$15}' /proc/$VP/stat)
	echo $((b - a)) > $O/ticks
	wait $HP
}
HHENV="env HH_GPU_TEX=1" run gpu
HHENV="env HH_GPU_TEX=1" run full VTERMINAL_FULL=1
HHENV="" run cpu
ok15() { [ "$(ls $T/$1/s*.ppm 2>/dev/null | wc -l)" = 15 ]; }
ok15 gpu && ok15 full && ok15 cpu && ok "15 screenshots in each run" || bad "screenshots: $(ls $T/gpu/s*.ppm 2>/dev/null | wc -l), $(ls $T/full/s*.ppm 2>/dev/null | wc -l), $(ls $T/cpu/s*.ppm 2>/dev/null | wc -l) of 15"
python3 -I - $T <<'P'
import sys
d = sys.argv[1]
def rd(p):
    try:
        with open(p, "rb") as f: return f.read()
    except OSError: return b""
same = [k for k in range(15) if rd(f"{d}/gpu/s{k}.ppm") == rd(f"{d}/full/s{k}.ppm") == rd(f"{d}/cpu/s{k}.ppm") != b""]
moved = len({rd(f"{d}/gpu/s{k}.ppm") for k in range(15)})
rs = [k for k in range(12) if rd(f"{d}/gpu/r{k}.ppm") == rd(f"{d}/full/r{k}.ppm") != b""]
print(("ok   " if len(rs) == 12 else "FAIL ") + "drawn by vcomp's own drawing code (the turned-round band in pieces): the same as with everything sent after each of the 12 scrolling steps: %d of 12" % len(rs))
print(("ok   " if len(same) == 15 else "FAIL ") + "every screenshot the same to the pixel: moved on the GPU, everything sent, without textures: %d of 15 (different pictures among them: %d)%s" % (len(same), moved, "" if len(same) == 15 else " differ: %s" % [k for k in range(15) if k not in same]))
sys.exit(0 if len(same) == 15 and moved >= 10 and len(rs) == 12 else 1)
P
[ $? = 0 ] && pass=$((pass+1)) || fail=$((fail+1))
rg=$(sed -n 's/^hh: texrows small //p' $T/gpu/hh.log); rf=$(sed -n 's/^hh: texrows small //p' $T/full/hh.log)
[ -n "$rg" ] && [ -n "$rf" ] && [ "$rg" -le $((rf / 8)) ] && ok "rows sent to the GPU while scrolling in small steps (3 lines a picture, as one touchpad step): $rg, sending everything $rf (at most an eighth)" || bad "rows sent to the GPU while scrolling in small steps: $rg, sending everything $rf"
rg=$(sed -n 's/^hh: texrows scroll //p' $T/gpu/hh.log); rf=$(sed -n 's/^hh: texrows scroll //p' $T/full/hh.log)
echo "     (the bigger steps after that: $rg rows against $rf)"
ti=$(cat $T/gpu/ticks); tf=$(cat $T/full/ticks)
[ "$ti" -le $((tf * 2 / 3)) ] && ok "processor time while scrolling: $ti ticks, drawing everything $tf (at most two thirds)" || bad "processor time while scrolling: $ti ticks, drawing everything $tf"
grep -l "Sanitizer\|runtime error" $T/*/vt.log $T/*/hh.log 2>/dev/null && bad "sanitizer reports" || ok "no sanitizer reports"
if [ $fail = 0 ]; then find "${T:?}" -name '*.ppm' -delete; echo "$pass passed, $fail failed (logs in $T; the screenshots, 45 x 15 MB, were deleted)"
else echo "$pass passed, $fail failed (files in $T)"; fi
[ $fail = 0 ]
