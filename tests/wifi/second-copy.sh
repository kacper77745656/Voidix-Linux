#!/bin/sh
# vwifi started by hand while the service runs must not touch the card or the service's socket. Runs in a network and a /run of its own,
# where there is no Wi-Fi card. usage: sh tests/wifi/second-copy.sh PATH-TO-vwifi   (as root)
set -u
V=$(realpath "$1") fails=0
[ "${2:-}" = inside ] || exec unshare -n -m sh "$0" "$V" inside
mount --make-rprivate / && mount -t tmpfs tmpfs /run && mount -t tmpfs tmpfs /var/lib/voidix && mkdir -p /run/vwifi /var/lib/voidix/wifi || exit 1
ok() { if [ "$2" = "$3" ]; then echo "PASS  $1"; else echo "FAIL  $1 ($2, expected $3)"; fails=$((fails + 1)); fi; }
timeout 5 "$V" status > /run/out 2>&1; ok "with an argument it refuses" $? 2
ok "... before it makes its socket" "$(ls /run/vwifi | wc -l)" 0
"$V" > /run/first 2>&1 & first=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -S /run/vwifi/control ] && break; sleep 0.2; done
i=$(stat -c %i /run/vwifi/*)
timeout 5 "$V" > /run/out 2>&1; ok "a second copy ends" $? 1
ok "... and says why" "$(grep -c 'runs already' /run/out)" 1
ok "the first one still has its socket" "$(stat -c %i /run/vwifi/*)" "$i"
kill -0 $first 2>/dev/null; ok "... and still runs" $? 0
kill -9 $first; wait $first 2>/dev/null
"$V" > /run/first 2>&1 & first=$!
sleep 1; kill -0 $first 2>/dev/null; ok "after a crash (the old socket is left over) it starts" $? 0
kill $first; wait $first 2>/dev/null
[ $fails = 0 ] && echo "all passed" || { echo "$fails FAILED"; exit 1; }
