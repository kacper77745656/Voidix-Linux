#!/bin/sh
# (2026-12-06) vshell's tables grow as they fill (desktop review: no fixed-size arrays; before, 128 apps, 128 windows, 260
# pills, 32 cards and 24 menu items were kept whether used or not). The real vshell in the headless compositor, with more of
# each than the tables start with (8):
#   - 3 pinned apps (the pinned file) and 44 app files (the home menu lists all of them; typing "alp" puts the names that
#     start with it first, then the ones that contain it, each in the menu's order)
#   - 12 windows of one app: one pill; its right-click menu lists 10 of them (SHOW_WINDOWS), a line and "Close window"
#   - 28 more windows of 14 apps (40 in all, 15 pills), 28 of them closed, 10 new ones (their places are used again)
#   - 40 cards: 32 are kept (MAX_CARDS), newest first
# Usage: sh tests/shell/tables.sh   (B = the build folder, after bd.sh and bhh.sh; default ~/vwork/plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}; TW=${TW:-$B/desktop/vtestwin/vtestwin}
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d /tmp/claude-0/tables.XXXXXX); mkdir -p $T/run $T/state $T/sys $T/apps $T/socks
for i in $(seq -w 0 39); do printf 'name = Test %s\ncommand = /usr/bin/true\n' $i > $T/apps/t$i.app; done
for n in "Alpha one" "Alpha two" "Mid alpha two" "Zeta alpha"; do printf 'name = %s\ncommand = /usr/bin/true\n' "$n" > "$T/apps/$(echo $n | tr ' A-Z' '-a-z').app"; done
printf 't00\nt01\nt02\n' > $T/state/pinned
python3 -I "$HERE/../settings/fakes.py" $T/socks > $T/fakes.log 2>&1 &
FP=$!
sleep 0.4

shell() {
	env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter --apps $T/apps \
		--state $T/state --run $T/run --sys $T/sys --power $T/socks/power --launch $T/socks/launch > $T/vshell.log 2>&1 &
	VP=$!
}
ctl() { env -i PATH=/usr/bin $VS --run $T/run --ctl "$1" > $T/$2 2>&1; }
win() { env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T WAYLAND_DISPLAY=wayland-0 $TW win w 200 120 2a5a8a --secs 40 --app-id $1 --title "$2" > /dev/null 2>&1 & }
waitsock() { for i in $(seq 30); do [ -S $T/wayland-0 ] && break; sleep 0.1; done; }

# 1: where the pill of the app with 12 windows is (the same screen and windows as in 2)
printf '7000 quit\n' > $T/s1
HH_SCALE=1 $HH $T /usr/share/fonts/inter $T/s1 1440 900 > $T/hh1.log 2>&1 &
HP=$!; waitsock; shell
sleep 1.5
for i in $(seq 12); do win many "Many $i"; done
sleep 2.5; ctl dump p.txt
wait $HP; kill $VP 2>/dev/null; pkill -f "vtestwin win w 200 120" 2>/dev/null; wait $VP 2>/dev/null
set -- $(grep -a '^item .* app_id many ' $T/p.txt | sed 's/.* at \([0-9]*\) \([0-9]*\) \([0-9]*\) \([0-9]*\)$/\1 \2 \3 \4/')
PX=$(( ${1:-0} + ${3:-0} / 2 )); PY=$(( ${2:-0} + ${4:-0} / 2 ))

# 2: the whole run
cat > $T/s2 <<X
6000 rclick $PX $PY
7500 key 1
19500 type alp
26000 quit
X
rm -f $T/wayland-0 $T/wayland-0.lock $T/run/ctl
HH_SCALE=1 $HH $T /usr/share/fonts/inter $T/s2 1440 900 > $T/hh.log 2>&1 &
HP=$!; T0=$(date +%s%N); waitsock; shell
at() { n=$(( ($1 * 1000000 - ($(date +%s%N) - T0)) / 1000000 )); [ $n -gt 0 ] && sleep $(printf '%d.%03d' $((n / 1000)) $((n % 1000))); }
at 1500; for i in $(seq 12); do win many "Many $i"; done
at 5000; ctl dump d1.txt
at 6800; ctl dump d2.txt
at 8000; for a in $(seq 0 13); do win app$a "A$a 1"; win app$a "A$a 2"; done
at 11500; ctl dump d3.txt
pkill -f -- "--app-id app([0-9]|1[0-3]) " 2>/dev/null
at 13500; ctl dump d4.txt
for a in $(seq 20 29); do win app$a "A$a"; done
at 16500; ctl dump d5.txt
for i in $(seq 40); do ctl "notify app|Card $i|detail $i" n.txt; done
at 18000; ctl dump d6.txt
ctl home h.txt
at 18800; ctl dump d7.txt
at 21000; ctl dump d8.txt
wait $HP; kill $VP $FP 2>/dev/null; pkill -f "vtestwin win w 200 120" 2>/dev/null; wait 2>/dev/null

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
c() { grep -a -c "$2" $T/$1; }
[ "$PX" -gt 0 ] && ok "the pill of the app with 12 windows was found ($PX,$PY)" || bad "no pill for 'many' in p.txt: $(grep -a '^item' $T/p.txt | head -3)"
[ "$(c d1.txt '^win ')" = 12 ] && [ "$(c d1.txt '^item .* app_id many nwin 12 ')" = 1 ] && ok "12 windows of one app: one pill that counts 12" || bad "d1: $(c d1.txt '^win ') windows, $(grep -a 'app_id many' $T/d1.txt)"
[ "$(c d1.txt '^item .* kind 2 .* pinned 1 ')" = 3 ] && ok "the 3 pinned apps have pills" || bad "pinned pills: $(grep -a 'pinned 1' $T/d1.txt | head -3)"
[ "$(c d1.txt '^pinned ')" = 3 ] && ok "and the shell keeps 3 pins" || bad "pins: $(grep -a '^pinned' $T/d1.txt)"
grep -a -q '^home .* ctx 1 ' $T/d2.txt && ok "the right-click menu opens on the pill" || bad "d2: $(grep -a '^home' $T/d2.txt)"
[ "$(c d2.txt '^ctxitem [0-9]* Many ')" = 10 ] && grep -a -q '^ctxitem 10 -$' $T/d2.txt && grep -a -q '^ctxitem 11 Close window$' $T/d2.txt && [ "$(c d2.txt '^ctxitem ')" = 12 ] \
	&& ok "it lists 10 of the 12 windows, a line and \"Close window\" (12 items)" || bad "d2 items: $(grep -a '^ctxitem' $T/d2.txt | tr '\n' ';')"
[ "$(c d3.txt '^win ')" = 40 ] && [ "$(c d3.txt '^item .* kind 2 .* pinned 0 ')" = 15 ] && ok "40 windows of 15 apps: 15 pills besides the pinned ones" || bad "d3: $(c d3.txt '^win ') windows, $(c d3.txt '^item .* kind 2 .* pinned 0 ') pills"
[ "$(c d4.txt '^win ')" = 12 ] && [ "$(c d4.txt '^item .* kind 2 .* pinned 0 ')" = 1 ] && ok "28 closed: 12 windows, one pill" || bad "d4: $(c d4.txt '^win ') windows, $(c d4.txt '^item .* kind 2 .* pinned 0 ') pills"
[ "$(c d5.txt '^win ')" = 22 ] && [ "$(c d5.txt '^item .* kind 2 .* pinned 0 ')" = 11 ] && ok "10 new ones: 22 windows, 11 pills" || bad "d5: $(c d5.txt '^win ') windows, $(c d5.txt '^item .* kind 2 .* pinned 0 ') pills"
grep -a -q '^cards 32 ' $T/d6.txt && [ "$(c d6.txt '^card ')" = 32 ] && ok "40 cards: 32 are kept" || bad "d6: $(grep -a '^cards' $T/d6.txt)"
grep -a -q '^card 0 app | Card 40 | detail 40 ' $T/d6.txt && grep -a -q '^card 31 app | Card 9 | detail 9 ' $T/d6.txt && ok "newest first: Card 40 to Card 9" || bad "d6 order: $(grep -a '^card 0 \|^card 31 ' $T/d6.txt | tr '\n' ';')"
grep -a -q '^homeq \[\] rows [0-9]* sel 0 n 44$' $T/d7.txt && grep -a -q '^homerow 0 Alpha one$' $T/d7.txt && ok "the home menu lists all 44 apps by name" || bad "d7: $(grep -a '^homeq\|^homerow 0' $T/d7.txt | tr '\n' ';')"
grep -a -q '^homeq \[alp\] .* n 4$' $T/d8.txt && grep -a -q '^homerow 0 Alpha one$' $T/d8.txt && grep -a -q '^homerow 1 Alpha two$' $T/d8.txt \
	&& grep -a -q '^homerow 2 Mid alpha two$' $T/d8.txt && grep -a -q '^homerow 3 Zeta alpha$' $T/d8.txt \
	&& ok "\"alp\": the two that start with it, then the two that contain it" || bad "d8: $(grep -a '^homeq\|^homerow' $T/d8.txt | tr '\n' ';')"
! grep -a -l 'no shell to talk to' $T/*.txt > /dev/null && ! grep -a -q 'runtime error\|ERROR: ' $T/vshell.log && ok "the shell answered to the end, nothing from a checker in its log" || bad "$(grep -a -l 'no shell to talk to' $T/*.txt | tr '\n' ' ') $(tail -n 2 $T/vshell.log)"
echo "tables: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
