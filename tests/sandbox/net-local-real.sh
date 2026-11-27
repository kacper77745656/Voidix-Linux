#!/bin/sh
# (2026-11-27) An app set to "Local" in Settings > Apps ("ID local" in /etc/voidix/network; core/vapp/vapp.c: local_only),
# with the real pasta. maintainer choices: the private address ranges are the home network, and no name lookups.
#   on a kernel WITH BPF (the new boot file):
#     1 vapp starts it on its own network ("local only" in its log)
#     2 no nameserver in its resolv.conf, and a name lookup fails
#     3 HTTPS to the internet (by number, 93.184.215.14 is not needed: any public address) fails
#     4 the router (the laptop's default gateway, a private address) answers a TCP connection or refuses it (not a timeout)
#   on a kernel WITHOUT BPF (today's boot file): 1 vapp starts it, 2 it has no card but lo (no network at all), 3 its log says why
# Usage: sh tests/sandbox/net-local-real.sh   (as root, on Voidix, Wi-Fi connected; about 30 s)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /var/tmp/netlocal.XXXXXX)
cc -O2 -Wall -std=gnu11 -o $T/vapp $REPO/core/vapp/vapp.c || { echo "FAIL: vapp does not build"; exit 1; }
mkdir -p $T/state $T/apps $T/etc $T/home/.apps/netlocal
GW=$(awk '$2 == "00000000" { g = $3; printf "%d.%d.%d.%d\n", strtonum("0x" substr(g,7,2)), strtonum("0x" substr(g,5,2)), strtonum("0x" substr(g,3,2)), strtonum("0x" substr(g,1,2)); exit }' /proc/net/route)
echo "$GW" > $T/home/.apps/netlocal/gw
cat > $T/home/.apps/netlocal/probe.sh <<'X'
o=/home/app
ls /sys/class/net > $o/cards.txt
cat /etc/resolv.conf > $o/resolv.txt
getent hosts example.com > $o/dns.txt 2>&1; echo $? >> $o/dns.txt
curl -s -m 6 -o /dev/null -w '%{http_code}' https://1.1.1.1 > $o/https.txt 2>&1; echo " $?" >> $o/https.txt
curl -s -m 6 -o /dev/null telnet://$(cat $o/gw):80 </dev/null >/dev/null 2>&1; echo $? > $o/gw.txt
echo done > $o/done.txt
X
printf 'name = Net local\ncommand = /usr/bin/bash /home/app/probe.sh\n' > $T/apps/netlocal.app
echo "netlocal local" > $T/etc/network
CG=/sys/fs/cgroup/apps-netlocal
: > /run/vapp/netlocal.log 2>/dev/null
VAPP_NET_ETC=$T/etc VAPP_STATE=$T/state VAPP_APPS=$T/apps VAPP_HOME=$T/home VAPP_CGROUP=$CG $T/vapp netlocal
rc=$?
P=$T/home/.apps/netlocal
for i in $(seq 1 40); do [ -f $P/done.txt ] && break; sleep 1; done
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
[ $rc = 0 ] && ok "1 vapp started it: $(grep 'started in' /run/vapp/netlocal.log | tail -1 | sed 's/.*(//; s/)$//')" || bad "1 vapp rc=$rc: $(tail -3 /run/vapp/netlocal.log)"
if grep -q "has no BPF" /run/vapp/netlocal.log; then
	[ "$(cat $P/cards.txt | tr '\n' ' ')" = "lo " ] && ok "2 no BPF in this kernel: it has no card but lo" || bad "2 cards: $(cat $P/cards.txt | tr '\n' ' ')"
	ok "3 its log says why: $(grep 'has no BPF' /run/vapp/netlocal.log | tail -1 | sed 's/^vapp: //')"
else
	! grep -q nameserver $P/resolv.txt && [ "$(tail -1 $P/dns.txt)" != 0 ] && ok "2 no nameserver, lookups fail" || bad "2 resolv: $(cat $P/resolv.txt) dns: $(cat $P/dns.txt | tr '\n' ' ')"
	case "$(cat $P/https.txt)" in "000 "*) ok "3 the internet is out of reach ($(cat $P/https.txt))";; *) bad "3 https: $(cat $P/https.txt)";; esac
	r=$(cat $P/gw.txt); [ "$r" = 0 ] || [ "$r" = 7 ] && ok "4 the router $GW answers (curl exit $r: 0 open, 7 refused)" || bad "4 router $GW: curl exit $r (28 = timed out: dropped)"
fi
[ -d $CG ] && echo 1 > $CG/netlocal/cgroup.kill 2>/dev/null; sleep 0.5; rmdir $CG/netlocal/net $CG/netlocal $CG 2>/dev/null
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
