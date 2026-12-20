#!/bin/sh
# Edit held notes, switch pages and drag a loop to the third bar.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-editor.XXXXXX)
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
860 click 374 599
1040 click 351 624
1190 click 540 348
1320 click 540 348
1420 click 490 608
1610 down 515 608
1790 move 641 608
1960 up
2170 click 418 447
2300 key 4
2400 key 3
2540 key 28
2740 click 347 472
2910 click 490 608
3140 click 420 283
3300 click 550 460
3440 key 48
3540 key 30
3680 key 46
3800 key 37
4010 down 357 566
4190 move 818 335
4380 up
4670 chord 29 42 31
4890 key 28
5320 chord 29 17
5540 info
5700 quit
END
desktop before
python3 - "$T/Downloads/Song.vmedia" <<'PY'
from pathlib import Path
import struct,sys
data=Path(sys.argv[1]).read_bytes()
assert data[:4]==b'VMP5',data[:4]
def fields(offset,n):
    return struct.unpack_from('<'+'q'*n,data,4+offset*8)
assert fields(0,3)==(2,2,120),fields(0,3)
offset=3+2+4+20+9+64+8
assert fields(offset,2)==(6,1),fields(offset,2)
assert fields(offset+2,5)==(1<<39,)*4+(0,),fields(offset+2,5)
assert fields(offset+18,1)==(1<<39,),fields(offset+18,1)
assert fields(offset+266,3)==(1,1,5),fields(offset+266,3)
clips=offset+2*266+9*21
assert fields(clips,4)==(0,0,0,192000),fields(clips,4)
assert fields(clips+7,4)==(1,192000,0,96000),fields(clips+7,4)
PY
echo "Instrument list, note resize, 32-step pattern, library search and snapped drop passed"
