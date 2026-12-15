#!/bin/sh
# Certificate dates and the start-up clock (net/clock.h), for vtime and vdns:
# a "not valid yet" certificate is refused, except while vinit had to move a
# wrong clock forward and vtime has not checked it yet; an expired one is
# always refused. Also: vdns says a certificate failure even after it said
# "Network is unreachable" (the bug of 2026-12-15 hid it).
# Needs root, openssl and python3. Runs in its own mount and network
# namespaces (a fresh /run, port 53 free), so it is safe on the live system.
#   sh tests/net/clock-certs.sh [CORE-BUILD-DIR]
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
CORE=$(cd "${1:-$HERE/../../core}" && pwd)
if [ "${INSIDE:-}" != 1 ]; then
	T=$(mktemp -d)
	cd "$T" || exit 1
	ossl() { openssl "$@" >/dev/null 2>&1 || { echo "openssl $1 failed"; exit 1; }; }
	ossl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout ca.key -out ca.pem -subj /CN=clock-test-ca -days 3650
	printf 'subjectAltName=DNS:clock.test\n' > ext
	for c in good future expired; do
		case $c in
			good) dates="-days 30" ;;
			future) dates="-not_before 20990101000000Z -not_after 21000101000000Z" ;;
			expired) dates="-not_before 20200101000000Z -not_after 20210101000000Z" ;;
		esac
		ossl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout $c.key -out $c.csr -subj /CN=clock.test
		# shellcheck disable=SC2086
		ossl x509 -req -in $c.csr -CA ca.pem -CAkey ca.key -extfile ext $dates -out $c.pem
	done
	INSIDE=1 T="$T" unshare -m -n sh "$HERE/clock-certs.sh" "$CORE"
	rc=$?
	rm -rf "$T"
	exit $rc
fi

cd "$T" || exit 1
mount -t tmpfs t /run && mkdir /run/vinit /run/vtime || exit 1
python3 -I "$HERE/ifflags.py" lo up || exit 1
fails=0
check() {   # NAME EXPECT(accepted|refused) LOGFILE
	if grep -q 'certificate not accepted' "$3"; then got=refused; else got=accepted; fi
	if [ "$got" = "$2" ]; then echo "PASS  $1"; else echo "FAIL  $1 (got $got)"; sed 's/^/      /' "$3"; fails=$((fails + 1)); fi
}
serve() {   # CERT PORT ALPN
	openssl s_server -quiet -accept "127.0.0.1:$2" -cert "$1.pem" -key "$1.key" -tls1_3 ${3:+-alpn $3} </dev/null >/dev/null 2>&1 &
	SRV=$!
	sleep 0.5
}
vtime_case() {   # NAME CERT EXPECT
	serve "$2" 4460 ntske/1
	timeout 20 "$CORE/net/vtime" --once --dry-run --ca ca.pem --server clock.test=127.0.0.1:4460 >log 2>&1
	kill $SRV 2>/dev/null; wait $SRV 2>/dev/null
	check "vtime: $1" "$3" log
}
ask() {     # a lookup through vdns, waits up to 4 s
	python3 -I -c '
import socket, struct
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(4)
q = struct.pack(">HHHHHH", 0x1234, 0x0100, 1, 0, 0, 0) + b"\x07example\x03com\x00" + struct.pack(">HH", 1, 1)
s.sendto(q, ("127.0.0.1", 53))
try: s.recv(512)
except OSError: pass'
}
vdns_case() {    # NAME CERT EXPECT
	serve "$2" 8530
	# 10.9.9.9 has no route here: "Network is unreachable" first, as on the laptop.
	"$CORE/net/vdns" --server 10.9.9.9 --server 127.0.0.1:8530 --name clock.test --ca ca.pem >log 2>&1 &
	D=$!
	sleep 0.3
	ask; ask
	kill $D $SRV 2>/dev/null; wait $D $SRV 2>/dev/null
	check "vdns: $1" "$3" log
}

# The clock is right (no marker).
vtime_case "right clock, good certificate" good accepted
vtime_case "right clock, not valid yet" future refused
vtime_case "right clock, expired" expired refused
vdns_case "right clock, good certificate" good accepted
vdns_case "right clock, not valid yet (said after 'unreachable')" future refused
# vinit moved the clock forward at start-up; vtime has not checked it.
touch /run/vinit/clock-guessed
vtime_case "guessed clock, not valid yet" future accepted
vtime_case "guessed clock, expired" expired refused
vdns_case "guessed clock, not valid yet" future accepted
vdns_case "guessed clock, expired" expired refused
# vtime has checked it since.
touch /run/vtime/synced
vtime_case "checked clock, not valid yet" future refused
vdns_case "checked clock, not valid yet" future refused
[ $fails = 0 ] && echo "ALL PASS" || echo "$fails FAILED"
exit $((fails != 0))
