#!/bin/sh
# Save a one-second clip and add it at 90 BPM and two semitones up.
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
490 rclick 540 344
700 click 625 660
1120 click 806 242
1350 click 462 670
1580 click 865 193
1820 type 90
2040 key 28
2210 key 102
2460 click 417 287
2640 click 531 461
2830 type my
3010 click 350 564
3750 click 1110 195
3920 click 693 487
4150 key 28
4810 chord 29 17
5080 click 487 346
5440 info
5660 quit
END
desktop before "$T/Downloads/Input.wav"
python3 - "$T/Downloads" <<'PY'
import sys,wave,struct
from pathlib import Path
with wave.open(str(Path(sys.argv[1])/'Edited.stems/02.wav')) as f:
    assert f.getnframes()==64000
    samples=[a for a,b in struct.iter_unpack('<hh',f.readframes(64000))]
    freq=sum(a<0<=b for a,b in zip(samples,samples[1:]))*.75
    assert 423<freq<436,freq
print('Audio loop converted from 120 to 90 BPM and C to D')
PY
