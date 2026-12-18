#!/bin/sh
# Probe real ribbon and Settings navigation at small sizes. All app state is private.
set -eu
B=${B:-$HOME/vwork/plain}
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /tmp/voidix-tasks.XXXXXX)
echo "Task pictures in $T"
for app in writer spreadsheet database settings; do
	d=$T/$app
	mkdir -p "$d/sock" "$d/home" "$d/root" "$d/look"
	printf 'palette 4\nanim off\n' > "$d/look/look"
	set --
	ty=24
	case $app in
	writer) width=600; height=420; tx=444; ax=330; ay=65 ;;
	spreadsheet) width=640; height=420; tx=444; ax=70; ay=80 ;;
	database) width=880; height=520; tx=380; ax=292; ay=80 ;;
	settings) width=780; height=540; tx=80; ty=364; ax=80; ay=406; set -- --page 4 ;;
	esac
	: > "$d/script"
	if [ "$app" != settings ]; then
		cat >> "$d/script" <<SCRIPT
240 move 4 330
320 shot $d/before.ppm
395 click 318 24
545 shot $d/folded.ppm
610 click 318 24
SCRIPT
	fi
	cat >> "$d/script" <<SCRIPT
660 move 4 330
800 shot $d/start.ppm
950 click $tx $ty
1100 move 4 330
1250 shot $d/tab.ppm
1400 click $ax $ay
1580 move 4 330
1850 shot $d/action.ppm
1950 info
SCRIPT
	if [ "$app" = spreadsheet ]; then
		cat >> "$d/script" <<SCRIPT
2070 key 1
2200 type april
2400 key 28
2510 type may
2610 key 28
2750 type april
2920 key 28
3050 chord 29 33
3200 type april
3500 key 28
3700 shot $d/first.ppm
3840 key 28
4080 shot $d/next.ppm
4200 chord 42 28
4450 shot $d/back.ppm
4600 quit
SCRIPT
	else
		echo '2050 quit' >> "$d/script"
	fi
	HH_OPENMAX=1 HH_LOOK=$d/look VCOMP_APPS_DIR="$R/desktop/apps" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" "$width" "$height" > "$d/hh.log" 2>&1 &
	hp=$!
	for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
	(cd "$d/home" && exec env -i PATH=/usr/bin:/bin HOME="$d/home" VSETTINGS_ROOT="$d/root" VSETTINGS_POWER="$d/none" VSETTINGS_WIFI="$d/none" VFILES_ROOT="$d/root" VWIN_LOOK_DIR="$d/look" VSHEET_HOME="$d/home" VSHEET_ROOT="$d/root" VBASE_HOME="$d/home" VBASE_ROOT="$d/root" VWRITER_HOME="$d/home" VWRITER_ROOT="$d/root" XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 timeout 6 "$B/desktop/vapps/v$app" "$@") > "$d/app.log" 2>&1 &
	ap=$!
	wait "$hp"
	wait "$ap" || true
	grep -q 'mapped=1' "$d/hh.log"
	python3 -I - "$d" "$width" "$app" <<'PY'
import sys
from pathlib import Path
d, w, app = Path(sys.argv[1]), int(sys.argv[2]), sys.argv[3]
def pixels(name):
    data = (d / (name+'.ppm')).read_bytes().split(b'\n',3)[3]
    return [data[i:i+3] for i in range(0,len(data),3)]
a,b,c = map(pixels, ('start','tab','action'))
def diff(x,y,start,end):
    return sum(i != j for i,j in zip(x[start*w:end*w],y[start*w:end*w]))
if app!='settings':
    before, folded = map(pixels, ('before','folded'))
    # The content at the top of the workspace moves up by the two command rows.
    assert before[120*w:170*w] == folded[48*w:98*w], app+' ribbon did not fold'
    assert diff(a,before,49,119)==0, app+' ribbon did not reopen'
assert diff(a,b,49,119)>500, app+' task did not change'
if app=='writer':
    assert diff(b,c,49,119)>1200, 'Heading 1 not applied'
elif app=='database':
    assert diff(b,c,220,510)>10000, 'Design view did not open'
elif app=='spreadsheet':
    first,second,back = map(pixels, ('first','next','back'))
    def address(pic):
        return [pic[y*w+10:y*w+100] for y in range(126,152)]
    assert address(first)==address(back) and address(first)!=address(second), 'Find navigation failed'
    assert diff(b,c,185,410)>10000, 'Insert function did not open'
else:
    assert diff(b,c,115,510)>10000, 'Windows task did not open'
print(app+' task OK')
PY
done
