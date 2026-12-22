#!/bin/sh
# Take hold of a recording in its row: move it, trim both ends, zoom in and cut at one exact frame, change its volume,
# remove a piece, remove everything and undo it. The saved project and the export hold the result.
# Then remove a track, import another, undo and redo both: each row finds its own recording again.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-clips.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
echo 'pcm.!default { type null }' > "$T/alsa"
cat > "$T/sounds.py" <<'PY'
import struct
RAMP=b"".join(struct.pack("<hh",i//4,-(i//4)) for i in range(96000))
FLAT=struct.pack("<hh",1000,-1000)*96000
PY
PYTHONPATH="$T" python3 - "$T" <<'PY'
import sys,wave,sounds
for name,pcm in (('A',sounds.RAMP),('B',sounds.FLAT)):
    with wave.open(f'{sys.argv[1]}/Downloads/{name}.wav','wb') as w:
        w.setparams((2,2,48000,0,'NONE',''))
        w.writeframes(pcm)
PY
s=${HH_SCALE:-1}
desktop() {
    mkdir "$T/$1"
    HH_LOOK="$T/look" "$B/hh" "$T/$1" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
    hp=$!
    sleep .15
    HOME="$T" XDG_RUNTIME_DIR="$T/$1" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" ALSA_CONFIG_PATH="$T/alsa" timeout 9 "$APP" "$T/Downloads/A.wav" &
    ap=$!
    wait "$hp"
    wait "$ap"
    grep -q '^hh: 0 windows' "$T/hh.log"
}
# The row starts at x 479 and is 678 wide. The grid is 1/16: 6000 frames.
cat >"$T/script" <<END
400 down 600 380
500 move 690 380
600 move 770 380
700 up
900 down 617 380
1000 move 650 380
1100 move 685 380
1200 up
1400 down 1154 380
1500 move 1100 380
1600 move 1052 380
1700 up
1900 move 800 380
1950 keydown 29
2000 wheel -10
2050 keyup 29
2150 key 46
2250 click 800 380
2350 key 46
2450 key 33
2600 rclick 1000 330
2800 click 1040 374
3000 key 1
3100 click 750 380
3200 key 111
3400 click 1000 380
3500 key 111
3700 chord 29 44
3900 chord 29 44
4100 chord 29 21
4300 chord 29 42 31
4500 key 28
4800 click 1110 195
5000 key 28
5400 chord 29 17
5600 info
5800 quit
END
desktop clips
python3 - "$T/Downloads" <<'PY'
from pathlib import Path
import struct,sys,wave
folder=Path(sys.argv[1])
data=(folder/'Song.vmedia').read_bytes()
def fields(offset,n): return struct.unpack_from('<'+'q'*n,data,4+offset*8)
assert fields(0,2)==(1,1),fields(0,2)
offset=3+2+4+20+64+8+9*21
track,at,start,length,fadein,fadeout,gain=fields(offset,7)
# Moved to 24000, then trimmed to 36000..102000. The cut is at x 800 of the whole view, off the grid.
cut=(800-479)*102000/678
assert track==0 and abs(at-cut)<=8 and at%6000,(at,cut)
assert start==at-24000 and at+length==102000,(at,start,length)
assert fadein==fadeout==0 and -14<=gain<=-10,gain
with wave.open(str(folder/'Edited.wav'),'rb') as w:
    assert w.getnframes()==102000
    pcm=w.readframes(102000)
assert not any(pcm[:at*4])
frame=struct.unpack_from('<hh',pcm,(at+20000)*4)
want=(start+20000)//4*10**(gain/20)
assert abs(frame[0]-want)<=2 and abs(frame[1]+want)<=2,(frame,want)
PY
rm "$T/Downloads/Song.vmedia"
cat >"$T/script" <<END
400 click 317 289
600 click 355 525
800 click 510 338
1100 rclick 356 334
1300 click 436 585
1600 click 317 289
1800 click 355 525
2000 click 510 294
2300 chord 29 44
2450 chord 29 44
2600 chord 29 21
2750 chord 29 21
2950 chord 29 31
3150 key 28
3600 chord 29 17
3800 info
4000 quit
END
desktop tracks
PYTHONPATH="$T" python3 - "$T/Downloads/Song.vmedia" <<'PY'
import struct,sys,sounds
data=open(sys.argv[1],'rb').read()
assert struct.unpack_from('<qq',data,4)==(2,2)
order=[data.index(x) for x in (b'B.wav',sounds.FLAT,b'A.wav',sounds.RAMP)]
assert order==sorted(order) and data.endswith(sounds.RAMP),order
print('Clip move, trim, zoomed cut, volume, removal, undo and track history passed')
PY
