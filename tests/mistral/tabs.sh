#!/bin/sh
# (2026-11-20) Mistral's tabs (kit 2) with the stand-in engine in the headless compositor. The stand-in treats an address
# "https://fake.open/ADDRESS" as a page that opens a new one (as a link to a new window does) and "https://fake.close" as a
# page that closes itself (typed as fake.open/two.org and fake.close; the test types in pieces: the text field takes at
# most 16 keys per picture, and the harness types a whole line at once). maintainer choices: a new tab is empty with the address bar ready, a page's new tab comes right after it and is
# shown at once, closing the last tab leaves an empty one.
# Usage: sh tests/mistral/tabs.sh   (after /home/claude/build/bhh.sh asan and bd.sh asan mistral/mistral-fake)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; M=${M:-$B/desktop/mistral/mistral-fake}
T=/tmp/claude-0/mistral-tabs; rm -rf $T; mkdir -p $T/sock $T/home
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
# The window is at 120,62 (1200x800, logical); the tabs row's middle is at y 85; with 3 tabs each is 220 wide from x 128.
cat > $T/script <<S
2500 type fake.open/
2550 type two.org
2600 key 28
3000 chord 29 20
3200 type three.org
3300 key 28
3600 shot $T/three.ppm
3800 chord 29 2
4100 click 450 85
4400 chord 29 17
4700 chord 29 38
4800 type fake.close
4900 key 28
5300 chord 29 17
5600 chord 29 17
5900 info
6200 quit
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
grep -v "^fake: \(place\|key\|focus\|active\|selection\|keymap\|init\|[0-9]\)" $L > $T/steps.log
step() { grep -n "$1" $T/steps.log | head -1 | cut -d: -f1; }
grep -q "^fake: new page opened by another$" $L && grep -q "^fake: page asks for a new page: given$" $L && ok "a page that opens a new one gets a tab" || bad "no tab for the page's new one"
a=$(step "^fake: load https://two.org$"); b=$(step "^fake: show (empty)$")
grep -q "^fake: load https://two.org$" $L && ok "the new tab loads its page" || bad "the new tab did not load"
grep -q "^fake: load https://three.org$" $L && ok "Ctrl+T: an empty tab with the address bar ready (typing went into its bar)" || bad "Ctrl+T then typing: $(grep 'fake: load' $L | tail -1)"
[ "$(grep -c '^fake: show (empty)$' $L)" -ge 3 ] && ok "Ctrl+1 goes back to the first (empty) tab" || bad "Ctrl+1: $(grep 'fake: show' $L | tr '\n' '|')"
grep -q "^fake: show https://two.org$" $L && ok "a click on the second tab shows it" || bad "the click on a tab: $(grep 'fake: show' $L | tr '\n' '|')"
grep -q "^fake: page closed https://two.org$" $L && ok "Ctrl+W closes the current tab" || bad "Ctrl+W: $(grep 'page closed' $L | tr '\n' '|')"
[ "$(grep -B1 '^fake: page closed https://two.org$' $T/steps.log | head -1)" = "fake: show (empty)" ] && ok "closing a tab a page opened goes back to the tab that opened it" || bad "after closing two.org: $(grep -B1 '^fake: page closed https://two.org$' $T/steps.log | head -1)"
grep -q "^fake: page closes itself$" $L && [ "$(grep -c '^fake: page closed' $L)" -ge 2 ] && ok "a page that closes itself closes its tab" || bad "the self-closing page: $(grep 'page clos' $L | tr '\n' '|')"
n=$(grep -c "^fake: page closed" $L)
grep -q "mapped=1" $T/hh.log && [ "$n" -ge 5 ] && ok "closing the last tab leaves Mistral open with an empty tab ($n closed)" || bad "after closing everything: window $(grep -c 'mapped=1' $T/hh.log), $n closed"
# (the very last "page closed" is Mistral ending when the test's compositor quits)
[ "$(grep '^fake: show' $T/steps.log | tail -1)" = "fake: show (empty)" ] && ok "and the tab shown is an empty one" || bad "the tab shown last: $(grep '^fake: show' $T/steps.log | tail -1)"
grep -aq "ERROR: AddressSanitizer\|runtime error" $T/hh.log $L && bad "sanitizer reports" || ok "no sanitizer reports"
echo "mistral tabs: $pass passed, $fail failed"
[ $fail = 0 ]
