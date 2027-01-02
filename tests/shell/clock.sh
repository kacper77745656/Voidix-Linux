#!/bin/sh
# (review 2026-11) The clock in the pill moves on by itself: since the review the shell sleeps until the next full minute of
# the wall clock (a timer on the real-time clock) instead of waking every second or so. Two screenshots 61 seconds apart must
# show a different time. (The first version of that timer read the time with time(), which in the first milliseconds of a
# minute can still give the old one: the pill stayed a minute behind. This test found it.)
# (2026-12-06) Runs on Voidix: no test root (chroot) and no PIL any more, the programs from the build folder as in
# tests/vcomp-headless/gpu-path.sh. It runs on hh's GPU-texture path (HH_GPU_TEX), as on the laptop: since desktop review item
# 6 the bar sends only the tiles of 64 x 64 px that changed (vkit/vk_dmg.c), and the screenshot is made from the texture, so
# a part the bar did not send would show the old time. hh's "texpix" says how many pixels the minute's change sent.
# Usage: B=~/vwork/plain sh tests/shell/clock.sh   (after bd.sh plain and bhh.sh plain). Takes 70 seconds.
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}
HERE=$(cd "$(dirname "$0")" && pwd)
D=$(mktemp -d /tmp/claude-0/clock.XXXXXX); mkdir -p $D/socks $D/state $D/sys $D/apps $D/run $D/rec $D/look      # (not the real sound list and look: what the owner does would wake this shell, too)
printf '6000 shot %s/c-0.ppm\n6100 texpix start\n67000 texpix minute\n67100 shot %s/c-1.ppm\n68000 quit\n' $D $D > $D/c.txt
python3 -I "$HERE/../settings/fakes.py" $D/socks > $D/fakes.log 2>&1 &
FP=$!
sleep 0.4
HH_GPU_TEX=1 HH_SCALE=2 $HH $D /usr/share/fonts/inter $D/c.txt 2880 1800 > $D/hh.log 2>&1 &
HP=$!
sleep 1.2
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
	--apps $D/apps --state $D/state --run $D/run --sys $D/sys --power $D/socks/power --recording $D/rec/recording --look $D/look > $D/vshell.log 2>&1 &
SP=$!
sleep 5
a=$(awk '/^voluntary_ctxt/ {print $2}' /proc/$SP/status)
sleep 60
b=$(awk '/^voluntary_ctxt/ {print $2}' /proc/$SP/status)
echo "wakeups $((b - a))" > $D/wake.txt
wait $HP
kill $SP $FP 2>/dev/null; wait 2>/dev/null
python3 -I - $D <<'PY' > $D/pictures.txt 2>&1
import sys
def ppm(path):
    f = open(path, 'rb').read()
    parts, i = [], 0
    while len(parts) < 4:                       # P6, width, height, max (whitespace between)
        while f[i:i + 1].isspace(): i += 1
        j = i
        while not f[j:j + 1].isspace(): j += 1
        parts.append(f[i:j]); i = j
    w, h = int(parts[1]), int(parts[2])
    return w, h, f[i + 1:]
def differs(a, b, x0, y0, x1, y1):
    w = a[0]
    for y in range(y0, y1):
        if a[2][(y * w + x0) * 3:(y * w + x1) * 3] != b[2][(y * w + x0) * 3:(y * w + x1) * 3]: return True
    return False
d = sys.argv[1]
a, b = ppm(d + '/c-0.ppm'), ppm(d + '/c-1.ppm')
print('pill-changed', differs(a, b, 1150, 820, 1440, 900))
print('rest-same', not differs(a, b, 0, 0, 1440, 800))
PY
pass=0; fail=0
ok() { echo "ok   $1"; pass=$((pass + 1)); }
bad() { echo "FAIL $1"; fail=$((fail + 1)); }
grep -q "^pill-changed True" $D/pictures.txt && ok "the time in the pill moved on within a minute" || bad "the time in the pill did not change in 61 seconds ($(head -c 200 $D/pictures.txt))"
grep -q "^rest-same True" $D/pictures.txt && ok "nothing else on the screen changed" || bad "something else changed"
P=$(sed -n 's/^hh: texpix minute //p' $D/hh.log)
# the bar is 2880 px wide at scale 2 and about 90 px high: the whole bar would be some 260000 pixels
[ -n "$P" ] && [ "$P" -gt 0 ] && [ "$P" -le 60000 ] && ok "the minute's change sent $P pixels (only the clock's tiles)" || bad "the minute's change sent '$P' pixels"
W=$(awk '{print $2}' $D/wake.txt)
# without vpower the shell also looks for it again (after 2, 4, 8, 16 and then every 30 seconds): those are counted here too
[ "${W:-999}" -le 12 ] && ok "the shell woke $W times in 60 idle seconds (with vpower missing, which it keeps looking for)" || bad "the shell woke $W times in 60 idle seconds"
echo "clock: $pass passed, $fail failed (files in $D)"
[ $fail = 0 ]
