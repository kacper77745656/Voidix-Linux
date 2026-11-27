#!/bin/sh
# (2026-11-25; first run 2026-11-27 on the m24 boot file: 7 checks pass) The real pasta behind an allowed app's
# own network (core/vapp/vapp.c; the fake-pasta test is net-private.sh). Runs vapp as root with a made-up allowed app and looks
# at what the app sees from inside its sandbox:
#   1 /dev/net/tun and /usr/bin/pasta exist (else this test is meaningless)
#   2 the app has a tap card with the made-up hardware address 02:00:00:56:58:01 and the made-up address 10.0.2.15 and no
#     wlan card (so not the Wi-Fi card's real address)
#   3 a name is looked up (resolv.conf 10.0.2.3 -> pasta -> vdns on the host)
#   4 a web page is fetched over HTTPS (curl), so connections really go out
#   5 the host's loopback is out of reach: 127.0.0.1:53 (vdns) refuses inside the sandbox, and so does the gateway 10.0.2.2:53
#   6 (2026-11-27) the laptop's own Wi-Fi address is out of reach: a listener on all addresses, port 47011, on the host is not
#     reached through that address (vapp's BPF filter on pasta's group; on a kernel without BPF this check is skipped)
#   7 (2026-11-27) IPv6: the app has the made-up fd00:5658:2::15; where the laptop has a global IPv6 address, HTTPS to
#     Cloudflare's IPv6 address works; where it has none, that try fails within 3 s (no hang that slows apps down)
# Usage: sh tests/sandbox/net-private-real.sh   (as root, on Voidix, with Wi-Fi connected; about 30 s)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /var/tmp/netreal.XXXXXX)
[ -c /dev/net/tun ] && [ -x /usr/bin/pasta ] || { echo "SKIP: needs /dev/net/tun (new boot file) and /usr/bin/pasta (package passt)"; exit 2; }
cc -O2 -Wall -std=gnu11 -o $T/vapp $REPO/core/vapp/vapp.c || { echo "FAIL: vapp does not build"; exit 1; }
mkdir -p $T/state $T/apps $T/etc $T/home
mkdir -p $T/home/.apps/netreal
cat > $T/home/.apps/netreal/probe.sh <<'X'
o=/home/app
for c in /sys/class/net/*; do echo $(basename $c) $(cat $c/address 2>/dev/null); done > $o/cards.txt
grep -E '10[.]0[.]2[.]' /proc/net/fib_trie > $o/addr.txt 2>&1
getent hosts example.com > $o/dns.txt 2>&1
curl -s -m 15 -o /dev/null -w '%{http_code}' https://example.com > $o/https.txt 2>&1
curl -s -m 3 telnet://127.0.0.1:53 </dev/null >/dev/null 2>&1 && echo open > $o/loop.txt || echo refused > $o/loop.txt
curl -s -m 3 telnet://10.0.2.2:53 </dev/null >/dev/null 2>&1 && echo open > $o/gw.txt || echo refused > $o/gw.txt
curl -s -m 4 telnet://$(cat $o/lanip):47011 </dev/null >/dev/null 2>&1; echo $? > $o/lan.txt
cat /proc/net/if_inet6 > $o/v6addr.txt 2>&1
s=$(date +%s); curl -6 -s -m 10 -o /dev/null -w '%{http_code}' https://[2606:4700:4700::1111]/ > $o/v6.txt 2>&1; echo " $? $(( $(date +%s) - s ))" >> $o/v6.txt
echo done > $o/done.txt
sleep 1
X
printf 'name = Net probe\ncommand = /usr/bin/bash /home/app/probe.sh\n' > $T/apps/netreal.app
echo "netreal allow" > $T/etc/network
CG=/sys/fs/cgroup/apps-netreal
# 6: the host's own (non-loopback) IPv4 address, and something listening on all addresses there
awk '/32 host LOCAL/ { print p } { p = $2 }' /proc/net/fib_trie | grep -v '^127[.]' | head -1 > $T/home/.apps/netreal/lanip
python3 -c 'import socket,time; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); s.bind(("0.0.0.0",47011)); s.listen(); s.settimeout(40)
try: s.accept(); open("'$T'/reached","w").write("yes")
except Exception: pass' &
LP=$!
VAPP_NET_ETC=$T/etc VAPP_STATE=$T/state VAPP_APPS=$T/apps VAPP_HOME=$T/home VAPP_CGROUP=$CG $T/vapp netreal
rc=$?
for i in $(seq 1 60); do [ -f $T/home/.apps/netreal/done.txt ] && break; sleep 1; done
P=$T/home/.apps/netreal
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
[ $rc = 0 ] && ok "1 vapp started the app" || bad "1 vapp rc=$rc: $(tail -3 /run/vapp/netreal.log)"
HOSTMAC=$(cat /sys/class/net/wlan0/address 2>/dev/null)
[ "$(wc -l < $P/cards.txt)" = 2 ] && ! grep -qi "$HOSTMAC" $P/cards.txt && ok "2 the app sees lo and one card, not the host's hardware address ($(grep -v '^lo' $P/cards.txt | tr '\n' ' '))" || bad "2 cards (host's is $HOSTMAC): $(cat $P/cards.txt 2>&1 | tr '\n' ';')"
grep -q "02:00:00:56:58:01" $P/cards.txt && ok "2 the card has the made-up MAC" || bad "2 the card does not have the made-up MAC 02:00:00:56:58:01"
[ -s $P/addr.txt ] && ok "2 the app has 10.0.2.x" || bad "2 addresses: $(cat $P/addr.txt 2>&1)"
grep -q "example.com" $P/dns.txt && ok "3 a name is looked up through 10.0.2.3 (vdns)" || bad "3 dns: $(cat $P/dns.txt 2>&1)"
[ "$(cat $P/https.txt 2>&1)" = 200 ] && ok "4 HTTPS works" || bad "4 https: $(cat $P/https.txt 2>&1)"
[ "$(cat $P/loop.txt 2>&1)" = refused ] && [ "$(cat $P/gw.txt 2>&1)" = refused ] && ok "5 the host's 127.0.0.1:53 and the gateway are out of reach" || bad "5 loopback: $(cat $P/loop.txt 2>&1) gateway: $(cat $P/gw.txt 2>&1)"
if grep -q "has no BPF" /run/vapp/netreal.log; then echo "skip 6 this kernel has no BPF (the new boot file brings it)"
elif [ ! -f $T/reached ] && [ "$(cat $P/lan.txt 2>&1)" != 0 ]; then ok "6 the laptop's own address $(cat $P/lanip) is out of reach (curl exit $(cat $P/lan.txt))"
else bad "6 the app reached the listener on $(cat $P/lanip):47011"; fi
kill $LP 2>/dev/null
grep -q "^fd005658000200000000000000000015 " $P/v6addr.txt && ok "7 the app has the made-up IPv6 address fd00:5658:2::15" || bad "7 app IPv6 addresses: $(cut -d' ' -f1 $P/v6addr.txt | tr '\n' ' ')"
if awk '$4 == "00" && $6 != "lo" { f = 1 } END { exit !f }' /proc/net/if_inet6; then
	case "$(cat $P/v6.txt)" in 200*|301*|302*) ok "7 IPv6 to the internet works ($(cat $P/v6.txt))";; *) bad "7 IPv6 to the internet: $(cat $P/v6.txt)";; esac
else
	set -- $(cat $P/v6.txt); [ "${3:-99}" -le 3 ] && ok "7 the laptop has no IPv6 route: an IPv6 try fails in ${3}s (curl exit $2)" || bad "7 IPv6 try without a route took ${3:-?}s: $(cat $P/v6.txt)"
fi
[ -d $CG ] && echo 1 > $CG/netreal/cgroup.kill 2>/dev/null; sleep 0.5; rmdir $CG/netreal/net $CG/netreal $CG 2>/dev/null
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
