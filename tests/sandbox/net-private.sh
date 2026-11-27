#!/bin/sh
# (2026-11-25) An allowed app's own network (core/vapp/vapp.c, "an allowed app's own network"; maintainer: "fix: allowed apps share
# the system's network and can see the real MAC address and reach local services"; he chose passt). Runs vapp on Voidix itself
# as root with a made-up app ("nettest") and a FAKE pasta (a shell script that logs its arguments and says whether the new
# network namespace exists), so it needs neither /dev/net/tun nor the real pasta. What the real pasta does with the card is
# tested on the laptop once the boot file with CONFIG_TUN is installed (tests/sandbox/net-private-real.sh).
#   A  allowed, pasta and tun there: the app is in a network of its own (only lo in /proc/net/dev), its resolv.conf names
#      10.0.2.3, pasta was given that namespace and the options that close the host off.
#   B  pasta fails: the app does not start (and does not run on the host's network).
#   C  no /dev/net/tun (a system without the new kernel): the app shares the host's network as before (its resolv.conf is the
#      host's, /proc/net/dev lists the host's cards).
#   D  /etc/voidix/ID-host-network exists: the host's network on purpose, pasta not asked.
#   E  not allowed: an empty network, pasta not asked.
#   F-H a trusted app (no sandbox): "deny" gives it an empty network; no line or "allow" leaves the host's network.
# Usage: sh tests/sandbox/net-private.sh   (as root, on Voidix; takes about 15 s)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d /var/tmp/netpriv.XXXXXX)
cc -O2 -Wall -std=gnu11 -o $T/vapp $REPO/core/vapp/vapp.c || { echo "FAIL: vapp does not build"; exit 1; }
mkdir -p $T/state $T/apps $T/etc $T/home
printf 'name = Net test\ncommand = /usr/bin/sh -c "cat /proc/net/dev > /home/app/dev.txt; ls /sys/class/net > /home/app/sys.txt 2>&1; cat /etc/resolv.conf > /home/app/resolv.txt 2>&1; echo started > /home/app/started.txt; sleep 1"\n' > $T/apps/nettest.app
cat > $T/pasta <<'X'
#!/bin/sh
# a fake pasta: log the arguments, check the namespace file is not the host's network (HOST_NS = its inode), exit as told
echo "$@" >> "$FAKE_LOG"
ns=$(stat -L -c %i "$2")
[ -n "$ns" ] && [ "$ns" != "$HOST_NS" ] && echo "own-namespace" >> "$FAKE_LOG"
[ "$FAKE_MODE" = fail ] && exit 1
exit 0
X
chmod +x $T/pasta
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
CG=/sys/fs/cgroup/apps-nettest
run() {   # NAME allow|deny pasta-mode tun-path [host-network]
	rm -rf $T/home/.apps $T/etc/*; : > $T/$1.log
	[ "$2" = allow ] && echo "nettest allow" > $T/etc/network || echo "nettest deny" > $T/etc/network
	[ -n "${5:-}" ] && : > $T/etc/nettest-host-network
	rm -f /run/vapp/nettest.pid
	HOST_NS=$(stat -L -c %i /proc/self/ns/net) FAKE_LOG=$T/$1.log FAKE_MODE=$3 VAPP_PASTA=$T/pasta VAPP_TUN=$4 VAPP_NET_ETC=$T/etc VAPP_STATE=$T/state VAPP_APPS=$T/apps \
		VAPP_HOME=$T/home VAPP_CGROUP=$CG $T/vapp nettest > $T/$1.out 2>&1
	echo $? > $T/$1.rc
	sleep 2.5
	[ -d $CG ] && echo 1 > $CG/nettest/cgroup.kill 2>/dev/null
	sleep 0.3
}
P=$T/home/.apps/nettest
run A allow ok /dev/null
[ "$(cat $T/A.rc)" = 0 ] && [ -f $P/started.txt ] && ok "A the app starts" || bad "A rc=$(cat $T/A.rc): $(cat $T/A.out | tail -2)"
awk 'NR>2 {sub(":.*",""); gsub(" ",""); print}' $P/dev.txt | grep -qx lo && [ "$(awk 'NR>2' $P/dev.txt | wc -l)" = 1 ] && ok "A only lo inside the app (no wlan card, no real MAC)" || bad "A cards: $(awk 'NR>2 {print $1}' $P/dev.txt | tr '\n' ' ')"
[ "$(cat $P/resolv.txt)" = "nameserver 10.0.2.3" ] && ok "A the nameserver is pasta's 10.0.2.3" || bad "A resolv.conf: $(cat $P/resolv.txt)"
grep -q "^own-namespace" $T/A.log && ok "A pasta got the app's own network namespace" || bad "A pasta log: $(cat $T/A.log)"
for o in "--config-net" "--ns-mac-addr" "--map-host-loopback none" "--map-guest-addr none" "-t none -u none -T none -U none" "--dns-host 127.0.0.1" "--runas 0:0"; do
	grep -q -- "$o" $T/A.log && ok "A pasta option: $o" || bad "A pasta option missing: $o"
done
[ "$(cat $P/sys.txt | tr -d '\n ')" = lo ] && ok "A /sys/class/net lists only lo (not the host's wlan0 and its hardware address)" || bad "A /sys/class/net: $(cat $P/sys.txt | tr '\n' ' ')"
run B allow fail /dev/null
[ "$(cat $T/B.rc)" != 0 ] && [ ! -f $P/started.txt ] && tail -3 /run/vapp/nettest.log | grep -qi "own network" && ok "B pasta fails: vapp stops with a message, the app never runs" || bad "B rc=$(cat $T/B.rc) started=$(ls $P 2>&1 | tr '\n' ' ') log=$(tail -2 /run/vapp/nettest.log)"
run C allow ok /nonexistent
[ -f $P/started.txt ] && [ ! -s $T/C.log ] && [ "$(awk 'NR>2' $P/dev.txt | wc -l)" -gt 1 ] && ok "C no tun: the host's network as before, pasta not asked" || bad "C started=$(ls $P 2>&1 | tr '\n' ' ') cards=$(awk 'NR>2' $P/dev.txt | wc -l) pasta log: $(cat $T/C.log)"
run D allow ok /dev/null host
[ -f $P/started.txt ] && [ ! -s $T/D.log ] && [ "$(awk 'NR>2' $P/dev.txt | wc -l)" -gt 1 ] && ok "D ID-host-network keeps the app on the host's network" || bad "D started=$(ls $P 2>&1 | tr '\n' ' ') pasta log: $(cat $T/D.log)"
run E deny ok /dev/null
[ "$(cat $P/sys.txt | tr -d '\n ')" = lo ] && ok "E /sys/class/net lists only lo" || bad "E /sys/class/net: $(cat $P/sys.txt | tr '\n' ' ')"
[ -f $P/started.txt ] && [ ! -s $T/E.log ] && [ "$(awk 'NR>2' $P/dev.txt | wc -l)" = 1 ] && ok "E not allowed: empty network, pasta not asked" || bad "E started=$(ls $P 2>&1 | tr '\n' ' ') pasta log: $(cat $T/E.log)"
# F, G: an app the user marked trusted (no sandbox): "ID deny" cuts it off (an empty network), no line leaves the host's network
chmod 777 $T
printf 'name = Net test\ncommand = /usr/bin/sh -c "cat /proc/net/dev > %s/trusted.dev; sleep 1"\n' $T > $T/apps/nettest.app
runt() {   # NAME LINE-IN-network
	rm -rf $T/home/.apps $T/etc/* $T/trusted.dev; : > $T/$1.log
	echo nettest > $T/etc/trusted; [ -n "$2" ] && echo "$2" > $T/etc/network
	rm -f /run/vapp/nettest.pid
	HOST_NS=$(stat -L -c %i /proc/self/ns/net) FAKE_LOG=$T/$1.log FAKE_MODE=ok VAPP_PASTA=$T/pasta VAPP_TUN=/dev/null VAPP_NET_ETC=$T/etc VAPP_STATE=$T/state VAPP_APPS=$T/apps \
		VAPP_HOME=$T/home VAPP_CGROUP=$CG $T/vapp nettest > $T/$1.out 2>&1
	sleep 2
	[ -d $CG ] && echo 1 > $CG/nettest/cgroup.kill 2>/dev/null
	sleep 0.3
}
runt F "nettest deny"
[ "$(awk 'NR>2' $T/trusted.dev | wc -l)" = 1 ] && ok "F trusted app switched off: empty network" || bad "F cards: $(awk 'NR>2 {print $1}' $T/trusted.dev 2>&1 | tr '\n' ' ') $(tail -2 /run/vapp/nettest.log)"
runt G ""
[ "$(awk 'NR>2' $T/trusted.dev | wc -l)" -gt 1 ] && [ ! -s $T/G.log ] && ok "G trusted app with no line: the host's network (as before)" || bad "G cards: $(awk 'NR>2 {print $1}' $T/trusted.dev 2>&1 | tr '\n' ' ')"
runt H "nettest allow"
[ "$(awk 'NR>2' $T/trusted.dev | wc -l)" -gt 1 ] && ok "H trusted app allowed: the host's network" || bad "H cards: $(awk 'NR>2 {print $1}' $T/trusted.dev 2>&1 | tr '\n' ' ')"
rmdir $CG/nettest/net $CG/nettest $CG 2>/dev/null
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
