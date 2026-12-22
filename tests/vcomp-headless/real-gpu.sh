#!/bin/sh
# (2026-12-22) Nothing stays on the screen that should have been repainted: shadows, blur, moving, overlapping, minimised and
# closing windows, menus. The real drawing code on the computer's GPU (gpu_real.c, HG_CHECK): each frame is drawn as vcomp
# does, only where something changed, and compared with the whole screen drawn again, to the pixel; in every animation style.
# Usage: sh tests/vcomp-headless/real-gpu.sh   (B = the build folder, after bd.sh and bhg.sh; exit 77 without a GPU;
# SHOTS = a folder for pictures of the scene)
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/real-gpu.XXXXXX)
trap 'rm -rf "$T"' EXIT
TW=$B/desktop/vtestwin/vtestwin
fail=0
one() {   # STYLE: two windows, a menu of the shell; focus, drag, resize, snap, maximise, minimise, close
	D=$T/$1; mkdir -p $D/sock $D/look $D/run $D/state $D/sys $D/apps
	printf 'palette 4\nstyle bar\nsize 52\nopacity 92\nanim %s\nspeed normal\ncorners 3\nopenmax 0\n' $1 > $D/look/look
	printf 'name = Files\ncommand = /usr/bin/true\nicon = vk:folder\n' > $D/apps/files.app
	cat > $D/script <<S
1500 move 300 200
1600 click 500 180
1900 click 520 420
2100 keydown 125
2140 down 520 420
2180 move 530 410
2220 move 570 380
2260 move 620 330
2300 move 640 250
2340 up
2380 keyup 125
2500 click 320 400
2800 chord 125 105
3200 chord 125 108
3600 chord 125 103
4000 chord 125 108
4400 chord 56 15
4800 chord 125 50
5300 chord 125 108
5700 click 480 604
6200 key 1
6500 keydown 125
6540 down 600 250
6580 move 420 280
6620 move 100 300
6660 move 2 300
6900 up
6940 keyup 125
7300 chord 56 62
7900 quit
S
	[ -n "$SHOTS" ] && { for m in 1750 2050 2335 2700 2900 3400 4600 5150 5600 5850 6100 6800 7200 7360 7800; do echo "$m rshot $SHOTS/$1-$m.ppm"; done; cat $D/script; } | sort -n -s -k1,1 > $D/s2 && mv $D/s2 $D/script
	HG_CHECK=1 HH_LOOK=$D/look HH_GPU_TEX=1 HH_SCALE=2 HH_NO_GRAB=1 $B/hg $D/sock /usr/share/fonts/inter $D/script 2000 1260 > $D/out 2> $D/err &
	HP=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $D/sock/wayland-0 ] && break; sleep 0.1; done
	E="env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0"
	$E $B/desktop/vshell/vshell --test --fonts /usr/share/fonts/inter --apps $D/apps --state $D/state --run $D/run --sys $D/sys --power $D/none --look $D/look > $D/shell.log 2>&1 & A=$!
	$E $TW win one 420 300 2a5a8a --secs 12 > /dev/null 2>&1 & A="$A $!"
	sleep 0.3
	$E $TW win two 420 300 8a5a2a --secs 12 > /dev/null 2>&1 & A="$A $!"
	wait $HP; c=$?
	kill $A 2> /dev/null
	[ $c = 77 ] && { cat $D/err; exit 77; }
	r=$(grep 'frames checked' $D/out); n=$(echo "$r" | awk '{print $2}')
	least=60; [ $1 = off ] && least=12                       # (without animations there are few frames)
	if [ $c = 0 ] && [ "${n:-0}" -ge $least ] && echo "$r" | grep -q ' 0 wrong'; then echo "ok   $1: $r"
	else echo "FAIL $1 (exit $c): $r"; grep 'not repainted' $D/out | head -${LINES_MAX:-4}; fail=1; fi
	return $fail
}
for s in ${STYLES:-flow scale fade off}; do one $s & P="$P $!"; done
for p in $P; do wait $p; c=$?; [ $c = 77 ] && exit 77; [ $c = 0 ] || fail=1; done
exit $fail
