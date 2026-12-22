#!/bin/sh
# A single C note saved as a pattern should reappear in D at 90 BPM.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-phrase.XXXXXX)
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
880 click 540 342
1020 click 540 342
1230 click 490 608
1440 rclick 540 342
1620 click 625 660
1900 click 806 242
2130 click 462 670
2400 click 865 193
2580 type 90
2780 key 28
2910 key 102
3030 click 417 287
3220 click 531 461
3400 type my
3610 click 350 564
3920 chord 29 31
4130 key 28
4660 chord 29 17
4890 info
5100 quit
END
desktop before
python3 - "$T" <<'PY'
from pathlib import Path
import sys,struct
p=Path(sys.argv[1])
assert len(list((p/'.vmedia-loops').glob('*.vmedia')))==1
d=(p/'Downloads/Song.vmedia').read_bytes()
assert d[:4]==b'VMP8',d[:4]
def fields(i,n):
    return struct.unpack_from('<'+'q'*n,d,4+i*8)
assert fields(0,3)==(2,2,90),fields(0,3)
assert fields(110,3)==(2,1,1<<39)
assert fields(110+522,3)==(2,1,1<<41),fields(110+522,3)
assert fields(110+1044+189+7,4)==(1,0,0,128000)
print('Personal phrase, project key and tempo conversion passed')
PY
