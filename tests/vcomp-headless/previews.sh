#!/bin/sh
# (2026-12-06, desktop review items 7 and 8) The pill's live previews when a frame draws only a part of the screen. Since item
# 7 vcomp draws nothing of a picture outside the part being drawn; a preview draws the window's picture shrunk into its card
# (s->xf), far from where the window is, so the card is what must be looked at, not the window (a first version of item 7
# looked at the window: a frame drawing only the preview would have left the window out of its card).
# Two windows of one app (vtestwin, app id testwin, colour 2a5a8a) are open; the pointer rests on the app's button in the
# pill, so vshell's preview rises with a card for each. Checked in hh (GPU-texture path, 2880 x 1800 at scale 2):
#   - the preview shows the windows' pictures (their colour below row 1300, where neither window reaches);
#   - "scenecheck" of the band of the screen with the preview and not the windows, and of the whole screen: the part drawn
#     as a frame would is the same as the whole screen drawn there.
# The places come from vshell's layout of the time (the app's button at 728,853 logical, the windows at 480,322 and 520,362,
# 480 x 280): the first check fails if the preview does not open there.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/previews.sh   (after bd.sh plain and bhh.sh plain; vtestwin from test-progs)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
HERE=$(cd "$(dirname "$0")" && pwd)
D=$(mktemp -d /tmp/claude-0/previews.XXXXXX); mkdir -p $D/socks $D/state $D/sys $D/apps $D/run
printf '4500 move 747 872\n6000 rshot %s/r.ppm\n6100 scenecheck 0 1300 2880 390\n6200 scenecheck 0 0 2880 1800\n6500 quit\n' $D > $D/s
python3 -I "$HERE/../settings/fakes.py" $D/socks > $D/fakes.log 2>&1 &
FP=$!
sleep 0.4
HH_GPU_TEX=1 HH_SCALE=2 $HH $D /usr/share/fonts/inter $D/s 2880 1800 > $D/hh.log 2>&1 &
HP=$!
sleep 0.8
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
	--apps $D/apps --state $D/state --run $D/run --sys $D/sys --power $D/socks/power > $D/vshell.log 2>&1 &
SP=$!
sleep 1.5
for k in 1 2; do
	env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 $TW win test 480 280 2a5a8a --secs 9 --app-id testwin \
		--title "Test window $k" > $D/tw$k.log 2>&1 &
	sleep 0.3
done
wait $HP
kill $SP $FP 2>/dev/null; wait 2>/dev/null

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
n=$(python3 -I - $D/r.ppm <<'PY'
import sys
f = open(sys.argv[1], 'rb').read()
parts, i = [], 0
while len(parts) < 4:
    while f[i:i + 1].isspace(): i += 1
    j = i
    while not f[j:j + 1].isspace(): j += 1
    parts.append(f[i:j]); i = j
w, h, px = int(parts[1]), int(parts[2]), f[i + 1:]
print(sum(1 for y in range(1300, h) for x in range(w) if px[(y * w + x) * 3:(y * w + x) * 3 + 3] == b'\x2a\x5a\x8a'))
PY
)
[ "${n:-0}" -gt 1000 ] && ok "the preview shows the windows' pictures ($n pixels of their colour where the windows are not)" || bad "no preview with the windows' pictures below row 1300 ($n pixels)"
grep -q '^hh: scenecheck 0 1300 2880 390: .* 0 pixels differ$' $D/hh.log && ok "the band with the preview drawn as a part: the same as the whole screen there" || bad "the preview's band: $(grep '^hh: scenecheck 0 1300' $D/hh.log)"
grep -q '^hh: scenecheck 0 0 2880 1800: .* 0 pixels differ$' $D/hh.log && ok "the whole screen drawn as a part: the same" || bad "the whole screen: $(grep '^hh: scenecheck 0 0 ' $D/hh.log)"
echo "previews: $pass passed, $fail failed (files in $D)"
[ "$fail" = 0 ]
