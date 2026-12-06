#!/bin/sh
# (2026-12-06, desktop review item 7) vcomp lays a window's title out once, not every frame it draws the window, and draws
# nothing of a window (frame, title bar, picture) where the frame does not draw. Writer runs in hh (GPU-texture path, 2880 x
# 1800 at scale 2); "scenecheck X Y W H" draws the whole screen once, then that part as a frame would, and compares the part
# to the whole; "titles" says how many titles were drawn and how many times text_layout ran since the last one (hh is
# linked with --wrap=text_layout, tools/voidix/bhh.sh):
#   - the whole screen: the title is laid out once, then drawn by both renders;
#   - again, and a corner away from the window, a part of the page, the title bar: nothing is laid out again; the title is
#     drawn only by the renders whose part holds the title bar;
#   - a key typed: Writer's title gets its " *", and it is laid out again, once;
#   - every part drawn is the same as the whole screen there (nothing outside a part is needed inside it).
# Usage: B=~/vwork/plain sh tests/vcomp-headless/titles.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; VW=${VW:-$B/desktop/vapps/vwriter}
T=$(mktemp -d /tmp/claude-0/titles.XXXXXX); mkdir -p $T/sock $T/home
cat > $T/script <<'S'
2600 titles start
2700 scenecheck 0 0 2880 1800
2800 titles whole
2900 scenecheck 0 0 2880 1800
3000 titles whole-again
3100 scenecheck 2600 1600 200 200
3200 titles corner
3300 scenecheck 1200 1000 100 100
3400 titles page
3500 scenecheck 800 60 100 240
3600 titles title-bar
3700 move 1350 500
3800 type x
4200 info
4300 titles typed
4400 scenecheck 0 0 2880 1800
4500 titles retitled
4600 scenecheck 800 60 100 240
4700 titles title-bar-again
5000 quit
S
HH_GPU_TEX=1 HH_SCALE=2 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 HOME=$T/home timeout 20 $VW > $T/app.log 2>&1 &
AP=$!
wait $HP; kill $AP 2>/dev/null; wait 2>/dev/null

pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
got() { sed -n "s/^hh: titles $1 //p" $T/hh.log; }   # "drawn N laid-out M"
want() { [ "$(got $1)" = "$2" ] && ok "$3 ($2)" || bad "$3: '$(got $1)', wanted '$2'"; }
want whole "drawn 2 laid-out 1" "the whole screen: the title laid out once, drawn by both renders"
want whole-again "drawn 2 laid-out 0" "again: not laid out again"
want corner "drawn 1 laid-out 0" "a corner away from the window: its title not drawn there"
want page "drawn 1 laid-out 0" "a part of the page: the title bar not drawn there"
want title-bar "drawn 2 laid-out 0" "the title bar: its title drawn"
want retitled "drawn 2 laid-out 1" "a key typed, the title changed (\"$(sed -n "s/^hh: window '\(.*\)' app_id .*/\1/p" $T/hh.log | tail -n 1)\"): laid out again once"
want title-bar-again "drawn 2 laid-out 0" "the title bar again: not laid out again"
n=$(grep -c '^hh: scenecheck .* 0 pixels differ$' $T/hh.log)
[ "$n" = 7 ] && ok "every part drawn is the same as the whole screen there (7 of 7)" || bad "parts that differ: $(grep '^hh: scenecheck' $T/hh.log | grep -v ' 0 pixels differ$' | head -n 3)"
echo "titles: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
