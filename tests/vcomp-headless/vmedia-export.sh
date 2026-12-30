#!/bin/sh
# Export one frozen track and its source, then thaw and compare with the original.
set -eu
umask 007        # as in the sandbox
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-export.XXXXXX)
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
520 rclick 334 345
710 click 414 566
1170 click 1110 195
1400 click 693 487
1580 key 28
1980 click 1110 195
2150 click 806 487
2350 key 28
2790 click 1110 195
2990 key 28
3480 rclick 330 451
3690 click 410 600
4180 chord 29 31
4400 key 28
4970 chord 29 17
5300 info
5450 quit
END
desktop before "$T/Downloads/Input.wav"
python3 - "$T/Downloads" <<'PY'
from pathlib import Path
import sys,wave,struct
d=Path(sys.argv[1])
def pcm(p):
    with wave.open(str(d/p)) as w:
        return w.readframes(w.getnframes())
original=pcm('Input.wav')
assert original==pcm('Edited.wav')==pcm('Edited.stems/01.wav')==pcm('Edited.stems/02.wav')
mp3=(d/'Edited.mp3').read_bytes()
assert 22500<len(mp3)<28000 and mp3[:2]==b'\xff\xfb'
assert struct.unpack_from('<q',(d/'Song.vmedia').read_bytes(),4)==(1,)
closed=[str(p) for p in d.rglob('*') if p.stat().st_mode&0o060!=0o060]
assert not closed,closed          # V-Music is another user of the same group
print('MP3 stream, stem PCM, freeze mix and thaw passed')
PY
cat >"$T/script" <<END
900 click 1110 195
1100 key 28
1700 chord 29 17
2000 info
2200 quit
END
desktop decode "$T/Downloads/Edited.mp3"
python3 - "$T/Downloads/Edited 2.wav" <<'PY'
import sys,wave,struct
with wave.open(sys.argv[1],'rb') as w:
    assert w.getframerate()==48000 and 48000<=w.getnframes()<51000
    assert w.getnchannels()==2 and w.getsampwidth()==4
    samples=list(struct.iter_unpack('<ii', w.readframes(w.getnframes())))[3000:47000]
    assert 5000 < max(x/65536 for x,y in samples) < 8000
    assert 1600 < sum(y/65536 for x,y in samples)/len(samples) < 2300
print('Decoded MP3 duration and stereo levels passed')
PY
