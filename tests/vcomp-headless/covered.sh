#!/bin/sh
# (battery look, 2026-12-06; maintainer chose "Non-Voidix apps") A window that other windows hide completely is told it is
# "suspended" (xdg-shell 6) after 0.4 s, and once it has acknowledged that, it gets no frame callbacks until a part of it
# shows again (srv_covered_tick, desktop/vcomp/srv.c). The app here is vtestwin --anim-on: it moves a box on every frame
# callback and prints FRAMES N every 10 frames.
#   1: a second window on top of it but not over all of it: it goes on; maximised: suspended, frames stop; restored
#      (Super+Down): no longer suspended, frames go on.
#   2: two windows snapped left and right hide it between them: suspended, frames stop.
#   3: a maximised window with an alpha channel and no opaque region: hidden all the same (vcomp paints the window's body
#      behind its picture).
#   4: a maximised window that draws its own top row ("titlebar = app", no frame or body from vcomp) with an alpha channel:
#      with no opaque region what is under it may show, so it goes on; with an opaque region over all of it, hidden.
# The app files of 4 are put over /usr/share/apps in a mount namespace of the test's own (read-only /usr on Voidix).
# Usage: B=~/vwork/plain sh tests/vcomp-headless/covered.sh   (after bd.sh plain and bhh.sh plain)
if [ -z "$COVERED_NS" ]; then
	A=/tmp/claude-0/covered-apps; rm -rf $A; mkdir -p $A; chmod 755 $A
	printf 'name = Glass\ntitlebar = app\n' > $A/glass.app
	exec env COVERED_NS=1 unshare -m sh -c "mount --bind $A /usr/share/apps && exec sh $0"
fi
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
T=/tmp/claude-0/covered; rm -rf $T; mkdir -p $T/sock $T/cg/apps
chmod a+x /tmp/claude-0; chmod 777 $T $T/sock; chmod -R 777 $T/cg
: > $T/uids; : > $T/bg; : > $T/playing
cp $TW $T/vtestwin && chmod 755 $T/vtestwin && TW=$T/vtestwin           # (the app's user may not reach the build folder)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
asuser() { # UID COMMAND...: setpriv where there is one; Voidix has only coreutils' chroot
	if command -v setpriv > /dev/null 2>&1; then u=$1; shift; setpriv --reuid $u --regid $u --clear-groups "$@"
	else u=$1; shift; chroot --userspec=$u:$u --groups=$u / "$@"; fi
}
win() { # NAME LOG OPTIONS...
	n=$1; l=$2; shift 2
	asuser 20002 env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $TW win $n 600 400 2a6a8a --secs 12 --title $n "$@" > $l 2>&1 &
}
hhrun() { # SCRIPT-FILE
	rm -f $T/sock/wayland-0*
	VCOMP_APPS_CGROUP=$T/cg/apps VCOMP_APPS_UIDS=$T/uids VCOMP_BACKGROUND=$T/bg VCOMP_PLAYING=$T/playing HH_SCALE=2 \
	ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $1 2880 1800 > $1.log 2>&1 &
	HP=$!
	for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
	chmod 777 $T/sock/wayland-0
}
frames() { grep -a "FRAMES" $1 | tail -1 | awk '{print $NF}'; }
grows() { # WHAT LOG: the FRAMES count grows over 0.6 s
	a=$(frames $2); sleep 0.6; b=$(frames $2)
	[ -n "$b" ] && [ "${a:-0}" -lt "$b" ] && ok "$1: frames go on ($a -> $b)" || bad "$1: frames stood still ($a -> $b)"
}
still() { # WHAT LOG: the FRAMES count stands still over 0.6 s
	a=$(frames $2); sleep 0.6; b=$(frames $2)
	[ -n "$a" ] && [ "$a" = "$b" ] && ok "$1: no frames ($a -> $b)" || bad "$1: frames went on ($a -> $b)"
}
susp() { grep -a "configure" $1 | tail -1 | grep -q "suspended"; }

# ---- 1: covered by a maximised window, then uncovered ---------------------------------------------------------------------
printf '2600 info\n3000 chord 125 103\n4900 info\n5600 chord 125 108\n6500 info\n9000 quit\n' > $T/s1
hhrun $T/s1; sleep 0.3
win under $T/u1.log --anim-on; sleep 0.7
win top $T/t1.log; sleep 1.2                                            # (1.2 s after hh started... 2.2 s)
grows "1: partly under another window" $T/u1.log
susp $T/u1.log && bad "1: partly under: told it is suspended" || ok "1: partly under: not suspended"
sleep 1.6                                                               # 4.4 s: maximised at 3.0, told by about 3.7
susp $T/u1.log && ok "1: under a maximised window: told it is suspended" || bad "1: under a maximised window: not told ($(grep -a configure $T/u1.log | tail -1))"
still "1: under a maximised window" $T/u1.log
sleep 1.4                                                               # 6.4 s: restored at 5.6
susp $T/u1.log && bad "1: restored: still suspended" || ok "1: restored: no longer suspended"
grows "1: restored" $T/u1.log
wait $HP; wait
grep -a -q "window 'under' .*covered=2" $T/s1.log && ok "1: hh shows it hidden and quiet (covered=2)" || bad "1: hh never showed covered=2"
grep -a "frame watch" $T/s1.log | head -2

# ---- 2: hidden between two snapped windows --------------------------------------------------------------------------------
printf '1500 chord 125 105\n2600 chord 125 106\n4300 info\n7000 quit\n' > $T/s2
hhrun $T/s2; sleep 0.3
win under $T/u2.log --anim-on; sleep 0.7
win left $T/l2.log; sleep 1.2                                           # 2.2 s: left one snapped at 1.5
win right $T/r2.log; sleep 1.6                                          # 4.1 s: right one snapped at 2.6
grep -a -q "window 'under' .*covered=2" $T/s2.log; sleep 0.3
susp $T/u2.log && ok "2: between two snapped windows: told it is suspended" || bad "2: between two snapped windows: not told"
still "2: between two snapped windows" $T/u2.log
wait $HP; wait

# ---- 3 and 4: under maximised windows with an alpha channel -----------------------------------------------------------------
run3() { # NAME LOG-TAG OPTIONS...: the top window, maximised at 2.6 s
	n=$1; g=$2; shift 2
	printf '2600 chord 125 103\n4300 info\n6000 quit\n' > $T/s$g
	hhrun $T/s$g; sleep 0.3
	win under $T/u$g.log --anim-on; sleep 0.7
	win $n $T/g$g.log --argb "$@"; sleep 3.0                         # 4.0 s
}
run3 glass 3 --opaque none
susp $T/u3.log && ok "3: under a see-through window with our frame: told it is suspended" || bad "3: under a see-through window with our frame: not told"
still "3: under a see-through window with our frame" $T/u3.log
wait $HP; wait
run3 glass 4a --opaque none --app-id glass
susp $T/u4a.log && bad "4: under a see-through window of its own top row: told it is suspended" || ok "4: under a see-through window of its own top row: not suspended"
grows "4: under a see-through window of its own top row" $T/u4a.log
wait $HP; wait
run3 glass 4b --opaque all --app-id glass
susp $T/u4b.log && ok "4: under its own-top-row window, solid: told it is suspended" || bad "4: under its own-top-row window, solid: not told"
still "4: under its own-top-row window, solid" $T/u4b.log
wait $HP; wait

echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
