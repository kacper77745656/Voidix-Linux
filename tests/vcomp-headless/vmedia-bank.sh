#!/bin/sh
# Check a rendered guitar in the editor and through a saved project.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-bank.XXXXXX)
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
if [ -n "${SYSTEM_BANK:-}" ]; then
    unset VMEDIA_LIBRARY
    bank=$SYSTEM_BANK
else
    export VMEDIA_LIBRARY=${VMEDIA_LIBRARY:-$HOME/vwork/vmedia-sounds}
    bank=$VMEDIA_LIBRARY
fi
test -s "$bank/index"
cat >"$T/script" <<END
410 click 792 482
630 click 704 383
840 click 525 496
1050 click 570 461
1200 type nylon
1460 click 944 540
1710 click 1025 540
1920 click 1105 540
2160 click 542 343
2290 click 542 343
2520 click 490 608
2720 chord 29 31
2920 key 28
3400 click 1110 195
3620 key 28
4200 chord 29 17
4560 info
4800 quit
END
desktop before
mv "$T/Downloads/Edited.wav" "$T/before.wav"
cat >"$T/script" <<END
660 click 1110 195
880 key 28
1380 chord 29 17
1680 info
1800 quit
END
desktop after "$T/Downloads/Song.vmedia"
cmp "$T/before.wav" "$T/Downloads/Edited.wav"
python3 - "$T" "$bank" <<'PY'
import sys,wave
from pathlib import Path
root=Path(sys.argv[1])
assert (root/'Downloads/Song.vmedia').read_bytes()[:4]==b'VMP7'
ident=next(l.split()[0] for l in (Path(sys.argv[2])/'index').read_text().splitlines() if l.endswith('Nylon Guitar') and 'Guitars' in l)
assert (root/'.vmedia-sounds').read_text().strip()==ident+' 1 1'
with wave.open(str(root/'before.wav')) as f:
    assert f.getnframes()==96000 and any(f.readframes(6000))
print('Guitar search, favourites, recent selection and byte-identical project render passed')
PY
