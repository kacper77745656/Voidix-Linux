#!/bin/busybox sh
# Network services bench: runs as /init in QEMU on the test kernel with a
# virtual network card (QEMU user networking). The workspace runs a
# DNS-over-TLS test server (10.0.2.2:8853) and chrony as an NTS server
# (10.0.2.2:4460). Our programs run as their own users with only their
# capabilities, the way vinit starts them.
/bin/busybox --install -s /bin
export PATH=/bin:/usr/bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev
mkdir -p /tmp /run
ip link set lo up
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "RESULT PASS $1"; }
bad() { fail=$((fail + 1)); echo "RESULT FAIL $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }
waitfor() { # SECONDS COMMAND
	for i in $(seq "$1"); do eval "$2" >/dev/null 2>&1 && return 0; sleep 1; done
	return 1
}

# DHCP from QEMU's built-in server.
ip link set eth0 up
runas 103 net_admin,net_raw -- /usr/bin/vdhcp eth0 2>/tmp/vdhcp.log &
VD=$!
check "vdhcp: address from QEMU's DHCP server" "waitfor 20 \"ip -4 addr show dev eth0 | grep -q 'inet 10.0.2.15/24'\""
check "vdhcp: default route via QEMU's router" "ip route | grep -q 'default via 10.0.2.2 dev eth0'"

# Encrypted DNS through the test server.
runas 104 net_bind_service -- /usr/bin/vdns --server 10.0.2.2:8853 --name dns.test --ca /etc/test-ca.pem 2>/tmp/vdns.log &
VN=$!
sleep 1
check "vdns runs as user 104 with only the port-53 capability" "grep -q '^Uid:.*104' /proc/$VN/status && grep -q '^CapEff:.*0000000000000400' /proc/$VN/status"
check "no /etc/resolv.conf on the system" "[ ! -e /etc/resolv.conf ]"
check "a program's lookup (glibc, no resolv.conf) is answered through vdns" "resolve hello.test | grep -q '^192.0.2.5$'"
check "IPv6 lookup too" "resolve six.test | grep -q '2001:db8::1'"

# Secure time: the clock starts six years wrong.
date -s "2020-01-01 00:00:00" >/dev/null
hwclock -w -l
chown 105:105 /dev/rtc0
chmod 600 /dev/rtc0
TZ=Europe/London runas 105 sys_time -- /usr/bin/vtime --once --server nts.test=10.0.2.2:4460 --ca /etc/test-ca.pem 2>/tmp/vtime.log
check "vtime: clock corrected from 2020 (certificate dates ignored while the clock is clearly wrong)" "[ \$(date +%Y) -ge 2026 ]"
check "vtime: hardware clock written" "hwclock -r -l | grep -q 202[6-9]"
check "vdns works again with the right clock" "resolve again.test | grep -q '^192.0.2.5$'"

echo "RESULT SUMMARY pass=$pass fail=$fail"
for f in vdhcp vdns vtime; do echo "==== $f log"; sed "s/^/$f: /" /tmp/$f.log; done
[ $fail -gt 0 ] && dmesg | tail -30
sync
poweroff -f
