#!/bin/sh
# (2026-11-22) Terminal draws only what changed (desktop/vapps/terminal.c draw; maintainer: scrolling cost over 10 % of the
# processor). The same script runs twice in the headless compositor at 2880 x 1800, scale 2: once as the app normally
# draws, once with VTERMINAL_FULL=1 (everything drawn every time, as before). Every screenshot must be the same to the
# pixel: after scrolling back by touchpad in small and big steps, up and down, past the top, after typing a command, a
# drag selection, and the pointer over the + button. The processor time of the app while scrolling is compared too.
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
	t=5000; k=0
	for dir in -10 -10 -40 15 40 -7 -40 -40 -40 -40 -40 10; do
		i=0; while [ $i -lt 12 ]; do echo "$t finger $dir"; t=$((t+16)); i=$((i+1)); done
		t=$((t+400)); echo "$t shot $O/s$k.ppm"; k=$((k+1)); t=$((t+100))
	done
	echo "$t type echo hi"; t=$((t+100)); echo "$t key 28"; t=$((t+500)); echo "$t shot $O/s$k.ppm"; k=$((k+1))
	t=$((t+100)); echo "$t down 300 600"; t=$((t+50)); echo "$t move 500 640"; t=$((t+50)); echo "$t up"; t=$((t+400)); echo "$t shot $O/s$k.ppm"; k=$((k+1))
	t=$((t+100)); echo "$t move 204 20"; t=$((t+400)); echo "$t shot $O/s$k.ppm"; k=$((k+1))
	echo "$((t+500)) quit"
	} > $O/script
	HH_SCALE=2 HH_NO_GRAB=1 $HH $O/sock /usr/share/fonts/inter $O/script 2880 1800 > $O/hh.log 2>&1 &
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
run inc
run full VTERMINAL_FULL=1
n=$(ls $T/inc/s*.ppm 2>/dev/null | wc -l)
[ "$n" = 15 ] && [ "$(ls $T/full/s*.ppm | wc -l)" = 15 ] && ok "15 screenshots each way" || bad "screenshots: $n and $(ls $T/full/s*.ppm 2>/dev/null | wc -l) of 15"
python3 -I - $T <<'P'
import sys
d = sys.argv[1]
def rd(p):
    with open(p, "rb") as f: return f.read()
same = [k for k in range(15) if rd(f"{d}/inc/s{k}.ppm") == rd(f"{d}/full/s{k}.ppm")]
moved = len({rd(f"{d}/inc/s{k}.ppm") for k in range(15)})
print(("ok   " if len(same) == 15 else "FAIL ") + "every screenshot the same to the pixel as drawing everything: %d of 15 (different pictures among them: %d)" % (len(same), moved))
sys.exit(0 if len(same) == 15 and moved >= 10 else 1)
P
[ $? = 0 ] && pass=$((pass+1)) || fail=$((fail+1))
ti=$(cat $T/inc/ticks); tf=$(cat $T/full/ticks)
[ "$ti" -le $((tf / 3)) ] && ok "processor time while scrolling: $ti ticks, drawing everything $tf (at most a third)" || bad "processor time while scrolling: $ti ticks, drawing everything $tf"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
