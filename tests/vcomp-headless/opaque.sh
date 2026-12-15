#!/bin/sh
# (2026-11-22) A window whose picture has an alpha channel hides what is under it where the app says it is solid
# (wl_surface.set_opaque_region; desktop/vcomp/srv.c srv_cover, rgn_covers). The measuring log of kit m15s showed a
# full-screen Chromium window never skipping the wallpaper under it ("hidden skipped in 0"): its picture is ARGB.
# One test window (vtestwin, 700 x 500, maximised with its M key) per case in a fresh headless compositor (HH_GPU_TEX=1,
# 2880 x 1800, scale 2); hh "cover X Y W H" asks which window hides a part of its left half and a part of its right half:
#   xrgb             no alpha channel                       left: the window, right: the window (as before)
#   argb             alpha channel, no opaque region        left: none,       right: none
#   argb-all         alpha, the whole window opaque         left: the window, right: the window
#   argb-left        alpha, only its left half opaque       left: the window, right: none
#   argb-empty       alpha, an empty opaque region          left: none,       right: none
# and a part at the very top of the screen is like the left half: since the look redesign (2026-12-15) a maximised window
# has no title strip and reaches the top (before, the strip's part was never hidden by the app's picture).
# Usage: sh tests/vcomp-headless/opaque.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-/home/claude/build/work-plain}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=$(mktemp -d /tmp/claude-0/opaque.XXXXXX); mkdir -p $T/sock; chmod 777 $T $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
one() {   # NAME WLTEST-OPTIONS...
	id=$1; shift
	rm -rf $T/sock; mkdir -p $T/sock; chmod 777 $T/sock
	cat > $T/script <<S
1500 click 1400 900
1800 key 50
2600 cover 200 400 600 400
2650 cover 2000 400 600 400
2700 cover 200 20 600 400
3000 quit
S
	HH_GPU_TEX=1 HH_SCALE=2 HH_NO_GRAB=1 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh-$id.log 2>&1 &
	HP=$!
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
	env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 timeout 10 $TW win $id 700 500 336699 --secs 4 --app-id op-$id "$@" > $T/$id.txt 2>&1 &
	wait $HP 2>/dev/null
}
chk() {   # NAME LEFT RIGHT
	l=$(sed -n 's/^hh: cover 200 400 600 400: //p' $T/hh-$1.log); r=$(sed -n 's/^hh: cover 2000 400 600 400: //p' $T/hh-$1.log)
	e=$(sed -n 's/^hh: cover 200 20 600 400: //p' $T/hh-$1.log)
	m=$(grep -c 'wm .*state=maximized' $T/hh-$1.log)
	[ "$m" -ge 1 ] || { bad "$1: the window was not maximised (see $T/hh-$1.log)"; return; }
	[ "$l" = "$2" ] && [ "$r" = "$3" ] && ok "$1: left half $l, right half $r" || bad "$1: left half '$l' (want $2), right half '$r' (want $3)"
	[ "$e" = "$2" ] && ok "$1: a part at the top of the screen: $e" || bad "$1: a part at the top of the screen: '$e' (want $2)"
}
one xrgb;                       chk xrgb op-xrgb op-xrgb
one argb --argb;                chk argb none none
one argb-all --argb --opaque all;    chk argb-all op-argb-all op-argb-all
one argb-left --argb --opaque left;  chk argb-left op-argb-left none
one argb-empty --argb --opaque none; chk argb-empty none none
grep -l 'ERROR: \|runtime error' $T/hh-*.log 2>/dev/null && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
