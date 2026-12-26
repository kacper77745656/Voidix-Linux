#!/bin/sh
# Exercise every destination and scroll the sidebar independently of the content.
set -eu
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/voidix-sidebar.XXXXXX)
echo "Pictures in $T"
for width in 1036 640; do
	d=$T/$width
	mkdir -p "$d/sock" "$d/home" "$d/root" "$d/look"
	printf 'palette 4\nanim off\nmaxgap 0\n' > "$d/look/look"
	mkdir -p "$d/root/usr/share/apps"
	mkdir -p "$d/root/usr/share/voidix/wallpapers"
	cp /usr/share/voidix/wallpapers/*.thumb "$d/root/usr/share/voidix/wallpapers/"
	printf 'name = Notes\ncommand = /usr/bin/true\n' > "$d/root/usr/share/apps/notes.app"
	height=640
	if [ "$width" = 640 ]; then height=420; fi
	t=400
	echo "300 move 5 5" > "$d/script"
	for y in 145 185 225 303 343 383 423 501 541 581 621; do
		cy=$y
		if [ "$width" = 640 ] && [ "$y" -ge 423 ]; then
			if [ "$y" = 423 ]; then
				echo "$t move 90 220" >> "$d/script"
				echo "$((t+50)) finger 200" >> "$d/script"
				t=$((t+350))
			fi
			cy=$((y-230))
		fi
		cat >> "$d/script" <<SCRIPT
$t click 90 $cy
$((t+80)) move 5 5
$((t+180)) shot $d/$y.ppm
SCRIPT
		t=$((t+250))
		if [ "$width" = 640 ] && [ "$y" = 343 ]; then
			cat >> "$d/script" <<SCRIPT
$t click 532 138
$((t+80)) move 5 5
$((t+180)) shot $d/custom.ppm
$((t+260)) click 532 138
SCRIPT
			t=$((t+400))
		fi
	done
	cat >> "$d/script" <<SCRIPT
$t click 60 71
$((t+140)) type brightness
$((t+320)) key 28
$((t+550)) shot $d/search.ppm
$((t+650)) info
$((t+800)) quit
SCRIPT
	# Provide display levels without talking to the laptop's power service.
	python3 -I - "$d/power" <<'POWER' &
import socket, sys
with socket.socket(socket.AF_UNIX) as sock:
    sock.settimeout(6)
    sock.bind(sys.argv[1])
    sock.listen(1)
    conn, _ = sock.accept()
    with conn:
        conn.settimeout(8)
        conn.sendall(b'brightness 68 100\nvolume 42 0\n')
        while conn.recv(256):
            pass
POWER
	pp=$!
	HH_OPENMAX=1 HH_LOOK="$d/look" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" "$width" "$height" > "$d/hh.log" 2>&1 &
	hp=$!
	for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && [ -S "$d/power" ] && break; sleep 0.05; done
	XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$d/look" HOME="$d/home" \
	VSETTINGS_ROOT="$d/root" VSETTINGS_POWER="$d/power" VSETTINGS_WIFI="$d/none" \
		timeout 7 "$B/desktop/vapps/vsettings" > "$d/app.log" 2>&1 &
	ap=$!
	wait "$hp"
	wait "$ap"
	wait "$pp"
done
python3 -I - "$T" <<'PY'
from pathlib import Path
import sys
for w in (1036,640):
    def image(name):
        return (Path(sys.argv[1])/str(w)/(str(name)+'.ppm')).read_bytes().split(b'\n',3)[3]
    def region(buf,x,y,width,height):
        return b''.join(buf[3*(w*i+x):3*(w*i+x+width)] for i in range(y,y+height))
    titles = set()
    search = region(image(145),15,57,180,32)
    for y in (145,185,225,303,343,383,423,501,541,581,621):
        buf = image(y)
        cy = y-230 if w==640 and y>=423 else y
        assert region(buf,20,cy,1,1)==bytes.fromhex('203047'), (w,y)
        assert region(buf,15,57,180,32)==search, (w,y,'search moved')
        titles.add(region(buf,251 if w==1036 else 233,62,300,36))
    assert len(titles)==11, (w,len(titles))
    assert region(image('search'),20,145,1,1)==bytes.fromhex('203047'), 'destination hidden after search'
    if w==640:
        assert region(image('custom'),497,130,1,1)==bytes.fromhex('39597e'), 'custom editor'
    print(w,'all eleven destinations and pinned search passed')
PY
