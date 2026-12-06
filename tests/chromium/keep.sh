#!/bin/sh
# On Voidix, as root, with Chromium installed (any release): checks the start script and keep-settings.py of THIS repo's
# recipes/chromium/build with the real Chromium, headless, as Chromium's app user, in a private /tmp (a running Chromium is
# not touched). maintainer, 2026-12-05: "i want extentions, settings, cookies and saved passwords to be kept, nothing else stays".
#   A: no "Profile error occurred" (Profile.ProfileError2 empty), History a real file in memory that records nothing (the
#      policy), a test extension and its storage, a changed protected setting (home button), a local page visited 3 times;
#      ended like Activity's End (TERM to the start script).
#   B: started again: no profile error, the setting, the extension (on) and its storage are back; the visited page's address
#      is nowhere in the kept folder.
# Needs the policies at /etc/chromium (the kit links it; Chromium is on the trusted list, so it reads the system's /etc).
# Note: an extension loaded through the debugger (Extensions.loadUnpacked) is marked temporary (creation_flags 0x8000) and
# Chromium drops it at the next start; between A and B this test clears that bit, as a normal install never sets it.
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
T=/var/tmp/chromium-keep-test
U=$(awk '$1 == "chromium" {print $2}' /var/lib/voidix/apps/uids)
[ "$U" = 20007 ] || { echo "Chromium's app user is $U, the test expects 20007"; exit 1; }
[ -f /etc/chromium/policies/managed/voidix.json ] || { echo "no /etc/chromium policies (see above)"; exit 1; }
rm -rf "$T"; mkdir -p "$T/home" "$T/ext" "$T/site"
awk '/^cat > "\$DEST\/usr\/bin\/chromium" <<.SH.$/{f=1;next} /^SH$/{f=0} f' "$R/recipes/chromium/build" > "$T/chromium"
awk '/^cat > "\$L\/keep-settings.py" <<.PY.$/{f=1;next} /^PY$/{f=0} f' "$R/recipes/chromium/build" > "$T/keep-settings.py"
sed -i "s|^KS=.*|KS=$T/keep-settings.py|" "$T/chromium"
chmod 755 "$T/chromium"
printf '%s\n' '{"manifest_version":3,"name":"vx keep test","version":"1","background":{"service_worker":"sw.js"},"permissions":["storage"]}' > "$T/ext/manifest.json"
echo 'chrome.runtime.onInstalled.addListener(()=>chrome.storage.local.set({installed:"yes"}));' > "$T/ext/sw.js"
echo '<html><body>test page</body></html>' > "$T/site/index.html"
chown -R 20007:20007 "$T/home"; chmod -R a+rX "$T"
(cd "$T/site" && exec timeout 300 python3 -I -m http.server 8765 --bind 127.0.0.1 >/dev/null 2>&1) &
web=$!
run() { T=$T timeout 150 unshare -m sh -c "mount -t tmpfs -o mode=1777 tmp /tmp && cd / && python3 -I '$R/tests/chromium/keep-test.py' $1"; }
fail=0
echo "== A (first start)"; run A | grep -E '^(PASS|FAIL|RESULT)' | tee "$T/out" ; grep -q '^RESULT OK' "$T/out" || fail=1
python3 -I -c '
import json, os, sys
p = sys.argv[1]; d = json.load(open(p))
e = d["extensions"]["settings"][open(sys.argv[2]).read()]; e["creation_flags"] &= ~0x8000
json.dump(d, open(p, "w")); os.utime(p, (0, 0))' "$T/home/.config/chromium-keep/Preferences" "$T/ext-id"
echo "== B (next start)"; run B | grep -E '^(PASS|FAIL|RESULT)' | tee "$T/out"; grep -q '^RESULT OK' "$T/out" || fail=1
# (the address itself: uBlock Origin Lite's filter lists, kept too, hold number sequences like 8765)
if grep -rqsaF "127.0.0.1:8765" "$T/home/.config/chromium-keep"; then echo "FAIL the visited page is in the kept folder"; fail=1
else echo "PASS the visited page is nowhere in the kept folder"; fi
kill $web 2>/dev/null || true
[ $fail = 0 ] && echo "ALL PASSED" || { echo "SOME FAILED (logs: $T/log-A, $T/log-B)"; exit 1; }
