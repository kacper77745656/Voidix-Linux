#!/bin/sh
# (review 2026-12-06, fix 1) A minimised window of our own apps: vcomp lets its copy of the picture go too and keeps a small
# one for the shell's previews (wm.c, wm_wake_tick; panel_thumb_make). Brought back, the window comes up when the app's
# new picture has come; an app that does not answer in time is shown with the small copy stretched until it does. Apps of
# others (vtestwin) keep their picture.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/minimised-thumb.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}; VT=${VT:-$B/desktop/vapps/vterminal}
T=/tmp/claude-0/minimised-thumb; rm -rf $T; mkdir -p $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
hhrun() { # SCRIPT-FILE
	rm -f $T/sock/wayland-0*
	HH_GPU_TEX=1 HH_GPU_PIC=1 HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $1 2880 1800 > $1.log 2>&1 &
	HP=$!
	for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
}
term() { env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 HOME=/root $VT --cmd 'sleep 30' > $T/vt.log 2>&1 & TP=$!; }
mem() { sed -n "s/^hh: texmem $2 //p" $1.log; }
bgpx() { python3 - $1 <<'P'
import sys
d = open(sys.argv[1], 'rb').read()
parts, pos = [], 0
while len(parts) < 4:
    while d[pos:pos+1].isspace(): pos += 1
    s = pos
    while not d[pos:pos+1].isspace(): pos += 1
    parts.append(d[s:pos])
pix = d[pos+1:]
print(sum(1 for i in range(0, len(pix), 3) if pix[i:i+3] == b'\x0c\x0d\x10'))
P
}

# ---- 1: Terminal minimised and brought back (Alt+Tab) ----------------------------------------------------------------------
printf '2500 texmem shown\n3000 chord 125 108\n3600 texmem min\n3700 thumb 0c0d10\n4000 chord 56 15\n5000 rshot %s/r1.ppm\n5100 texmem back\n5200 thumb 0c0d10\n6000 quit\n' $T > $T/s1
hhrun $T/s1; term
wait $HP; kill $TP 2> /dev/null
a=$(mem $T/s1 shown); b=$(mem $T/s1 min); c=$(mem $T/s1 back)
th=$(grep '^hh: thumb' $T/s1.log | head -1); th2=$(grep '^hh: thumb' $T/s1.log | sed -n 2p)
echo "     textures: shown $a, minimised $b, back $c; $th"
[ "${a:-0}" -gt 4000000 ] && ok "Terminal shown: its picture is on the GPU ($a bytes)" || bad "Terminal shown: textures $a bytes"
[ "${b:-0}" -gt 0 ] && [ "${b:-0}" -lt 600000 ] && ok "Terminal minimised: only the small copy is kept ($b bytes)" || bad "Terminal minimised: textures $b bytes (want 1 to 600000)"
set -- $th
dims=$4; n=$6; tot=$8
tw=${dims%x*}; tht=${dims#*x}
[ "${tw:-0}" -le 424 ] && [ "${tht:-0}" -le 248 ] && [ "${tw:-0}" -gt 100 ] && ok "small copy at most the preview card's size ($dims)" || bad "small copy is $dims"
[ "${tot:-0}" -gt 0 ] && [ $((n * 2)) -gt "${tot:-0}" ] && ok "small copy shows the window ($n of $tot pixels in Terminal's background colour)" || bad "small copy: $n of $tot pixels in the background colour"
[ "${c:-0}" -ge $((a * 9 / 10)) ] && [ "${c:-0}" -le $((a + a / 10)) ] && ok "Terminal back: its picture is on the GPU again, the small copy gone ($c bytes)" || bad "Terminal back: textures $c bytes (shown: $a)"
[ "$th2" = "hh: thumb none" ] && ok "Terminal back: no small copy left" || bad "Terminal back: $th2"
px=$(bgpx $T/r1.ppm)
[ "${px:-0}" -gt 100000 ] && ok "Terminal back: drawn whole ($px of its background pixels)" || bad "Terminal back: only $px of its background pixels drawn"

# ---- 2: an app that does not answer when brought back ----------------------------------------------------------------------
printf '2500 texmem shown\n3000 chord 125 108\n4000 chord 56 15\n4700 rshot %s/r2.ppm\n4800 texmem stopped\n6200 texmem cont\n6300 thumb 0c0d10\n6400 rshot %s/r3.ppm\n7000 quit\n' $T $T > $T/s2
hhrun $T/s2; term
sleep 3.5; kill -STOP $TP                                              # (minimised at 3.0 s: stopped before Alt+Tab at 4.0 s)
sleep 2.0; kill -CONT $TP                                              # (5.5 s: after the 0.4 s wait has run out)
wait $HP; kill $TP 2> /dev/null
a=$(mem $T/s2 shown); s=$(mem $T/s2 stopped); c=$(mem $T/s2 cont); th=$(grep '^hh: thumb' $T/s2.log | head -1)
p2=$(bgpx $T/r2.ppm); p3=$(bgpx $T/r3.ppm)
echo "     textures: shown $a, stopped $s, going again $c"
[ "${p2:-0}" -gt 100000 ] && ok "app stopped: the window still comes up, with its small copy stretched ($p2 pixels)" || bad "app stopped: only $p2 of its pixels on the screen"
[ "${s:-0}" -lt 600000 ] && ok "app stopped: still only the small copy ($s bytes)" || bad "app stopped: textures $s bytes"
[ "${c:-0}" -ge $((a * 9 / 10)) ] && [ "$th" = "hh: thumb none" ] && ok "app going again: its picture is back, the small copy gone ($c bytes)" || bad "app going again: textures $c bytes, $th"
[ "${p3:-0}" -gt 100000 ] && ok "app going again: drawn whole ($p3 pixels)" || bad "app going again: only $p3 pixels"

# ---- 3: an app of others keeps its picture -----------------------------------------------------------------------------------
printf '2500 texmem shown\n3000 chord 125 108\n3600 texmem min\n3700 thumb 0\n4500 quit\n' > $T/s3
hhrun $T/s3
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 $TW win test 1440 900 8a5a2a --secs 6 --title other > $T/tw.log 2>&1 &
wait $HP; kill %2 2> /dev/null
a=$(mem $T/s3 shown); b=$(mem $T/s3 min)
[ "${a:-0}" -gt 4000000 ] && [ "$a" = "$b" ] && [ "$(grep '^hh: thumb' $T/s3.log)" = "hh: thumb none" ] && ok "vtestwin minimised: keeps its picture ($b bytes), no small copy" || bad "vtestwin: shown $a, minimised $b bytes; $(grep '^hh: thumb' $T/s3.log)"

grep -q "ERROR: AddressSanitizer\|runtime error\|bad row update" $T/s1.log $T/s2.log $T/s3.log && bad "sanitizer or texture errors" || ok "no sanitizer or texture errors"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
