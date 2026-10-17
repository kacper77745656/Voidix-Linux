#!/bin/busybox sh
# Wi-Fi test bench: runs as /init inside QEMU on the test kernel, which
# has two simulated radios (mac80211_hwsim). The second radio is moved
# into its own network namespace and runs hostapd, the reference access
# point; the first is ours: vwifi joins it as an unprivileged user with
# only the network-admin capability, the way vinit runs it.
# Results are printed as "RESULT PASS|FAIL name" lines on the serial port.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp /run/vwifi /var/lib/voidix/wifi
chown 102:102 /run/vwifi /var/lib/voidix/wifi
chmod 700 /var/lib/voidix/wifi
ip link set lo up

U=/ubuntu
L="$U/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2 --library-path $U/usr/lib/x86_64-linux-gnu"
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "RESULT PASS $1"; }
bad() { fail=$((fail + 1)); echo "RESULT FAIL $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }
hcli() { $L $U/usr/sbin/hostapd_cli -p /tmp/hostapd -i wlan1 "$@"; }

# ---- access point side ---------------------------------------------------
unshare -n sleep 100000 &
APNS=$!
sleep 1
$L $U/usr/sbin/iw phy phy1 set netns $APNS || echo "cannot move phy1"
AP="nsenter -t $APNS -n"
$AP ip link set lo up

# start_ap NAME: hostapd with /tmp/NAME.conf (written by the caller)
start_ap() {
	[ -f /tmp/hostapd.pid ] && kill "$(cat /tmp/hostapd.pid)" 2>/dev/null
	sleep 1
	rm -f /tmp/hostapd.pid
	$AP $L $U/usr/sbin/hostapd -B -dd -t -P /tmp/hostapd.pid -f /tmp/hostapd-$1.log /tmp/$1.conf
	for i in $(seq 20); do
		hcli status 2>/dev/null | grep -q state=ENABLED && break
		sleep 1
	done
	$AP ip addr flush dev wlan1
	$AP ip addr add 10.9.0.1/24 dev wlan1
	[ -f /tmp/udhcpd.pid ] && kill "$(cat /tmp/udhcpd.pid)" 2>/dev/null
	$AP udhcpd -S /tmp/udhcpd.conf
}
cat > /tmp/udhcpd.conf <<EOF
start 10.9.0.100
end 10.9.0.120
interface wlan1
pidfile /tmp/udhcpd.pid
lease_file /tmp/udhcpd.leases
option subnet 255.255.255.0
option router 10.9.0.1
option lease 60
EOF
touch /tmp/udhcpd.leases

conf() { # NAME SSID extra-lines
	cat > /tmp/$1.conf <<EOF
interface=wlan1
driver=nl80211
ctrl_interface=/tmp/hostapd
ssid=$2
hw_mode=g
channel=6
$3
EOF
}

# ---- our side ------------------------------------------------------------
runas 102 net_admin -- /usr/bin/vwifi 2>/tmp/vwifi.log &
VW=$!
runas 103 net_admin,net_raw -- /usr/bin/vdhcp wlan0 2>/tmp/vdhcp.log &
VD=$!
sleep 2

add() { printf '%s\n' "$2" | wifi add "$1"; }
connected() { # SECONDS
	for i in $(seq "$1"); do
		wifi status 2>/dev/null | grep -q "connected to" && return 0
		sleep 1
	done
	return 1
}
reach() { has_addr 20 && ping -c 5 -W 3 10.9.0.1 >/dev/null 2>&1; }
mac() { cat /sys/class/net/wlan0/address; }
has_addr() { # SECONDS
	for i in $(seq "$1"); do
		ip -4 addr show dev wlan0 | grep -q 'inet 10.9.0.1[0-2][0-9]/24' && return 0
		sleep 1
	done
	return 1
}

check "vwifi runs as user 102" "grep -q '^Uid:.*102' /proc/$VW/status"
check "vwifi keeps only the network-admin capability" "grep -q '^CapEff:.*0000000000001000' /proc/$VW/status"
check "vdhcp runs as user 103 with network-admin + raw-socket only" "grep -q '^Uid:.*103' /proc/$VD/status && grep -q '^CapEff:.*0000000000003000' /proc/$VD/status"

# 1. WPA2-PSK, CCMP, no PMF.
conf wpa2 voidix-wpa2 "wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=correct horse battery"
start_ap wpa2
echo "---- diagnostics"
hcli status | grep -E "state|ssid|freq"
$AP $L $U/usr/sbin/iw dev
$L $U/usr/sbin/iw dev
wifi scan
wifi status
echo "----"
check "scan lists the test network as WPA2" "wifi scan | grep -q 'WPA2 .*voidix-wpa2'"
add voidix-wpa2 "correct horse battery"
check "WPA2: connects" "connected 40"
if [ $fail -gt 0 ]; then
	echo "==== stopping early"; sed 's/^/VWIFI: /' /tmp/vwifi.log; sed 's/^/VDHCP: /' /tmp/vdhcp.log; tail -80 /tmp/hostapd-wpa2.log; dmesg | tail -40
	poweroff -f
fi
check "WPA2: data flows both ways (ping the access point)" "reach"
check "WPA2: status shows the network" "wifi status | grep -q 'connected to \"voidix-wpa2\"'"
check "saved networks file: mode 600, owner vwifi" "[ \"\$(stat -c '%a %u' /var/lib/voidix/wifi/networks)\" = '600 102' ]"
check "vdhcp: got an address from the router" "has_addr 20"
check "vdhcp: default route via the router" "ip route | grep -q 'default via 10.9.0.1 dev wlan0'"
check "IPv6 link-local address is random (not made from the MAC)" "ip -6 addr show dev wlan0 | grep -q 'fe80::' && ! ip -6 addr show dev wlan0 | grep -q 'ff:fe'"
check "random address is locally administered" "mac | grep -qi '^.[26ae]:'"
check "country set to GB" "$L $U/usr/sbin/iw reg get | grep -q 'country GB'"
M1=$(mac)

# 2. The access point throws us off: we come back with a new address.
hcli deauthenticate "$M1" >/dev/null
sleep 3
check "after being disconnected: reconnects" "connected 40"
check "reconnection uses a new random address" "[ \"\$(mac)\" != '$M1' ]"
check "after reconnecting: data flows" "reach"

# 2b. vpower pauses the Wi-Fi for sleep and airplane mode (root, no capabilities).
check "control socket reachable by root without capabilities" "ctl status | grep -q '^state'"
check "pause (sleep): accepted" "ctl 'pause sleep' | grep -q '^ok'"
check "pause: disconnects and stays disconnected" "! connected 8"
check "pause: status says paused" "wifi status | grep -q 'Wi-Fi: paused'"
check "pause: address removed" "! ip -4 addr show dev wlan0 | grep -q 'inet 10.9.0'"
check "pause: scan refused while paused" "! wifi scan"
check "pause: unknown reason refused" "ctl 'pause nonsense' | grep -q '^error'"
ctl 'pause airplane' >/dev/null
ctl 'resume sleep' >/dev/null
check "pause: airplane mode keeps it paused after sleep ends" "! connected 6"
ctl 'resume airplane' >/dev/null
check "resume: reconnects" "connected 40"
check "resume: data flows again" "reach"
wifi forget voidix-wpa2 >/dev/null
check "forget: disconnects" "! connected 3"
check "vdhcp: address removed when the link goes down" "! ip -4 addr show dev wlan0 | grep -q 'inet 10.9.0'"

# 3. Group key and pairwise key renewals while connected.
conf rekey voidix-rekey "wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=rekey rekey rekey
wpa_group_rekey=8
wpa_ptk_rekey=15"
start_ap rekey
add voidix-rekey "rekey rekey rekey"
check "rekey network: connects" "connected 40"
has_addr 20
A1=$(ip -4 addr show dev wlan0 | grep -o 'inet 10.9.0.[0-9]*')
sleep 75
check "rekey: still connected after renewals" "connected 1"
check "vdhcp: lease (60 s) renewed, same address kept" "ip -4 addr show dev wlan0 | grep -q '$A1/'"
check "rekey: group key renewed (group handshake seen)" "grep -q 'group key handshake' /tmp/vwifi.log"
check "rekey: pairwise key renewed (second 4-way handshake)" "[ \$(grep -c 'message 3 in, message 4 out' /tmp/vwifi.log) -ge 2 ]"
check "rekey: data flows with the new keys" "reach"
wifi forget voidix-rekey >/dev/null

# 4. WPA2/WPA3 transition network with optional PMF: joined with WPA3.
conf mixed voidix-mixed "wpa=2
wpa_key_mgmt=WPA-PSK SAE
rsn_pairwise=CCMP
ieee80211w=1
wpa_passphrase=mixed mode pass"
start_ap mixed
add voidix-mixed "mixed mode pass"
check "WPA2/WPA3 network: connects" "connected 40"
check "WPA2/WPA3 network: joined with WPA3, protected management frames on" "wifi status | grep -q 'Security: WPA3.*protected management frames'"
check "WPA2/WPA3 network: data flows" "reach"
wifi forget voidix-mixed >/dev/null

# 5. WPA2 with SHA-256 keys and PMF required.
conf sha voidix-sha256 "wpa=2
wpa_key_mgmt=WPA-PSK-SHA256
rsn_pairwise=CCMP
ieee80211w=2
wpa_passphrase=sha two five six"
start_ap sha
add voidix-sha256 "sha two five six"
check "WPA2-SHA256 + PMF required: connects" "connected 40"
check "WPA2-SHA256 + PMF required: data flows" "reach"
wifi forget voidix-sha256 >/dev/null

# 6. Wrong password: detected, and not retried until re-added.
conf wrong voidix-wrong "wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=the real password"
start_ap wrong
add voidix-wrong "not the password"
check "wrong password: never connects" "! connected 45"
check "wrong password: reported" "wifi list | grep -q 'password seems wrong'"
add voidix-wrong "the real password"
check "after re-adding with the right password: connects" "connected 40"
wifi forget voidix-wrong >/dev/null

# 7. WPA3-only networks: each way of making the password element, both
#    offered, anti-clogging tokens, renewals, wrong password.
sae_net() { # NAME PWE-MODE EXTRA
	conf $1 voidix-$1 "wpa=2
wpa_key_mgmt=SAE
rsn_pairwise=CCMP
ieee80211w=2
sae_pwe=$2
sae_password=sae secret $1
$3"
	start_ap $1
}
sae_net hnp 0 ""
check "scan shows a WPA3-only network" "wifi scan | grep -q 'WPA3 .*voidix-hnp'"
add voidix-hnp "sae secret hnp"
check "WPA3 (hunting and pecking): connects" "connected 40"
check "WPA3 (hunting and pecking): status says WPA3" "wifi status | grep -q 'Security: WPA3,'"
check "WPA3 (hunting and pecking): data flows" "reach"
wifi forget voidix-hnp >/dev/null
sae_net h2e 1 ""
add voidix-h2e "sae secret h2e"
check "WPA3 (hash-to-element only): connects" "connected 40"
check "WPA3 (hash-to-element only): status says hash-to-element" "wifi status | grep -q 'WPA3 (hash-to-element)'"
check "WPA3 (hash-to-element only): data flows" "reach"
wifi forget voidix-h2e >/dev/null
sae_net both 2 "wpa_group_rekey=10
wpa_ptk_rekey=20"
add voidix-both "sae secret both"
check "WPA3 (both methods offered): connects with hash-to-element" "connected 40 && wifi status | grep -q 'hash-to-element'"
sleep 45
check "WPA3: still connected after key renewals" "connected 1"
check "WPA3: data flows with renewed keys" "reach"
wifi forget voidix-both >/dev/null
sae_net token 0 "sae_anti_clogging_threshold=0"
add voidix-token "sae secret token"
check "WPA3 with anti-clogging tokens: connects" "connected 40"
wifi forget voidix-token >/dev/null
sae_net bad 2 ""
add voidix-bad "not the sae password"
check "WPA3 wrong password: never connects" "! connected 45"
check "WPA3 wrong password: reported" "wifi list | grep -q 'password seems wrong'"
add voidix-bad "sae secret bad"
check "WPA3 after re-adding the right password: connects" "connected 40"
wifi forget voidix-bad >/dev/null

echo "RESULT SUMMARY pass=$pass fail=$fail"
echo "==== vwifi log"
sed 's/^/VWIFI: /' /tmp/vwifi.log
echo "==== vdhcp log"
sed 's/^/VDHCP: /' /tmp/vdhcp.log
if [ $fail -gt 0 ]; then
	for f in /tmp/hostapd-*.log; do echo "==== $f"; tail -60 "$f"; done
	echo "==== kernel log"; dmesg | tail -60
fi
sync
poweroff -f
