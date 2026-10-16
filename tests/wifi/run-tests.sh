#!/bin/sh
# All Wi-Fi unit tests (no radio needed). Builds the helpers in the dev root
# first. The radio tests against hostapd are separate: tests/wifi/bench/run.sh.
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
"$WORK/bin/dr" 'cd /src/core && make -s wc-tool eapol-tool sae-tool' || exit 1
rc=0
"$REPO/tests/wifi/crypto-tests.sh" || rc=1
python3 -I "$REPO/tests/wifi/eapol-tests.py" "$REPO/core/eapol-tool" || rc=1
python3 -I "$REPO/tests/wifi/sae-tests.py" "$REPO/core/sae-tool" || rc=1
exit $rc
