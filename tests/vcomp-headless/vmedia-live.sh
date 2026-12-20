#!/bin/sh
# Simulated MIDI note input, looping, tempo changes and project save during playback.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-live.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look" "$T/sock"
printf 'palette 4\nanim off\n' > "$T/look/look"
echo 'pcm.!default { type null }' > "$T/alsa"
python3 - "$T" <<'PY' &
import array, os, socket, struct, sys, time
with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as sock:
    sock.bind(sys.argv[1]+'/va')
    sock.listen(1)
    sock.settimeout(5)
    conn, _=sock.accept()
    with conn:
        assert struct.unpack("III", conn.recv(12))==(12,1,0)
        rd, wr=os.pipe2(os.O_NONBLOCK)
        conn.sendmsg([struct.pack("III",2,0,0)],[(socket.SOL_SOCKET,socket.SCM_RIGHTS,array.array("i",[rd]))])
        os.close(rd)
        time.sleep(.65)
        os.write(wr,bytes([144,60,99,64,87]))
        time.sleep(.1)
        os.close(wr)
PY
mp=$!
cat > "$T/script" <<END
430 click 792 482
630 click 704 383
870 down 644 342
990 move 818 342
1110 up
1300 click 1126 241
1480 click 807 385
1650 click 1000 387
1860 key 1
2550 click 596 241
2750 key 57
2980 click 426 287
3210 click 810 541
3410 click 613 563
3650 click 862 195
3800 key 10
3900 key 11
4080 key 28
4470 click 1026 194
4710 key 28
5200 click 621 195
5690 chord 29 17
5930 info
6090 quit
END
s=${HH_SCALE:-1}
HH_LOOK="$T/look" "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" "$((1440*s))" "$((900*s))" >"$T/hh.log" 2>&1 &
hp=$!
sleep .15
HOME="$T" XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" VAUDIO_SOCKET="$T/va" ALSA_CONFIG_PATH="$T/alsa" timeout 9 "$APP" &
ap=$!
wait "$mp"
wait "$hp"
wait "$ap"
grep -q '^hh: 0 windows' "$T/hh.log"
python3 - "$T/Downloads" <<'PY'
import pathlib, struct, sys
folder=pathlib.Path(sys.argv[1])
data=(folder/'Song.vmedia').read_bytes()
assert data[:4]==b'VMP4'
def fields(offset,n):
    return struct.unpack_from('<'+'q'*n,data,4+offset*8)
assert fields(0,3)==(2,2,90),fields(0,3)
offset=3+2+4+20+9+64+8
assert fields(offset,4)==(2,1,1<<39,1<<43),fields(offset,4)
assert fields(offset+266,3)==(1,1,5)
clips=offset+2*266+9*21
assert fields(clips,4)==(0,0,0,256000),fields(clips,4)
assert next(folder.glob('Recovery-*.vmedia')).read_bytes()==data
print('MIDI input, region repeat, live loop addition, BPM, save and recovery passed')
PY
