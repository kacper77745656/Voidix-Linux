#!/bin/sh
# Check real Screen Recorder buffers (the Screenshot page), including the minimum size and a custom accent.
set -eu
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/voidix-snip-layout.XXXXXX)
echo "Pictures in $T"
for scale in 1 2; do
	d=$T/$scale
	mkdir -p "$d/sock" "$d/home" "$d/look"
	printf 'palette 4\nanim off\naccent 7d5bd6\n' > "$d/look/look"
	cat > "$d/script" <<SCRIPT
350 move 5 5
500 rshot $d/start.ppm
650 click 701 541
750 move 5 5
900 rshot $d/delay.ppm
1050 down 1011 630
1150 move 869 630
1250 up 869 630
1350 move 5 5
1500 info
1550 rshot $d/small.ppm
1750 quit
SCRIPT
	HH_GPU_TEX=1 HH_SCALE=$scale HH_LOOK="$d/look" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" \
		$((1440*scale)) $((900*scale)) > "$d/hh.log" 2>&1 &
	hp=$!
	for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
	XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$d/look" HOME="$d/home" \
		timeout 5 "$B/desktop/vapps/vsnip" > "$d/app.log" 2>&1 &
	ap=$!
	wait "$hp"
	wait "$ap"
	grep -q 'shown as 440x360' "$d/hh.log"
	python3 -I - "$d" "$scale" <<'PY'
from pathlib import Path
import sys
s = int(sys.argv[2])
for name, width, selected in [('start',582,0), ('delay',582,1), ('small',440,1)]:
    data = (Path(sys.argv[1]) / (name+'.ppm')).read_bytes().split(b'\n',3)[3]
    def pixel(x,y):
        i = ((270*s+y)*1440*s + 429*s+x)*3
        return data[i:i+3]
    # The two outlines and all four corners must mirror exactly above the icons.
    for y in range(14*s):
        for x in range(25*s):
            corners = {pixel(i,j) for i in (21*s+x,(width-21)*s-1-x)
                       for j in (129*s+y,233*s-1-y)}
            assert len(corners)==1, (name,x,y)
    assert pixel(60*s,129*s) != pixel(60*s,130*s)
    x = (85 + (width-106)*selected//4 + 19)*s
    rows = [y for y in range(253*s,289*s) if pixel(x,y)==bytes.fromhex('7d5bd6')]
    assert rows == list(range(256*s,286*s)), (name,rows)
print('Screen Recorder layout passed at',s,'x')
PY
done
