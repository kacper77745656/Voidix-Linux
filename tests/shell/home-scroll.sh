#!/bin/sh
# Real Home in hh. Five finger samples per gesture, one notch per wheel event. The stretch shows 90 to 120 ms after a gesture starts.
set -eu
B=${B:-$HOME/vwork/plain}
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/home-scroll.XXXXXX)
echo "Home pictures in $T"
mkdir "$T/sock" "$T/run" "$T/state" "$T/sys" "$T/look"
printf 'palette 3\nstyle bar\napps left\nsize 72\nanim flow\nspeed slow\n' > "$T/look/look"
cat > "$T/script" <<SCRIPT
900 click 40 864
1800 move 110 480
1950 shot $T/start.ppm
2000 finger -18
2160 shot $T/stretch.ppm
2900 shot $T/back.ppm
3000 finger 3
3200 shot $T/partial.ppm
3300 finger 5
3500 shot $T/row.ppm
3600 wheel -1
3800 shot $T/wheel.ppm
3900 key 107
4100 shot $T/end.ppm
4200 finger 18
4360 shot $T/bottom.ppm
5100 shot $T/rest.ppm
5200 key 102
5400 shot $T/top.ppm
5500 quit
SCRIPT
HH_SCALE=2 "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 2880 1800 > "$T/hh.log" 2>&1 &
hp=$!
for i in 1 2 3 4 5 6 7 8 9 10; do
	[ -S "$T/sock/wayland-0" ] && break
	sleep 0.05
done
env -i PATH=/usr/bin XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 "$B/desktop/vshell/vshell" \
	--test --fonts /usr/share/fonts/inter --apps "$R/desktop/apps" --state "$T/state" --run "$T/run" \
	--sys "$T/sys" --power "$T/nopower" --look "$T/look" > "$T/vshell.log" 2>&1 &
vp=$!
wait "$hp"
wait "$vp" || true
python3 -I - "$T" <<'PY'
from pathlib import Path
import sys
def crop(name, start=395, end=715):
    data = (Path(sys.argv[1]) / (name + '.ppm')).read_bytes().split(b'\n', 3)[3]
    return b''.join(data[(2880*y+12)*3:(2880*y+372)*3] for y in range(start, end))
assert crop('stretch') != crop('start') == crop('back'), 'top rebound'
assert crop('partial') not in (crop('start'), crop('row')), 'partial rows'
assert crop('wheel') == crop('start') != crop('row'), 'one wheel notch'
assert crop('bottom') != crop('end') == crop('rest'), 'bottom rebound'
assert crop('top') != crop('end'), 'keyboard navigation'
for name in ['stretch', 'partial', 'bottom']:
    assert crop(name, 325, 395) == crop('start', 325, 395), 'search moved'
    assert crop(name, 715, 815) == crop('start', 715, 815), 'footer moved'
print('Home scroll OK')
PY
