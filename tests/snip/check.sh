#!/bin/sh
# Runs the Snipping app's headless tests (run.sh, scripts/s*.txt) and checks the pictures they leave. Usage: check.sh [N ...]
# Needs the dev root /home/claude/build/vroot with hh built from the current sources (sh build-hh.sh) and vsnip built (dev root make).
V=/home/claude/build/vroot/work
HERE=$(cd "$(dirname "$0")" && pwd)
P="python3 -I $HERE/pngcheck.py"
D="$V/shome/Gallery/Pictures/Screenshots"
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
t() { [ -z "$ONLY" ] || echo " $ONLY " | grep -q " $1 "; }
run() { sh $HERE/run.sh "$@" > /tmp/claude-0/s10/run.log 2>&1; }
chk() { desc=$1; shift; "$@" > /tmp/claude-0/s10/chk.log 2>&1 && ok "$desc" || { bad "$desc"; head -3 /tmp/claude-0/s10/chk.log; }; }
ONLY="$*"
mkdir -p /tmp/claude-0/s10

if t 1; then
run s1.txt 10 key
chk "1: Win+Shift+S, drag: Screenshot 1.png is exactly that part of the frozen screen" $P crop "$D/Screenshot 1.png" $V/grab-1.ppm 600 400 800 500
chk "1: the clipboard holds the same PNG" $P same "$D/Screenshot 1.png" $V/clip1.png
grep -q "Saved" $V/vsnip1.log && ok "1: the app says it saved" || bad "1: the app says it saved"
grep -q "connection ended" $V/vsnip1.log && bad "1: the app quit by itself" || ok "1: the app quit by itself"
fi
if t 2; then
run s2.txt 15 key
[ "$(ls "$D" | wc -l)" = 2 ] && ok "2: Esc saved nothing; two snips, two files" || bad "2: Esc saved nothing; two snips, two files"
chk "2: Screenshot 1.png (second key press) is its area" $P crop "$D/Screenshot 1.png" $V/grab-2.ppm 800 600 400 400
chk "2: Screenshot 2.png (third key press) is its area" $P crop "$D/Screenshot 2.png" $V/grab-3.ppm 200 200 400 200
chk "2: the clipboard holds Screenshot 2.png" $P same "$D/Screenshot 2.png" $V/clip2.png
chk "2: the overlay is gone after Esc" cmp $V/s2-a.ppm $V/s2-b.ppm
[ "$(wc -l < $V/launch.log)" = 3 ] && ok "2: the key started the app three times (it quit each time)" || bad "2: the key started the app three times"
fi
if t 3; then
run s3.txt 16 win
chk "3: window, Full screen: the whole screen" $P whole "$D/Screenshot 1.png" $V/grab-1.ppm
chk "3: window, 3 s delay, Full screen: the whole screen" $P whole "$D/Screenshot 2.png" $V/grab-2.ppm
chk "3: window, Area, drag: that part of the screen" $P crop "$D/Screenshot 3.png" $V/grab-3.ppm 400 300 600 400
for n in 1 2 3; do chk "3: clipboard after snip $n" $P same "$D/Screenshot $n.png" $V/clip$n.png; done
fi
if t 4; then
run s4.txt 5 deny
grep -q "refused" /tmp/claude-0/s10/hh.log && ok "4: another program is refused" || bad "4: another program is refused"
fi
[ $fails = 0 ] && echo "all good" || { echo "$fails failed"; exit 1; }
