#!/bin/sh
# (2026-11-14) vcomp no longer keeps its own copy of apps' shared-memory pictures when it has a GPU: the picture goes straight
# into the texture at the commit (whole changed rows), and a picture with alpha keeps only a one-bit-per-pixel see-through map
# for clicks through the shell's clear corners. This plays the same session twice in the headless compositor, once on the old
# CPU path (vcomp's copy) and once with HH_GPU_TEX (the stub keeps textures in memory, hh draws from them), and checks that
#   - every screenshot is the same, pixel for pixel (the shell's bar, the home menu opened, typed into and closed, a test
#     window drawn, maximised, restored and closed: full pictures, partial updates and size changes; then a picture with
#     alpha whose rows have padding after them, partly changed: the padded-row path),
#   - the shell's panels take the pointer at exactly the same points (the see-through map against vcomp's old copy),
#   - the GPU run kept no copy (hh's info lines say "shm" for the pictures, the screenshots are not empty).
# Usage: sh tests/vcomp-headless/gpu-path.sh   (host build: /home/claude/build/bd.sh asan, then bhh.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
HERE=$(cd "$(dirname "$0")" && pwd)
R=/tmp/claude-0/gpupath; rm -rf $R; mkdir -p $R
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $R/script.txt <<'S'
2500 shot SHOTS/0.ppm
2600 panelgrid SHOTS/grid0.txt
4000 shot SHOTS/1.ppm
4100 panelgrid SHOTS/grid1.txt
4600 type se
5200 shot SHOTS/2.ppm
5900 shot SHOTS/3.ppm
6000 panelgrid SHOTS/grid3.txt
8500 shot SHOTS/4.ppm
8600 info
9000 key 50
10000 shot SHOTS/5.ppm
10500 key 50
11500 shot SHOTS/6.ppm
12000 key 16
13000 shot SHOTS/7.ppm
13100 info
14600 shot SHOTS/8.ppm
14700 info
15500 quit
S
run() {   # run MODE ENV...
	m=$1; shift
	D=$R/$m; mkdir -p $D/socks $D/state $D/sys $D/apps $D/run
	for a in files settings snipping writer; do cp "$HERE/../../desktop/apps/$a.app" $D/apps/; done
	sed "s|SHOTS|$D|g" $R/script.txt > $D/script.txt
	python3 -I "$HERE/../settings/fakes.py" $D/socks > $D/fakes.log 2>&1 &
	FP=$!
	python3 -I "$HERE/../files/ui/launcher-fake.py" $D/socks/launch $D/launch.log > /dev/null 2>&1 &
	LP=$!
	sleep 0.4
	env "$@" HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $D /usr/share/fonts/inter $D/script.txt 2880 1800 > $D/hh.log 2>&1 &
	HP=$!
	sleep 0.8
	env -i PATH=/usr/bin ASAN_OPTIONS=detect_leaks=0 XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
		--apps $D/apps --state $D/state --run $D/run --sys $D/sys --power $D/socks/power --launch $D/socks/launch > $D/vshell.log 2>&1 &
	SP=$!
	sleep 2.1; env -i PATH=/usr/bin ASAN_OPTIONS=detect_leaks=0 $VS --run $D/run --ctl home > $D/c1.txt 2>&1
	sleep 2.2; env -i PATH=/usr/bin ASAN_OPTIONS=detect_leaks=0 $VS --run $D/run --ctl closeall > $D/c2.txt 2>&1
	sleep 1.5; env -i PATH=/usr/bin ASAN_OPTIONS=detect_leaks=0 XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 $TW win test 480 280 2a5a8a --secs 30 --app-id testwin --title "Test window" > $D/tw.log 2>&1 &
	sleep 6.6; env -i PATH=/usr/bin ASAN_OPTIONS=detect_leaks=0 XDG_RUNTIME_DIR=$D WAYLAND_DISPLAY=wayland-0 $TW abuse wide-stride > $D/wide.log 2>&1 &
	wait $HP
	kill $SP $FP $LP 2>/dev/null
	wait 2>/dev/null
}
# Both at the same time, so the shell's clock shows the same minute; its corner is left out of the comparison anyway.
run cpu &
run gpu HH_GPU_TEX=1 &
wait
python3 -I - $R > $R/same.txt <<'PY'
import sys
r = sys.argv[1]
def ppm(path):   # (no PIL on Voidix, 2026-12-06): binary P6, 8 bits
    d = open(path, 'rb').read()
    f, i = [], 0
    while len(f) < 4:
        while d[i:i + 1].isspace(): i += 1
        if d[i:i + 1] == b'#':
            while d[i:i + 1] != b'\n': i += 1
            continue
        j = i
        while not d[j:j + 1].isspace(): j += 1
        f.append(d[i:j]); i = j
    w, h = int(f[1]), int(f[2])
    return w, h, d[i + 1:i + 1 + w * h * 3]
for i in range(9):
    try: (w, h, a), (w2, h2, b) = (ppm('%s/%s/%d.ppm' % (r, m, i)) for m in ('cpu', 'gpu'))
    except OSError as e: print(i, 'missing', e); continue
    if (w, h) != (w2, h2): print(i, 'sizes', w, h, w2, h2); continue
    box = None                                     # the box of pixels that differ, the clock and date left out
    for y in range(h):
        ra, rb = a[y * w * 3:(y + 1) * w * 3], b[y * w * 3:(y + 1) * w * 3]
        if ra == rb: continue
        for x in range(w):
            if 1330 <= x <= 1439 and 830 <= y <= 899: continue
            if ra[x * 3:x * 3 + 3] != rb[x * 3:x * 3 + 3]:
                box = (x, y, x + 1, y + 1) if box is None else (min(box[0], x), min(box[1], y), max(box[2], x + 1), max(box[3], y + 1))
    print(i, box)
PY
for i in 0 1 2 3 4 5 6 7 8; do
	if grep -q "^$i None" $R/same.txt; then ok "screenshot $i is the same on both paths"
	else bad "screenshot $i differs between the CPU path and the GPU path: $(grep "^$i " $R/same.txt)"; fi
done
python3 - $R <<'PY' > $R/check.txt
import sys
r = sys.argv[1]
def px(p):
    d = open(p, 'rb').read()
    return d[d.index(b'255\n') + 4:]
a = [px('%s/cpu/%d.ppm' % (r, i)) for i in range(9)]
print('menu-shown', a[0] != a[1])
print('typed-differs', a[1] != a[2])
print('window-shown', a[3] != a[4])
print('maximised-differs', a[4] != a[5])
print('restored-same', a[4] == a[6])
print('closed-same', a[3] == a[7])
print('padded-shown', a[7] != a[8])
PY
for k in menu-shown typed-differs window-shown maximised-differs restored-same closed-same padded-shown; do
	grep -q "^$k True" $R/check.txt && ok "the session did what it should: $k" || bad "the session did not do what it should: $k ($(grep "^$k" $R/check.txt))"
done
for g in grid0 grid1 grid3; do
	if cmp -s $R/cpu/$g.txt $R/gpu/$g.txt && grep -q 1 $R/cpu/$g.txt && grep -q 0 $R/cpu/$g.txt; then ok "the panels take the pointer at the same points ($g, $(tr -cd 1 < $R/cpu/$g.txt | wc -c) points)"
	else bad "the panels' pointer points differ or are empty ($g)"; fi
done
grep -q "buffer [0-9]*x[0-9]* .* shm" $R/gpu/hh.log && ok "the GPU run's pictures are shared-memory ones (no copy, shown from the texture)" || bad "no shared-memory picture in the GPU run's info"
grep -q "ERROR: AddressSanitizer\|runtime error" $R/*/hh.log && bad "the sanitizers found something (hh.log)" || ok "no sanitizer reports"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
