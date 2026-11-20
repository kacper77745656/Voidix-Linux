#!/bin/sh
# (2026-11-20) Mistral's own part (the window, the address bar, the keys and the mouse) with the stand-in engine
# (desktop/mistral/engine_fake.c, no WebKit: it cannot be built in the workspace) in the headless compositor. The stand-in
# writes what the page is told ("fake: load ...", "fake: key ...") to its log.
#   - it starts with an empty page and the address bar ready: typing goes into the bar, not to the page;
#   - an address is loaded as https://..., anything with a space is a Brave Search;
#   - a click on the page gives the page the keys; then keys, the wheel, Alt+Left and F5 reach it.
# Usage: sh tests/mistral/ui.sh   (after /home/claude/build/bhh.sh asan and bd.sh asan mistral/mistral-fake)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; M=${M:-$B/desktop/mistral/mistral-fake}
T=/tmp/claude-0/mistral-ui; rm -rf $T; mkdir -p $T/sock $T/home
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
# Logical screen 1440x900 (scale 2); the 1200x800 window is placed at 120,62: the address bar's middle is at 420,125, the
# page starts at y 149.
cat > $T/script <<S
2500 type example.org
2700 key 28
3200 click 420 125
3400 type hello world
3600 key 28
4200 click 720 500
4500 type a
4800 wheel 1
5000 chord 56 105
5300 key 63
5600 shot $T/shot.ppm
5800 info
6000 quit
S
HH_SCALE=2 ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 2880 1800 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.1; done
env -i PATH=/usr/bin HOME=$T/home XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 VWIN_FONTS=/usr/share/fonts/inter \
	ASAN_OPTIONS=detect_leaks=0 $M > $T/m.log 2>&1 &
MP=$!
wait $HP
kill $MP 2>/dev/null; sleep 0.3
L=$T/m.log
grep -q "window mapped at 120,62 size 1200x800" $T/hh.log && ok "the window is 1200x800 at 120,62" || bad "the window is elsewhere: $(grep 'window mapped' $T/hh.log)"
grep -q "^fake: load https://example.org$" $L && ok "example.org loads as https://example.org" || bad "example.org: $(grep 'fake: load' $L | head -1)"
grep -q "^fake: load https://search.brave.com/search?q=hello%20world$" $L && ok "words go to Brave Search" || bad "hello world: $(grep 'fake: load' $L | sed -n 2p)"
n=$(grep -c "^fake: key " $L)
grep -q "^fake: key 30 down" $L && ok "after a click on the page, a key reaches the page" || bad "the key 'a' did not reach the page"
grep -q "^fake: key 18 down\|^fake: key 45 down" $L && bad "letters typed into the address bar reached the page" || ok "letters typed into the address bar stay in the bar"
grep -q "^fake: pointer down .* button 272" $L && ok "the click reaches the page (left button)" || bad "no click on the page"
grep -q "^fake: scroll " $L && ok "the wheel scrolls the page" || bad "no scrolling"
grep -q "^fake: back" $L && ok "Alt+Left goes back" || bad "Alt+Left did not go back"
grep -q "^fake: reload" $L && ok "F5 reloads" || bad "F5 did not reload"
[ -z "$(ls -A $T/home/.mistral 2>/dev/null)" ] && ok "nothing written to the data folder by Mistral itself" || bad "files in the data folder: $(ls -A $T/home/.mistral)"
[ "$(grep -c '^fake: glib timer ran$' $L)" = 3 ] && ok "GLib's ordinary sources run next to the window (WebKit's work)" || bad "GLib's own timer ran $(grep -c '^fake: glib timer ran$' $L) times (wanted 3): the window's source starves the others"
grep -aq "ERROR: AddressSanitizer\|runtime error" $T/hh.log $L && bad "sanitizer reports" || ok "no sanitizer reports"
echo "mistral ui: $pass passed, $fail failed"
[ $fail = 0 ]
