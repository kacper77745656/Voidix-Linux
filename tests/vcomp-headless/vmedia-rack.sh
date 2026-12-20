#!/bin/sh
# Compare a processed clip with the dry source, then reopen the rack project.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-rack.XXXXXX)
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
python3 - "$T/Downloads/Input.wav" <<'PY'
import wave,math,struct,sys
with wave.open(sys.argv[1],'wb') as w:
    w.setparams((2,2,48000,0,'NONE',''))
    w.writeframes(b''.join(struct.pack('<hh',int(math.sin(i*.05)*6000),2000) for i in range(48000)))
PY
cat >"$T/script" <<END
450 click 335 703
680 click 334 671
900 click 478 591
1140 click 437 671
1370 click 383 445
1580 down 489 490
1690 move 778 544
1840 move 1146 597
1950 up
2250 chord 29 31
2480 key 28
2910 click 1110 195
3130 key 28
3660 chord 29 17
4010 info
4220 quit
END
desktop before "$T/Downloads/Input.wav"
mv "$T/Downloads/Edited.wav" "$T/before.wav"
cat >"$T/script" <<END
650 click 1110 195
920 key 28
1400 chord 29 17
1640 info
1800 quit
END
desktop after "$T/Downloads/Song.vmedia"
cmp "$T/before.wav" "$T/Downloads/Edited.wav"
python3 - "$T" <<'PY'
import sys,wave
from pathlib import Path
p=Path(sys.argv[1])
assert (p/'Downloads/Song.vmedia').read_bytes()[:4]==b'VMP9'
with wave.open(str(p/'before.wav')) as f:
    assert f.getnframes()==48000
    data=f.readframes(48000)
    assert any(data) and data!=(p/'Downloads/Input.wav').read_bytes()[44:]
print('Track inserts, curve editing and deterministic VMP9 render passed')
PY
