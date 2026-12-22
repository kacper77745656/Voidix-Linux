#!/bin/sh
# Exercise Settings with a private look directory and the installed Smoke thumbnail.
set -eu
B=${B:-$HOME/vwork/plain}
d=$(mktemp -d /tmp/voidix-bar.XXXXXX)
echo "Pictures in $d"
look=$d/root/var/lib/voidix/look
art=$d/root/usr/share/voidix/wallpapers
mkdir -p "$look" "$art" "$d/sock" "$d/home"
cp /usr/share/voidix/wallpapers/smoke.thumb "$art/"
printf 'palette 4\nanim off\nmaxgap 0\nwallpaper smoke\n' > "$look/look"
cat > "$d/script" <<SCRIPT
400 shot $d/centre.ppm
500 click 376 312
750 shot $d/pills.ppm
850 click 876 312
1100 shot $d/left.ppm
1200 down 914 371
1300 up
1400 down 914 417
1500 up
1600 down 399 463
1700 up
1850 click 959 522
2050 shot $d/hidden.ppm
2150 move 550 278
2350 shot $d/shown.ppm
2450 move 550 219
2650 shot $d/away.ppm
2800 quit
SCRIPT
scale=${HH_SCALE:-1}
HH_SCALE="$scale" HH_OPENMAX=1 HH_LOOK="$look" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" "$((1036*scale))" "$((640*scale))" > "$d/hh.log" 2>&1 &
hp=$!
for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$look" HOME="$d/home" \
VSETTINGS_ROOT="$d/root" VSETTINGS_POWER="$d/none" VSETTINGS_WIFI="$d/none" \
    timeout 6 "$B/desktop/vapps/vsettings" --page 4 > "$d/app.log" 2>&1 &
ap=$!
wait "$hp"
wait "$ap"
python3 -I - "$d" "$look/look" <<'PY'
from pathlib import Path
import sys
saved = Path(sys.argv[2]).read_text().splitlines()
for line in ('style bar','apps left','size 80','icons 160','opacity 0','autohide 1','wallpaper smoke'):
    assert line in saved, line
def region(name,x,y,w,h):
    _, dims, _, buf = (Path(sys.argv[1])/(name+'.ppm')).read_bytes().split(b'\n',3)
    width = int(dims.split()[0])
    # hh draws in logical pixels with the physical framebuffer stride.
    return b''.join(buf[3*(width*i+x):3*(width*i+x+w)] for i in range(y,y+h))
assert len(set(region('centre',310,134,660,75))) > 8, 'wallpaper missing'
def bar(name):
    return region(name,300,222,680,55)
assert len({bar(name) for name in ('centre','pills','left')}) == 3
assert bar('hidden') == bar('away') != bar('shown'), 'hover reveal'
print('Desktop bar layouts, wallpaper, sliders, saved values and auto-hide passed')
PY
