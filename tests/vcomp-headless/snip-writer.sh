#!/bin/sh
# The compositor keeps Snipping's PNG after its window closes.
set -eu
B=${B:-$HOME/vwork/plain}
d=$(mktemp -d /tmp/voidix-snip-writer.XXXXXX)
echo "Test files in $d"
mkdir -p "$d/sock" "$d/home/Documents" "$d/root" "$d/look"
printf 'palette 4\nanim off\n' > "$d/look/look"
file=$d/home/Documents/sample.vxd
printf 'VXD1\np 0 115 0 0 0 12 0\n' > "$file"
# After Undo either redo the replacement or move past the restored text and click Paste.
mode=${1:-redo}
action='4700 chord 29 21'
if [ "$mode" = button ]; then
	action='4700 key 106
4900 click 215 206'
fi
cat > "$d/script" <<SCRIPT
1000 click 826 456
1520 clipsave $d/clipboard.png
1700 chord 29 17
3250 type baseline
3500 chord 29 30
3750 chord 29 47
4400 chord 29 44
$action
5250 cliptext textpasteworked
5500 chord 29 47
5800 chord 29 31
6300 quit
SCRIPT
export XDG_RUNTIME_DIR="$d/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$d/look"
HH_SCALE=2 HH_LOOK="$d/look" "$B/hh" "$d/sock" /usr/share/fonts/inter "$d/script" 2880 1800 > "$d/hh.log" 2>&1 &
hp=$!
for n in 1 2 3 4 5 6 7 8 9 10; do [ -S "$d/sock/wayland-0" ] && break; sleep 0.05; done
VSNIP_HOME="$d/home" "$B/desktop/vapps/vsnip" --secs 3 > "$d/snip.log" 2>&1 &
sp=$!
sleep 2
VWRITER_HOME="$d/home" VWRITER_ROOT="$d/root" "$B/desktop/vapps/vwriter" --secs 5 "$file" > "$d/writer.log" 2>&1 &
wp=$!
wait "$hp"
wait "$sp" || :
wait "$wp" || :
python3 -I - "$d" "$mode" <<'PY'
from pathlib import Path
import sys
d = Path(sys.argv[1])
png = (d/'clipboard.png').read_bytes()
assert png == (d/'home/Gallery/Pictures/Screenshots/Screenshot 1.png').read_bytes()
doc = (d/'home/Documents/sample.vxd').read_bytes()
image = doc.split(b'\n', 2)[1].split()[1]
prefix = b'VXD2\nimage %s 2880 1800 %d\n' % (image, len(png)) + png + b'\n'
assert doc.startswith(prefix), doc[:60]
body = doc[len(prefix):]
picture = b'picture ' + image + b'\n'
assert body.count(b'picture ') == 1, body
assert body.index(picture) < body.index(b'textpasteworked'), body
if sys.argv[2] == 'button':
    assert body.index(b'baseline') < body.index(picture), body
else:
    assert b'baseline' not in body, body
print('Snipping to Writer passed', sys.argv[2])
PY
