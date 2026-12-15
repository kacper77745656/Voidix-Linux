#!/bin/sh
# (2026-12-15) The look redesign, step 5: auto-hide (look file "autohide 1" with "opacity 0"; vshell bar.c bar_autohide,
# vcomp panel.c set_reveal / reveal, wm.c maximised windows down to the bottom edge).
# hh 1440 x 900 scale 1, with vshell (the pills) and one 700 x 500 window at 370,200 (its maximise button 409,218):
#   - nothing maximised: the pill shows;
#   - maximised: the window reaches the bottom edge (y + h = 900) and the pill hides;
#   - the pointer where the pill sits (720,880): it shows; the pointer away (720,400): it hides again;
#   - the Windows key opens the start menu: the pill shows; again (menu closed): it hides.
# Then with "opacity 50" (auto-hide asked for but the pill not see-through): maximised it stops above the pill, which shows.
# Usage: B=~/vwork/plain sh tests/vcomp-headless/autohide.sh   (after bd.sh plain and bhh.sh plain)
B=${B:-$HOME/vwork/plain}
HH=${HH:-$B/hh}; TW=${TW:-$B/desktop/vtestwin/vtestwin}; VS=${VS:-$B/desktop/vshell/vshell}
T=$(mktemp -d /tmp/claude-0/autohide.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
run() {
D=$T/$1; mkdir -p $D/sock $D/look $D/state $D/sys $D/apps $D/run
printf 'anim off\nopacity %s\nautohide 1\n' $2 > $D/look/look
cat > $D/script <<S
2600 info
2800 click 409 218
3400 info
3600 move 720 880
4000 info
4200 move 720 400
4600 info
4800 key 125
5200 info
5400 key 125
5800 info
6000 quit
S
HH_NO_GRAB=1 HH_LOOK=$D/look $HH $D/sock /usr/share/fonts/inter $D/script 1440 900 > $D/hh.log 2>&1 &
HP=$!
for k in 1 2 3 4 5 6 7 8 9 10; do [ -S $D/sock/wayland-0 ] && break; sleep 0.2; done
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 $VS --test --fonts /usr/share/fonts/inter \
	--apps $D/apps --state $D/state --run $D/run --sys $D/sys --look $D/look > $D/vshell.log 2>&1 &
SP=$!
sleep 1
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$D/sock WAYLAND_DISPLAY=wayland-0 timeout 8 $TW win t 700 500 336699 --secs 7 --app-id ah > $D/tw.log 2>&1 &
TP=$!
wait $HP; kill $TP $SP 2> /dev/null; wait 2> /dev/null
grep "hh: bar panels" $D/hh.log | awk '{ print ($6 == $4 + 0 && $4 + 0 > 0) ? "shown" : ($6 == 0 ? "hidden" : "part") }' > $D/bar.txt
grep "hh: frame 't'" $D/hh.log | sed "s/.*'t' //" > $D/frame.txt
}
st() { sed -n "$1p" $D/bar.txt; }
fr() { sed -n "$1p" $D/frame.txt; }
bottom() { set -- $(echo "$1" | tr ',x' '  '); echo $(($2 + $4)); }

run on 0
[ "$(st 1)" = shown ] && ok "nothing maximised: the pill shows" || bad "nothing maximised: $(st 1)"
[ "$(bottom "$(fr 2)")" = 900 ] && ok "maximised: down to the bottom edge ($(fr 2))" || bad "maximised: $(fr 2)"
[ "$(st 2)" = hidden ] && ok "maximised: the pill hides" || bad "maximised: the pill is $(st 2)"
[ "$(st 3)" = shown ] && ok "the pointer where the pill sits: it shows" || bad "pointer on the pill's place: $(st 3)"
[ "$(st 4)" = hidden ] && ok "the pointer away: it hides again" || bad "pointer away: $(st 4)"
[ "$(st 5)" = shown ] && ok "the Windows key (start menu open): it shows" || bad "Windows key: $(st 5)"
[ "$(st 6)" = hidden ] && ok "start menu closed: it hides" || bad "start menu closed: $(st 6)"
grep -q "ERROR: AddressSanitizer\|runtime error" $D/hh.log && bad "on: sanitizer reports" || ok "on: no sanitizer reports"

run seen 50
b=$(bottom "$(fr 2)")
[ -n "$(fr 2)" ] && [ $b -lt 870 ] && ok "pill not see-through: maximised stops above it (bottom $b)" || bad "pill not see-through: $(fr 2)"
[ "$(st 2)" = shown ] && [ "$(st 4)" = shown ] && ok "pill not see-through: it stays shown" || bad "pill not see-through: $(st 2) / $(st 4)"
echo "$pass passed, $fail failed  (files in $T)"
[ $fail = 0 ]
