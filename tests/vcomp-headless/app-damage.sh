#!/bin/sh
# (2026-11-15) Our apps (vwin) tell the compositor only the parts of their picture that changed. Activity runs in the headless
# compositor (GPU-texture path, as on the laptop) while the pointer moves over its lines; its Wayland messages are read:
#   - the first picture is reported whole;
#   - every later picture reports parts that are together far smaller than the window, and there are several such pictures (the
#     refresh). By area, not by height: since 2026-12-27 a report is made of tiles, and a narrow column of them may be tall.
# The pictures themselves are checked by tests/terminal/run.sh (run it with HH_GPU_TEX=1 too): typed text, tabs and the
# maximised window come out right with row-wise updates.
# Usage: sh tests/vcomp-headless/app-damage.sh   (after bd.sh asan and bhh.sh plain)
HH=${HH:-/home/claude/build/work-plain/hh}
VA=${VA:-/home/claude/build/work-asan/desktop/vapps/vactivity}
T=/tmp/claude-0/actdmg; rm -rf $T; mkdir -p $T/sock
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/script <<'S'
3000 move 400 300
3200 move 400 340
3400 move 400 380
3600 move 400 420
5000 quit
S
HH_GPU_TEX=1 HH_SCALE=2 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
sleep 0.6
env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 WAYLAND_DEBUG=1 ASAN_OPTIONS=detect_leaks=0 timeout 6 $VA > $T/a.log 2>&1
wait
grep "damage_buffer" $T/a.log | sed 's/.*damage_buffer(\(.*\))/\1/; s/,//g' > $T/dmg.txt
first=$(head -1 $T/dmg.txt); H=$(echo $first | awk '{print $4}')
[ -n "$H" ] && [ "$(echo $first | awk '{print $2}')" = 0 ] && ok "the first picture is reported whole ($first)" || bad "the first report: $first"
W=$(echo $first | awk '{print $3}')
# for each picture after the first: the per mille of the window that its reports cover
sed -n 's/.*damage_buffer(\(.*\))/\1/p; s/.*wl_surface#[0-9]*\.commit().*/commit/p' $T/a.log | tr -d , | awk -v all="$((${W:-1} * ${H:-1}))" '
	$1 == "commit" { if (sum && n++) printf "%d\n", sum * 1000 / all; sum = 0; next } { sum += $3 * $4 }' > $T/pics.txt
pics=$(wc -l < $T/pics.txt) most=$(sort -n $T/pics.txt | tail -1)
[ "$pics" -ge 2 ] && [ "$most" -lt 250 ] && ok "$pics later pictures, each reports under a quarter of the window (at most $most per mille)" || bad "$pics later pictures, the largest reports $most per mille of the window"
grep -q "ERROR: AddressSanitizer\|runtime error" $T/a.log && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed"
[ $fail = 0 ]
