#!/bin/sh
# Launch the ten native apps with a private home, display and settings.
# Save the app pixels. No live compositor or hardware input.
set -eu
B=${B:-$HOME/vwork/plain}
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/desktop-look.XXXXXX)
echo "Desktop pictures in $T"
for app in settings files activity writer spreadsheet database terminal snip image pdf; do
	d=$T/$app
	height=900
	mkdir -p "$d/sock" "$d/home" "$d/root" "$d/look"
	printf 'palette 4\nanim scale\nspeed slow\n' > "$d/look/look"
	set --
	if [ "$app" = settings ]; then
		height=540
		set -- --page 4
		printf '800 move 710 300\n1100 shot %s/start.ppm\n1200 finger -16\n1260 shot %s/stretch.ppm\n2050 shot %s/back.ppm\n' "$d" "$d" "$d" > "$d/script"
	else
		: > "$d/script"
	fi
	if [ "$app" = image ]; then set -- "$R/desktop/wallpapers/night.png"; fi
	printf '2200 info\n2250 shot %s/app.ppm\n' "$d" >> "$d/script"
	if [ "$app" = snip ]; then
		printf '2400 click 560 160\n3050 down 300 200\n3200 move 700 450\n3400 shot %s/drag.ppm\n3500 up\n4200 quit\n' "$d" >> "$d/script"
	else
		echo '2350 quit' >> "$d/script"
	fi
	HH_OPENMAX=1 HH_LOOK=$d/look VCOMP_APPS_DIR="$R/desktop/apps" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" 1440 "$height" >"$d/hh.log" 2>&1 &
	hp=$!
	for i in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
	(cd "$d/home" && exec env -i PATH=/usr/bin:/bin HOME="$d/home" VSETTINGS_ROOT="$d/root" VSETTINGS_POWER="$d/none" VSETTINGS_WIFI="$d/none" VFILES_ROOT="$d/root" VWIN_LOOK_DIR="$d/look" XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 timeout 7 "$B/desktop/vapps/v$app" "$@") >"$d/app.log" 2>&1 &
	ap=$!
	wait "$hp"
	wait "$ap" || true
	grep -q 'mapped=1' "$d/hh.log" && test -s "$d/app.ppm" || { echo "$app failed"; exit 1; }
	echo "$app opened"
done
cd "$T/settings"
! cmp -s start.ppm stretch.ppm || { echo 'no stretch'; exit 1; }
cmp start.ppm back.ppm
echo "Personalisation returned to its exact starting position"
cd "$T/snip"
python3 -I - <<'PYCODE'
from pathlib import Path
import struct
png = Path("home/Gallery/Pictures/Screenshots/Screenshot 1.png").read_bytes()
assert struct.unpack(">II", png[16:24]) == (400, 250)
data = Path("drag.ppm").read_bytes().split(b"\n", 3)[3]
def pixel(x, y):
    i = 3 * (y * 1440 + x)
    return data[i:i+3]
assert pixel(100, 100) == bytes([30]*3) and pixel(400, 300) == bytes([48]*3)
print("Area selection, dimming and PNG dimensions passed")
PYCODE
