#!/bin/sh
# (2026-11-22) Activity scrolls its list without drawing it all again (desktop/vapps/activity.c scroll_only): the rows
# already in the picture are moved (memmove, and voidix_scroll_v1 for the compositor's copy), and only the rows that came
# in, the rows around the pointer and the scroll bar are drawn again. maintainer measuring log (kit m15s): scrolling Activity
# cost about 90 % of a processor core and up to 100 pictures a second. Also: shapes that fully cover a pixel no longer
# blend it (vk_blend), and text wholly outside the picture being drawn is not shaped (vui_text).
# Activity with 60 services (sleep processes in a made-up vinit status file) in the headless compositor (HH_GPU_TEX=1,
# 2880 x 1800, scale 2), the numbers sampled once (VACTIVITY_INTERVAL_MS: no new sample during the run):
#   check    VACTIVITY_CHECK=1: after every scroll-only picture Activity draws the whole window again into a picture of its
#            own and compares: every one must be the same to the pixel, and there must be many of them (touchpad steps
#            down and up, small and big, the pointer moved to other rows twice);
#            VACTIVITY_DUMP: after each burst, the picture Activity made is compared with the compositor's copy of it
#            (hh "rshot": the windows drawn by vcomp's own srv_render_window_plain from the textures, the scrolled band in pieces), except the round bottom corners;
#   fast / full   the same scrolling, with and without (VACTIVITY_FULL=1) the scroll-only pictures: Activity's processor
#            time must be at most half (rows sent to the GPU are printed).
# Usage: sh tests/vcomp-headless/activity-scroll.sh   (after bd.sh plain and bhh.sh plain, then bd.sh plain again)
B=${B:-/home/claude/build/work-plain}
HH=${HH:-$B/hh}; VA=${VA:-$B/desktop/vapps/vactivity}
T=$(mktemp -d /tmp/claude-0/actscroll.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
: > $T/status
i=0; while [ $i -lt 60 ]; do sleep 120 & echo "service$i running $!" >> $T/status; i=$((i+1)); done
SLEEPS=$(awk '{print $3}' $T/status)
# The bursts: touchpad steps (hh "finger V": five steps of V), 12 per burst, 16 ms apart; then a pause of 600 ms in which
# the pictures are compared. Times in ms after hh starts.
BURSTS="8 5 3 -4 9 -10 1 7 -6 4 -2 -9"
script() {   # FILE WITH-SHOTS
	{
	echo "2400 info"
	echo "2500 move 800 640"
	echo "2900 texrows start"
	t=3000; k=0
	for d in $BURSTS; do
		i=0; while [ $i -lt 12 ]; do echo "$t finger $d"; t=$((t+16)); i=$((i+1)); done
		[ $k = 5 ] && { echo "$t move 600 520"; }               # the pointer to another row (logical px)
		[ $k = 8 ] && { echo "$t move 900 720"; }
		t=$((t+300)); [ "$2" = 1 ] && echo "$t rshot $(dirname $1)/s$k.ppm"; t=$((t+300)); k=$((k+1))
	done
	echo "$t texrows scroll"
	echo "$((t+300)) quit"
	} > $1
}
run() {   # NAME WITH-SHOTS ENV...
	O=$T/$1; W=$2; shift 2; mkdir -p $O/sock
	script $O/script $W
	HH_GPU_TEX=1 HH_SCALE=2 HH_NO_GRAB=1 $HH $O/sock /usr/share/fonts/inter $O/script 2880 1800 > $O/hh.log 2>&1 &
	HP=$!
	t0=$(date +%s%N)
	for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $O/sock/wayland-0 ] && break; sleep 0.1; done
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$O/sock WAYLAND_DISPLAY=wayland-0 VACTIVITY_STATUS=$T/status VACTIVITY_APPS_CGROUP=$T \
		VACTIVITY_INTERVAL_MS=600000 "$@" $VA > $O/va.log 2>&1 &
	VP=$!                                         # (env -i runs Activity in its own place: this is Activity)
	sleep 2.5
	a=$(awk '{print $14+$15}' /proc/$VP/stat)
	if [ "$W" = 1 ]; then          # copy Activity's picture in the middle of each pause (between its shot's time +-100 ms)
		t=3000; k=0
		for d in $BURSTS; do
			t=$((t + 12 * 16 + 300))
			now=$(( ($(date +%s%N) - t0) / 1000000 )); [ $t -gt $now ] && sleep $(awk "BEGIN{print ($t - $now) / 1000}")
			cp $O/app.ppm $O/a$k.ppm 2>/dev/null
			t=$((t+300)); k=$((k+1))
		done
	fi
	end=$((3000 + 12 * (12 * 16 + 600) - 100))          # just before the end of the scrolling (Activity ends with hh)
	now=$(( ($(date +%s%N) - t0) / 1000000 )); [ $end -gt $now ] && sleep $(awk "BEGIN{print ($end - $now) / 1000}")
	b=$(awk '{print $14+$15}' /proc/$VP/stat 2>/dev/null)
	wait $HP
	kill $VP 2>/dev/null
	echo $((b - a)) > $O/ticks
}
run check 1 VACTIVITY_CHECK=1 VACTIVITY_DUMP=$T/check/app.ppm
run fast 0
run full 0 VACTIVITY_FULL=1
kill $SLEEPS 2>/dev/null
n=$(grep -c "^activity check:" $T/check/va.log); nz=$(grep "^activity check:" $T/check/va.log | grep -vc ": 0 rows differ")
[ "$n" -ge 40 ] && [ "$nz" = 0 ] && ok "every scroll-only picture is the same to the pixel as the whole window drawn again ($n pictures)" \
	|| bad "scroll-only pictures: $n, $nz of them differ ($(grep '^activity check:' $T/check/va.log | grep -v ': 0 rows differ' | head -1))"
python3 -I - $T/check <<'P'
import sys
d = sys.argv[1]
def ppm(p):
    try:
        b = open(p, "rb").read()
    except OSError:
        return None
    vals, i = [], 0
    while len(vals) < 4:                       # P6, width, height, 255, then exactly one white space before the pixels
        while b[i:i + 1].isspace(): i += 1
        j = i
        while not b[j:j + 1].isspace(): j += 1
        vals.append(b[i:j]); i = j
    return int(vals[1]), int(vals[2]), b[i + 1:]
win = None
for l in open(d + "/hh.log"):
    if "window 'Activity'" in l and " at " in l:
        x, y = l.rsplit(" at ", 1)[1].split()[0].split(",")
        win = (int(x) * 2, int(y) * 2)
good = 0
bad = []
seen = set()
for k in range(12):
    a, s = ppm(f"{d}/a{k}.ppm"), ppm(f"{d}/s{k}.ppm")
    if not a or not s or not win:
        bad.append(f"{k}: missing"); continue
    aw, ah, ap = a; sw, sh, sp = s
    seen.add(ap)
    diff = 0
    for y in range(ah):
        # left out: the four round corners (10 px at scale 2) and, since the look redesign (2026-12-15), the window
        # buttons vcomp draws over the top left (LOOK_DOTS_W 82 x 32 px)
        if y < 20 or y >= ah - 20: parts = ((164, aw - 20),) if y < 64 else ((20, aw - 20),)
        elif y < 64: parts = ((164, aw),)
        else: parts = ((0, aw),)
        for part in parts:
            o = (y * aw + part[0]) * 3
            so = ((win[1] + y) * sw + win[0] + part[0]) * 3
            n = (part[1] - part[0]) * 3
            if ap[o:o + n] != sp[so:so + n]:
                diff += 1
    if diff == 0: good += 1
    else: bad.append(f"{k}: {diff} rows")
ok = good == 12 and len(seen) >= 8
print(("ok   " if ok else "FAIL ") + "the compositor's copy (scrolled on the GPU) is the same as Activity's picture after each of the 12 bursts: %d of 12 (%d different pictures)%s" % (good, len(seen), "" if good == 12 else " (" + ", ".join(bad) + ")"))
sys.exit(0 if ok else 1)
P
[ $? = 0 ] && pass=$((pass+1)) || fail=$((fail+1))
tf=$(cat $T/fast/ticks); tu=$(cat $T/full/ticks)
[ "$tf" -le $((tu / 2)) ] && ok "Activity's processor time while scrolling: $tf ticks, drawing everything $tu (at most half)" || bad "processor time while scrolling: $tf ticks, drawing everything $tu"
echo "     (rows sent to the GPU while scrolling: $(sed -n 's/^hh: texrows scroll //p' $T/fast/hh.log), drawing everything $(sed -n 's/^hh: texrows scroll //p' $T/full/hh.log))"
grep -l "Sanitizer\|runtime error" $T/*/va.log $T/*/hh.log 2>/dev/null && bad "sanitizer reports" || ok "no sanitizer reports"
if [ $fail = 0 ]; then find "${T:?}" -name '*.ppm' -delete; fi
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
