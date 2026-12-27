#!/bin/sh
# Activity (desktop/vapps/activity.c) draws and reads only what it must (2026-11-22; by way of vkit/vk_page since 2026-12-26):
#   check   VWIN_CHECK=2: every picture made while its list scrolls (touchpad steps down and up, small and big, the pointer
#           moved to other rows twice) is compared with the whole window drawn again: the same to the pixel, and in most of
#           them the rows that were there already are moved, not drawn;
#   part / whole   the same scrolling, with and without (VWIN_WHOLE=1) that: at most half the processor time;
#   hidden  with a look at the processes every 0.1 s, minimised: no more looks are taken; brought back: they go on.
# With 60 services (sleep processes in a made-up vinit status file), in the headless compositor (HH_GPU_TEX=1, 2880 x 1800,
# scale 2). Usage: B=BUILD sh tests/vcomp-headless/activity-scroll.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-/home/claude/build/work-plain}
HH=${HH:-$B/hh}; ACT=${ACT:-$B/desktop/vapps/vactivity}
T=$(mktemp -d /tmp/claude-0/actscroll.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
: > $T/status
i=0; while [ $i -lt 60 ]; do sleep 60 & echo "service$i running $!" >> $T/status; i=$((i+1)); done
SLEEPS=$(awk '{print $3}' $T/status)
# The bursts: touchpad steps (hh "finger V": five steps of V), 12 per burst, 16 ms apart. Times in ms after hh starts.
END=$(awk 'BEGIN { t = 2200; n = split("8 5 3 -4 9 -10 1 7 -6 4 -2 -9", d, " ")
	print "2000 move 800 640" > "'$T/scroll'"
	for (k = 1; k <= n; k++) {
		for (i = 0; i < 12; i++) { print t, "finger", d[k] > "'$T/scroll'"; t += 16 }
		if (k == 6) print t, "move 600 520" > "'$T/scroll'"; if (k == 9) print t, "move 900 720" > "'$T/scroll'"
		t += 120
	}
	print t + 400, "quit" > "'$T/scroll'"; print t }')
printf '2500 chord 125 108\n4500 chord 56 15\n6000 quit\n' > $T/hide
run() {   # NAME SCRIPT ENV...: Activity's process is $VP; at MS waits until then
	O=$T/$1; S=$T/$2; shift 2; mkdir -p $O/sock
	HH_GPU_TEX=1 HH_SCALE=2 HH_NO_GRAB=1 $HH $O/sock /usr/share/fonts/inter $S 2880 1800 > $O/hh.log 2>&1 &
	HP=$!; T0=$(date +%s%N)
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $O/sock/wayland-0 ] && break; sleep 0.1; done
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$O/sock WAYLAND_DISPLAY=wayland-0 VACTIVITY_STATUS=$T/status VACTIVITY_APPS_CGROUP=$T "$@" $ACT > $O/va.log 2>&1 &
	VP=$!                                         # (env -i runs Activity in its own place: this is Activity)
}
at() { n=$(( $1 - ($(date +%s%N) - T0) / 1000000 )); [ $n -le 0 ] || sleep $(awk "BEGIN { print $n / 1000 }"); }
ticks() { awk '{ print $14 + $15 }' /proc/$VP/stat; }
scrolling() { run $1 scroll VACTIVITY_INTERVAL_MS=600000 $2; at 1900; a=$(ticks); at $END; echo $(( $(ticks) - a )) > $T/$1.ticks; wait $HP; }
( scrolling check VWIN_CHECK=2 ) &
( scrolling part; scrolling whole VWIN_WHOLE=1 ) &
( run hidden hide VACTIVITY_INTERVAL_MS=100
  at 1300; a=$(ticks); at 2400; b=$(ticks); at 3300; c=$(ticks); at 4400; d=$(ticks); at 4900; e=$(ticks); at 5900; f=$(ticks)
  echo "$((b - a)) $((d - c)) $((f - e))" > $T/hidden.ticks; wait $HP ) &
wait %61 %62 %63 2>/dev/null || wait $(jobs -p | tail -3)
kill $SLEEPS 2>/dev/null
n=$(grep -c '^vwin check: .*moved -*[1-9]' $T/check/va.log); w=$(grep -c WRONG $T/check/va.log)
[ "$n" -ge 40 ] && [ "$w" = 0 ] && ok "every picture is the same to the pixel as the whole window drawn again ($n of them moved their rows)" \
	|| bad "$n pictures moved their rows (at least 40), $w are wrong ($(grep WRONG $T/check/va.log | head -1))"
p=$(cat $T/part.ticks); q=$(cat $T/whole.ticks)
[ "$p" -le $((q / 2)) ] && ok "Activity's processor time while scrolling: $p ticks, drawing everything $q (at most half)" || bad "processor time while scrolling: $p ticks, drawing everything $q"
read a b c < $T/hidden.ticks
[ "$a" -ge 4 ] && [ "$b" -le 1 ] && [ "$c" -ge 4 ] && ok "processor time in a second: $a ticks shown, $b minimised, $c shown again" || bad "processor time in a second: $a ticks shown, $b minimised (at most 1), $c shown again"
grep -l "Sanitizer\|runtime error" $T/*/va.log $T/*/hh.log 2>/dev/null && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
