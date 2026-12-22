#!/bin/sh
# Drag a recording to the row of another, put it in a row of its own, move rows by their names and with the menu. Delete
# the row a recording came from, undo and redo that, paste on another row. The saved project has each recording once,
# opens again and sounds the same.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-rows.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
echo 'pcm.!default { type null }' > "$T/alsa"
cat > "$T/sounds.py" <<'PY'
import struct
A=struct.pack("<hh",1000,-1000)*96000
B=struct.pack("<hh",300,500)*48000
PY
PYTHONPATH="$T" python3 - "$T" <<'PY'
import sys,wave,sounds
for name,pcm in (('A',sounds.A),('B',sounds.B)):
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
    HOME="$T" XDG_RUNTIME_DIR="$T/$1" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" ALSA_CONFIG_PATH="$T/alsa" timeout 12 "$APP" "$2" &
    ap=$!
    wait "$hp"
    wait "$ap"
    grep -q '^hh: 0 windows' "$T/hh.log"
}
# The format, how many rows, recordings and clips a project has, how often each sound is in it, and the sound of an exported file.
cat > "$T/check.py" <<'PY'
import struct,sys,wave,sounds
def project(path):
    data=open(path,'rb').read()
    return data[3:4].decode(),struct.unpack_from('<qqq',data,4),[(m,data.count(x)) for m,x in (('A',sounds.A),('B',sounds.B))],data
def mix(path):
    with wave.open(path,'rb') as w:
        return list(struct.iter_unpack('<hh',w.readframes(w.getnframes())))
PY
# Import B, a row of its own below A. Above the open dock the rows are 109 high from y 310, the song is 678 wide from x 479.
cat >"$T/script" <<END
400 click 317 289
600 click 355 525
800 click 510 338
1100 down 600 480
1150 move 602 460
1200 move 604 360
1250 up
1400 down 600 360
1450 move 800 360
1500 move 939 360
1550 up
1700 down 360 322
1750 move 360 340
1800 move 360 480
1850 up
2000 chord 29 31
2200 key 28
2600 rclick 356 322
2800 click 436 642
3000 chord 29 44
3150 chord 29 44
3300 chord 29 21
3450 chord 29 21
3600 rclick 1000 400
3800 click 1040 546
4000 chord 29 46
4150 click 650 380
4300 chord 29 47
4500 rclick 356 322
4700 click 436 504
4900 chord 29 31
5100 key 28
5500 click 1110 195
5700 key 28
6100 chord 29 17
6300 info
6500 quit
END
desktop first "$T/Downloads/A.wav"
cat >"$T/script" <<END
700 click 1110 195
900 key 28
1300 chord 29 17
1500 info
1700 quit
END
desktop second "$T/Downloads/Song 2.vmedia"
PYTHONPATH="$T" python3 - "$T/Downloads" <<'PY'
import sys,check
folder=sys.argv[1]
# B lies on the row of A, at the second half. Its own row is empty and stands first.
version,size,found,data=check.project(folder+'/Song.vmedia')
assert (version,size)==('A',(2,2,2)) and found==[('A',1),('B',1)],(version,size,found)
# That row went, came back and went again, B stayed. B then got a row, a copy of it lies on the row of A.
version,size,found,data=check.project(folder+'/Song 2.vmedia')
assert (version,size)==('A',(2,2,3)) and found==[('A',1),('B',1)],(version,size,found)
mix=check.mix(folder+'/Edited.wav')
assert len(mix)==96000,len(mix)
for at,want in ((1000,(1000,-1000)),(23990,(1000,-1000)),(24010,(1300,-500)),(47990,(1300,-500)),
                (48010,(1600,0)),(71990,(1600,0)),(72010,(1300,-500)),(95990,(1300,-500))):
    assert max(abs(a-b) for a,b in zip(mix[at],want))<=1,(at,mix[at],want)
assert check.mix(folder+'/Edited 2.wav')==mix
print('Recordings on other rows, rows in a new order, shared recordings, undo and reopened project passed')
PY
