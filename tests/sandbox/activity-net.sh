#!/bin/sh
# (2026-11-27) Activity's Network column (desktop/vapps/activity.c: sample_net). Runs two made-up apps with vapp in the real
# apps group (so Activity sees them) and reads `vactivity --print`:
#   1 "nettraffic" is allowed the internet (its own network through pasta) and fetches a page again and again: its line shows
#     down / up speeds and the download is more than 0 KB/s
#   2 "netoff" is not allowed the internet: its line says "off"
#   3 a trusted-style app on the laptop's network (/etc/voidix/ID-host-network keeps it there): "not counted"
# Usage: sh tests/sandbox/activity-net.sh   (as root, on Voidix, Wi-Fi connected, after bd.sh plain; B = the build folder)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /var/tmp/actnet.XXXXXX)
cc -O2 -Wall -std=gnu11 -o $T/vapp $REPO/core/vapp/vapp.c || { echo "FAIL: vapp does not build"; exit 1; }
mkdir -p $T/state $T/apps $T/etc $T/home
for a in nettraffic netoff nethost; do mkdir -p $T/home/.apps/$a; done
cat > $T/home/.apps/nettraffic/loop.sh <<'X'
end=$(( $(date +%s) + 25 )); while [ $(date +%s) -lt $end ]; do curl -s -m 5 -o /dev/null https://example.com; sleep 0.2; done
X
printf 'sleep 25\n' > $T/home/.apps/netoff/loop.sh
printf 'sleep 25\n' > $T/home/.apps/nethost/loop.sh
for a in nettraffic netoff nethost; do printf 'name = %s\ncommand = /usr/bin/bash /home/app/loop.sh\n' $a > $T/apps/$a.app; done
printf 'nettraffic allow\nnetoff deny\nnethost allow\n' > $T/etc/network
: > $T/etc/nethost-host-network
for a in nettraffic netoff nethost; do
	VAPP_NET_ETC=$T/etc VAPP_STATE=$T/state VAPP_APPS=$T/apps VAPP_HOME=$T/home $T/vapp $a || echo "vapp $a failed: $(tail -2 /run/vapp/$a.log)"
done
sleep 4
VACTIVITY_APPDIR=$T/apps $B/desktop/vapps/vactivity --print > $T/print.txt 2>&1
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
l=$(grep "^  nettraffic " $T/print.txt)
echo "$l" | grep -q "network [0-9.]* [KMG]B/s / [0-9.]* [KMG]B/s" && ! echo "$l" | grep -q "network 0 KB/s /" && ok "1 nettraffic: $(echo "$l" | sed 's/.*network //; s/ *(.*//')" || bad "1 nettraffic: $l"
grep "^  netoff " $T/print.txt | grep -q "network off" && ok "2 netoff: off" || bad "2 netoff: $(grep '^  netoff ' $T/print.txt)"
grep "^  nethost " $T/print.txt | grep -q "network not counted" && ok "3 nethost: not counted" || bad "3 nethost: $(grep '^  nethost ' $T/print.txt)"
for a in nettraffic netoff nethost; do echo 1 > /sys/fs/cgroup/apps/$a/cgroup.kill 2>/dev/null; done
sleep 0.5
for a in nettraffic netoff nethost; do rmdir /sys/fs/cgroup/apps/$a/net /sys/fs/cgroup/apps/$a 2>/dev/null; done
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
