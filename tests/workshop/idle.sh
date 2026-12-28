#!/bin/bash
# Workshop does nothing while nothing happens: how often it and its helpers wake up in 4 seconds, with a manager that waits, after the
# caret has stopped blinking. About 20 seconds. After bd.sh plain vapps/vworkshop and bhh.sh plain.
S=$(cd "$(dirname "$0")" && pwd); export OUT=$(mktemp -d /tmp/workshop-idle.XXXXXX); trap 'rm -rf "$OUT"' EXIT
mkdir $OUT/w; DIR=$OUT/w CHECK=0 bash $S/window.sh 2880x1800 "1000 type hello
1200 key 28
18500 quit" &
sleep 13
T=$OUT/w/ws
wakes() { for p in "$@"; do awk '/ctxt/ { n += $2 } END { print n }' /proc/$p/task/*/status; done | awk '{ n += $1 } END { print n + 0 }'; }
APPS=$(pgrep -x vworkshop | while read p; do tr '\0' '\n' < /proc/$p/environ 2>/dev/null | grep -q "^WORKSHOP_HOME=$T\$" && echo $p; done; pgrep -f "vworkshop mcp $T")
[ $(echo $APPS | wc -w) = 2 ] || { echo "FAIL: not two processes (window and helper): $APPS"; wait; exit 1; }
a=$(wakes $APPS); sleep 4; b=$(wakes $APPS); wait
echo "woke up $((b - a)) times in 4 seconds"; [ $((b - a)) -le 1 ]
