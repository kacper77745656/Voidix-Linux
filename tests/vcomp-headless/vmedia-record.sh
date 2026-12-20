#!/bin/sh
# Private mixer, synthetic microphone and isolated desktop. No hardware input.
set -eu
export HH_SCALE=${HH_SCALE:-1}
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-record.XXXXXX)
mkdir "$T/sock" "$T/Downloads" "$T/trusted.d"
if [ -z "${VA:-}" ]; then
 VA=$T/vaudio
 cc -O2 -o "$VA" core/vaudio/vaudio.c -lasound
fi
if [ -n "${VA_PLUGIN:-}" ]; then
 cp "$VA_PLUGIN" "$T/mod.so"
else
 cc -O2 -fPIC -DPIC -shared -o "$T/mod.so" core/vaudio/pcm_voidix.c -lasound
fi
printf 'pcm_type.voidix { lib "%s/mod.so" }\n' "$T" > "$T/alsa"
cat "${VA_CONFIG:-core/vaudio/asound.conf}" >>"$T/alsa"
python3 - "$T" <<'PY'
import sys,struct,wave
with wave.open(sys.argv[1]+'/backing.wav','wb') as w:
    w.setparams((2,2,48000,0,'NONE',''))
    w.writeframes(struct.pack('<hh',1000,-1000)*96000)
import math,os
tone=struct.pack('<hh',2048,-2048)*96000
if os.getenv('PICKED')=='1':
    # A quiet 220 Hz note. A successful sample replacement contains harmonics.
    tone=b''.join(struct.pack('<hh',int(440*math.sin(i*math.pi*440/48000)),0) for i in range(96000))
open(sys.argv[1]+'/source','wb').write(tone)
PY
echo 0 >"$T/mic"
"$VA" --listen "$T/va" --sink32 "$T/out" --app vmedia --playing "$T/playing" --recording "$T/recording" --trusted-dir "$T/trusted.d" --trusted-file "$T/trusted" --mic "$T/mic" --capture-source "$T/source" >"$T/va.log" 2>&1 &
sp=$!
trap 'kill "$sp" 2>/dev/null || true; wait "$sp" || true; rm -rf "$T"' EXIT
sleep .15
python3 - "$T" <<'PY'
import sys,socket,struct,errno
for req,code in [(13,errno.ENODEV),(8,errno.ENODEV),(9,errno.EACCES),(11,errno.EACCES)]:
 with socket.socket(socket.AF_UNIX,socket.SOCK_SEQPACKET) as s:
  s.settimeout(2)
  s.connect(sys.argv[1]+'/va')
  s.send(struct.pack('III',req,1,8192))
  assert struct.unpack('III',s.recv(12))[:2]==(3,code)
PY
echo 1 >"$T/mic"
if [ "${GUITAR:-0}" = 1 ]; then
 set --
 start="450 click 795 482
650 click 496 563
790 click 460 560
1000 click 780 365
1140 click 690 560
1360 click 525 365"
 if [ "${PICKED:-0}" = 1 ]; then
  start="450 click 795 482
650 click 496 563
730 click 566 407
790 click 460 560
1010 click 690 560
1300 click 655 365"
 fi
 stop="1650 click 690 560"
elif [ "${OVERDUB:-0}" = 1 ]; then
 set -- "$T/backing.wav"
 start="500 click 685 194"
 stop="1450 info"
else
 set --
 start="450 click 795 482
650 click 972 474"
 stop="1450 key 57"
fi
cat >"$T/script" <<END
$start
$stop
1850 chord 29 42 31
2050 key 28
2550 chord 29 17
2800 info
3050 quit
END
HH_LOOK="$T" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" "$((1440*HH_SCALE))" "$((900*HH_SCALE))" >"$T/hh.log" 2>&1 &
hp=$!
sleep .15
VAUDIO_SOCKET="$T/va" HOME="$T" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T" ALSA_CONFIG_PATH="$T/alsa" timeout 5 "$APP" "$@" &
ap=$!
if [ "${GUITAR:-0}" = 1 ]; then
 sleep .94
 # A second, normal capture client must never receive the guitar stream.
 python3 - "$T/va" <<'PYTHON'
import socket,sys,struct,errno
with socket.socket(socket.AF_UNIX,socket.SOCK_SEQPACKET) as s:
    s.settimeout(2)
    s.connect(sys.argv[1])
    s.send(struct.pack('III',8,1,8192))
    assert struct.unpack('III',s.recv(12))[:2]==(3,errno.EBUSY)
PYTHON
elif [ "${OVERDUB:-0}" = 1 ]; then
 sleep .95
 echo 0 >"$T/mic"
fi
wait "$hp"
wait "$ap"
grep -q '^hh: 0 windows' "$T/hh.log"
python3 - "$T" <<'PY'
import sys,struct
import os
data=open(sys.argv[1]+'/Downloads/Song.vmedia','rb').read()
if os.getenv('GUITAR')=='1':
    assert data.startswith(b'VMP1') and struct.unpack_from('<q',data,4)==(1,)
    out=open(sys.argv[1]+'/out','rb').read()
    # The sink also records silence after stop. Count actual monitor audio.
    if os.getenv('PICKED')=='1':
        # Input was left-only. Samples must replace it on both channels.
        stereo=[(a,b) for a,b in struct.iter_unpack('<ii',out) if b]
        assert len(stereo)>48000*.48 and max(abs(b) for a,b in stereo)>2000*65536
        assert all(a==b for a,b in stereo[3000:])
        print('Quiet picked note triggered stereo nylon and steel playback')
    else:
        assert sum(bool(a or b) for a,b in struct.iter_unpack('<ii',out))>48000*.65
    assert struct.pack('<hh',2048,-2048)*100 not in data
    assert 48000*4*.25<len(data)<48000*4*.85
    print('USB guitar monitor, tone switch and processed take passed')
    sys.exit()
if os.getenv('OVERDUB')=='1':
    assert struct.unpack_from('<q',data,4)==(2,)
    assert struct.pack('<ii',1000<<16,-1000<<16)*1000 in open(sys.argv[1]+'/out','rb').read()
    print('Backing playback and mic switch-off during overdub passed')
assert data.startswith(b'VMP1') and struct.pack('<hh',2048,-2048)*8000 in data
print('V-Media microphone switch, monitor isolation and recorded project passed')
PY
