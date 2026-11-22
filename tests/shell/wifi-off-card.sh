#!/bin/sh
# (2026-11-22) The card for vpower's Wi-Fi search time limit: the real vshell (built with the host's libraries by
# /home/claude/build/bd.sh asan) in the headless compositor, with a fake vpower that sends "notice wifi-off 10" and the
# Wi-Fi state "paused -". Checks (dump lines "card N ICON | TITLE | DETAIL"): one card with the Wi-Fi-off icon, the title and
# the minutes; the quick panel's Wi-Fi state is "paused"; a second notice makes a second card; "notice wifi-off 1" says "minute".
# Usage: sh tests/shell/wifi-off-card.sh   (after bd.sh asan and bhh.sh asan)
B=${B:-/home/claude/build/work-asan}
HH=${HH:-$B/hh}; VS=${VS:-$B/desktop/vshell/vshell}
T=$(mktemp -d /tmp/claude-0/wifi-card.XXXXXX); mkdir -p $T/sock $T/run $T/state $T/sys $T/apps; chmod 777 $T $T/sock
printf '20000 quit\n' > $T/script
ASAN_OPTIONS=detect_leaks=0 $HH $T/sock /usr/share/fonts/inter $T/script 1440 900 > $T/hh.log 2>&1 &
HP=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S $T/sock/wayland-0 ] && break; sleep 0.2; done
# the fake vpower: on connect the usual state, then the lines it is told through a FIFO
mkfifo $T/say
python3 -I - $T/power $T/say <<'P' > $T/power.log 2>&1 &
import socket, sys, os, threading
srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); srv.bind(sys.argv[1]); srv.listen(1)
c, _ = srv.accept()
c.sendall(b"volume 40 0\nbrightness 8 16\nairplane 0\nidle 0 0\npowersaver 0\nmic 0\nwifi waiting -\n")
threading.Thread(target=lambda: [None for _ in iter(lambda: c.recv(4096), b"")], daemon=True).start()
with open(sys.argv[2]) as f:
    for line in f:
        c.sendall(line.encode())
P
PP=$!
sleep 0.5
env -i PATH=/usr/bin XDG_RUNTIME_DIR=$T/sock WAYLAND_DISPLAY=wayland-0 ASAN_OPTIONS=detect_leaks=0 $VS --test --fonts /usr/share/fonts/inter --apps $T/apps --state $T/state --run $T/run --sys $T/sys --power $T/power > $T/vshell.log 2>&1 &
VP=$!
exec 3>$T/say
sleep 3
dump() { env -i PATH=/usr/bin ASAN_OPTIONS=detect_leaks=0 $VS --run $T/run --ctl dump 2>&1 > $T/$1.txt; }
dump d0
printf 'wifi paused -\nnotice wifi-off 10\n' >&3; sleep 1; dump d1
printf 'notice wifi-off 1\n' >&3; sleep 1; dump d2
exec 3>&-
kill $VP $PP $HP 2>/dev/null; wait 2>/dev/null
pass=0; fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
n() { grep -a -c '^card ' $T/$1.txt; }
[ "$(n d0)" = 0 ] && ok "no card before the notice" || bad "d0: $(grep -a '^card' $T/d0.txt)"
[ "$(n d1)" = 1 ] && grep -a -q "^card .*wifi-off | Wi-Fi turned off | No saved network was found for 10 minutes\. It comes on again when you unlock, or with the Wi-Fi tile\." $T/d1.txt \
	&& ok "\"notice wifi-off 10\": one card, Wi-Fi-off icon, the title and \"10 minutes\"" || bad "d1: $(grep -a '^card' $T/d1.txt)"
grep -a -q "wifi paused" $T/d1.txt && ok "the shell's Wi-Fi state is \"paused\" (the tile shows Off)" || bad "Wi-Fi state: $(grep -a -i wifi $T/d1.txt | head -3)"
[ "$(n d2)" = 2 ] && grep -a -q "found for 1 minute\. " $T/d2.txt && ok "a second notice makes a second card; 1 says \"minute\"" || bad "d2: $(grep -a '^card' $T/d2.txt)"
grep -q 'ERROR: \|runtime error' $T/vshell.log && bad "the memory checker: $(grep -m1 'ERROR: \|runtime error' $T/vshell.log)" || ok "nothing found by the memory checker"
echo "Wi-Fi off card: $pass passed, $fail failed (files in $T)"
[ "$fail" = 0 ]
