#!/bin/sh
# Double click, resize, loop toggle, clip metadata, track history and audio bounce.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-dock.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
echo 'pcm.!default { type null }' > "$T/alsa"
export ALSA_CONFIG_PATH="$T/alsa"
s=${HH_SCALE:-1}
desktop() {
    run="$T/$1"
    mkdir "$run"
    HH_LOOK="$T/look" "$B/hh" "$run" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
    hp=$!
    sleep .15
    shift
    HOME="$T" XDG_RUNTIME_DIR="$run" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" timeout 8 "$APP" "$@" &
    ap=$!
    wait "$hp"
    wait "$ap"
    grep -q '^hh: 0 windows' "$T/hh.log"
}
cat >"$T/script" <<END
410 click 792 482
630 click 704 383
860 click 540 342
990 click 540 342
1210 click 490 608
1430 down 720 430
1530 move 720 399
1650 up
1850 click 420 285
2010 click 420 285
2210 rclick 545 343
2410 click 625 531
2600 type verse
2800 click 387 381
3010 key 28
3210 rclick 356 334
3410 click 436 417
3630 rclick 356 334
3830 click 436 585
4010 chord 29 44
4230 chord 29 42 44
4430 chord 29 44
4640 rclick 545 343
4840 click 625 600
5300 chord 29 31
5500 key 28
6020 chord 29 17
6360 info
6510 quit
END
desktop before
python3 - "$T" <<'PY'
from pathlib import Path
import struct,sys
root=Path(sys.argv[1])
assert int((root/'.vmedia-dock').read_text())==331
data=(root/'Downloads/Song.vmedia').read_bytes()
assert data[:4]==b'VMP6',data[:4]
assert struct.unpack_from('<qqq',data,4)==(3,3,120)
assert b'verse' in data
assert len(data)>576000 and any(data[-576000:])
print('Dock size, loop toggle, clip title, track undo and bounce passed')
PY
