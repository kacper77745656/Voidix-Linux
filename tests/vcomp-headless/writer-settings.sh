#!/bin/sh
# Real apps in a private desktop. Stand in for the Files launch service only.
set -eu
B=${B:-$HOME/vwork/plain}
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/voidix-ws.XXXXXX)
echo "Pictures in $T"
for test in settings writer flow; do
	d=$T/$test
	app=$test
	height=650
	mkdir -p "$d/sock" "$d/home/Documents" "$d/root/run/vinit" "$d/look"
	set --
	if [ "$test" = flow ]; then
		app=writer
		file=$d/home/Documents/long.vxd
		awk 'BEGIN {print "VXD1"; for(i=1;i<=50;i++) print "p 0 115 0 0 0 12 0\nr 0 12 0 line"}' > "$file"
		set -- "$file"
		cat > "$d/script" <<SCRIPT
580 shot $d/start.ppm
740 chord 29 107
1100 shot $d/end.ppm
1200 info
1320 quit
SCRIPT
	elif [ "$app" = settings ]; then
		height=540
		cat > "$d/script" <<SCRIPT
550 chord 29 33
710 type opacity
990 shot $d/results.ppm
1130 key 28
1440 shot $d/jump.ppm
1580 chord 29 33
1740 type animation
1960 key 108
2170 shot $d/selected.ppm
2280 key 28
2550 shot $d/windows.ppm
2710 click 58 65
2900 type wallpaper
3150 click 190 65
3420 shot $d/cleared.ppm
3600 click 60 65
3850 type opacity
4100 click 332 98
4330 move 6 510
4490 shot $d/mouse.ppm
4600 info
4780 quit
SCRIPT
	else
		file=$d/home/Documents/example.vxd
		printf 'VXD1\np 0 115 0 0 0 12 0\n' > "$file"
		set -- "$file"
		python3 -I "$R/tests/writer/sample.py" "$d/home/Documents/example.png"
		python3 -I - "$d" "$B/desktop/vapps/vfiles" <<'PY' > "$d/files.log" 2>&1 &
import os, socket, sys
d, files = sys.argv[1:]
s = socket.socket(socket.AF_UNIX)
s.bind(d+'/root/run/vinit/apps')
s.settimeout(6)
s.listen()
c,_ = s.accept()
line = c.makefile('rb').readline().decode().strip()
assert line.startswith('launch files '+d+'/root/run/vwriter/picture-'),line
c.sendall(b'ok\n')
c.close()
os.execvpe('timeout',['timeout','5',files,'--path',d+'/home/Documents',line.split(' ',2)[2]],
    dict(PATH='/usr/bin:/bin',HOME=d+'/home',VFILES_HOME=d+'/home',VFILES_ROOT=d+'/root',
         VFILES_DEBUG='1',VWIN_LOOK_DIR=d+'/look',XDG_RUNTIME_DIR=d+'/sock',WAYLAND_DISPLAY='wayland-0'))
PY
		fp=$!
		cat > "$d/script" <<SCRIPT
560 click 170 63
780 click 166 114
940 type one
1100 key 15
1240 type two
1420 key 15
1540 type three
1680 key 15
1810 type four
1870 key 103
1930 key 107
2000 type b
2090 key 108
2170 key 28
2310 shot $d/table.ppm
2420 click 500 114
2860 shot $d/picker.ppm
2990 key 108
3130 key 28
3700 shot $d/picture.ppm
3820 chord 29 28
4000 type page
4200 chord 29 31
4500 shot $d/break.ppm
4600 info
4790 quit
SCRIPT
	fi
	HH_OPENMAX=1 HH_NO_GRAB=1 HH_LOOK=$d/look VCOMP_APPS_DIR="$R/desktop/apps" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" 1000 "$height" > "$d/hh.log" 2>&1 &
	hp=$!
	for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
	(cd "$d/home" && exec env -i PATH=/usr/bin:/bin HOME="$d/home" VSETTINGS_ROOT="$d/root" VSETTINGS_POWER="$d/none" VSETTINGS_WIFI="$d/none" VWIN_LOOK_DIR="$d/look" VWRITER_HOME="$d/home" VWRITER_ROOT="$d/root" XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 timeout 7 "$B/desktop/vapps/v$app" "$@") > "$d/app.log" 2>&1 &
	ap=$!
	wait "$hp"
	wait "$ap" || true
	grep -q 'mapped=1' "$d/hh.log"
done
wait "$fp" || true
python3 -I - "$T" <<'PY'
from pathlib import Path
import sys
t = Path(sys.argv[1])
def rect(name,x,y,w,h):
    pixels = (t/(name+'.ppm')).read_bytes().split(b'\n',3)[3]
    return b''.join(pixels[(i*1000+x)*3:(i*1000+x+w)*3] for i in range(y,y+h))
def marker(name):
    col = rect('settings/'+name,243,94,1,446)
    return [i for i in range(446) if col[i*3+2]>120]
opacity, speed = marker('jump'), marker('windows')
assert len(opacity)>=24 and len(speed)>=24 and speed[0]>opacity[0], (opacity,speed)
assert marker('cleared')==speed and marker('mouse')==opacity, 'Clear or click on result failed'
print('Settings mouse and keyboard search, clearing, scrolling to Opacity and Speed OK')
vxd = (t/'writer/home/Documents/example.vxd').read_bytes()
assert vxd.startswith(b'VXD2\nimage 1 160 90 ')
assert vxd.count(b'layout 2 ')==4 and b'twob\n' in vxd and b'four\n' in vxd
assert b'picture 1\n' in vxd and b'layout 0 0 1\n' in vxd
assert rect('writer/picture',195,300,190,210).count(b'\xf7\x51\x04')>=14000
assert rect('writer/break',199,410,200,130).count(b'\xff\xff\xff')==200*110
def status(name):
    return rect('flow/'+name,835,625,63,23)
assert status('start')!=status('end'), 'Ctrl+End did not change page'
print('Table navigation, Files picker, image rendering, VXD2 save and both page breaks OK')
PY
