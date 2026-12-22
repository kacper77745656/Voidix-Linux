#!/bin/sh
# Network service tests on the workspace (no QEMU): AES-SIV, vdns against a
# DNS-over-TLS test server, vtime against chrony. Needs root (port 53) and
# chrony unpacked in $WORK/nettest/chrony-root. The QEMU version, with the
# programs running as their own users: tests/net/bench/run.sh.
# Natively on Voidix, without the workspace: dhcp-tests.py, and flood-tests.c (one badly behaved program does not take the
# name lookups away from the others; in a network of its own): flood-tests VDNS CA-FILE, both described in the files.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
"$WORK/bin/dr" 'cd /src/core && make -s siv-tool net/vdns net/vtime' || exit 1
rc=0
python3 -I "$REPO/tests/net/siv-tests.py" "$REPO/core/siv-tool" || rc=1
python3 -I "$REPO/tests/net/dns-tests.py" "$REPO/core/net/vdns" || rc=1
python3 -I "$REPO/tests/net/time-tests.py" "$REPO/core/net/vtime" "$WORK/nettest/chrony-root/usr/sbin/chronyd" || rc=1
exit $rc
