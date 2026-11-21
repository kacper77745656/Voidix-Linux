#!/bin/sh
# (2026-11-21) Chromium as recipes/chromium makes it, run in Claude's workspace (in a window on a virtual X screen, Xvfb:
# there is no Wayland desktop here; the X11 window is the only difference from the laptop).
# Builds the package with the recipe in a test root, then starts it twice, as user 20001 behind a proxy that lets
# nothing through and writes down every host Chromium tries to reach:
#   voidix  the start script /usr/bin/chromium and the policies (copied into the root's /etc as vapp does)
#   plain   the same program without Voidix's flags and policies (the control: shows what Chromium sends by itself)
# and looks at it through its debugging port (cdp-check.js): uBlock Origin Lite running, the policies accepted, the search
# engine, a test page (sound, dark, location), no history, no crash helper, the audio service inside the browser.
# The test root: the workspace's /usr with Voidix's glibc 2.44 (from the toolchain sysroot) first on the library path,
# then the libraries trial-built with /home/claude/build/rb.sh (xstage), then the host's (README).
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
T=${CHRT:-/tmp/claude-0/chrt}
XS=${XSTAGE:-/home/claude/build/xstage/usr/lib}
SYSROOT=${SYSROOT:-/home/claude/build/sysroot/usr/lib}
PKG=${CHROMIUM_PKG:-/tmp/claude-0/arch-chr/chromium.pkg.tar.zst}
UBOL=${UBOL_ZIP:-/tmp/claude-0/srcs/uBOLite_2026.1116.1650.chromium.zip}
OUT=/tmp/claude-0/tchr; rm -rf $OUT; mkdir -p $OUT
IDLE=${IDLE:-45}

# ---- the test root
if [ ! -x "$T/src/usr/lib/chromium/chromium" ]; then
	mkdir -p $T/usr $T/lib64 $T/g244 $T/xs $T/src $T/dest $T/tmp $T/dev $T/proc $T/sys $T/recipe $T/home/app $T/run
	chmod 1777 $T/tmp
	ln -sfn usr/lib $T/lib; ln -sfn usr/bin $T/bin; ln -sfn usr/sbin $T/sbin
	for f in libc.so.6 libm.so.6 libpthread.so.0 libdl.so.2 librt.so.1 libresolv.so.2 libnss_files.so.2 libnss_dns.so.2 \
		libanl.so.1 libutil.so.1 libmvec.so.1 ld-linux-x86-64.so.2; do cp -L $SYSROOT/$f $T/g244/; done
	cp $T/g244/ld-linux-x86-64.so.2 $T/lib64/
	cp -a /etc $T/etc
	(cd $T/src && tar --zstd -xf "$PKG") && cp "$UBOL" $T/src/
fi
chown 20001:20001 $T/home/app
mkdir -p /usr/lib/chromium /usr/share/chromium     # mount points (the root's /usr is the workspace's)
inroot() {   # run "$@" in the root, with /dest's Chromium in place under /usr
	unshare -m sh -c '
mount --make-rprivate /
mount --bind $0 $0
mount --rbind /usr $0/usr && mount -o remount,bind,ro $0/usr
mount --bind '"$XS"' $0/xs
mount --rbind /dev $0/dev
mount -t proc proc $0/proc
mount --rbind /sys $0/sys
mkdir -p $0/tmp/.X11-unix && mount --bind /tmp/.X11-unix $0/tmp/.X11-unix
mount --bind '"$REPO"'/recipes/chromium $0/recipe
[ -d $0/dest/usr/lib/chromium ] && mount --bind $0/dest/usr/lib/chromium $0/usr/lib/chromium
[ -d $0/dest/usr/share/chromium ] && mount --bind $0/dest/usr/share/chromium $0/usr/share/chromium
cd $0 && mkdir -p .old && export LD_LIBRARY_PATH=/g244:/xs && pivot_root . .old && umount -l /.old
cd /
exec env -i PATH=/usr/bin:/bin HOME=/home/app TMPDIR=/tmp LANG=C.UTF-8 DISPLAY=:99 LD_LIBRARY_PATH=/g244:/xs "$@"' $T "$@"
}

# ---- the package, made by the recipe
rm -rf $T/dest/* $T/src/pulse
inroot sh -c 'cd /src && env SRC=/src DEST=/dest CFLAGS="-O2" LDFLAGS="-Wl,-z,relro,-z,now" CC=gcc sh -e /recipe/build' > $OUT/recipe.log 2>&1
echo "recipe-exit=$?" >> $OUT/recipe.log

# ---- the two runs
python3 -m http.server 8000 --bind 127.0.0.1 --directory "$HERE" > $OUT/http.log 2>&1 &
HTTP=$!
Xvfb :99 -screen 0 1280x800x24 -nolisten tcp > $OUT/xvfb.log 2>&1 &
XVFB=$!
sleep 2
run() {   # NAME COMMAND...
	name=$1; shift
	rm -rf $T/home/app/.config $T/home/app/.cache $T/tmp/chromium-cache
	python3 "$HERE/proxy-log.py" 8899 $OUT/$name.hosts &
	PROXY=$!
	: > $OUT/$name.hosts
	inroot setpriv --reuid 20001 --regid 20001 --clear-groups "$@" --ozone-platform=x11 \
		--proxy-server=http://127.0.0.1:8899 --remote-debugging-port=9222 --enable-logging=stderr --v=0 about:blank \
		> $OUT/$name.log 2>&1 &
	sleep $IDLE
	echo "----- checks" >> $OUT/$name.hosts
	ps -eo pid,args | grep "/usr/lib/chromium/" | grep -v grep > $OUT/$name.ps
	node "$HERE/cdp-check.js" 9222 http://127.0.0.1:8000/page.html > $OUT/$name.cdp 2>&1
	sleep 3
	ps -eo pid,args | grep "/usr/lib/chromium/" | grep -v grep >> $OUT/$name.ps
	pkill -f -- "--remote-debugging-port=9222" ; sleep 3; pkill -9 -f -- "--remote-debugging-port=9222"
	kill $PROXY
	ls -la "$T/home/app/.config/chromium/Default/" > $OUT/$name.profile 2>&1
}
rm -rf $T/etc/chromium
cp -a $T/dest/usr/share/voidix/app-etc/chromium/. $T/etc/
run voidix /dest/usr/bin/chromium
rm -rf $T/etc/chromium
run plain /usr/lib/chromium/chromium
kill $HTTP $XVFB

# ---- the checks
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
grep -q "recipe-exit=0" $OUT/recipe.log && ok "the recipe makes the package here (library check passed: $(grep -c . $OUT/recipe.log) lines of output)" || bad "recipe: $(tail -5 $OUT/recipe.log)"
grep -q "extensions-page: uBlock Origin Lite" $OUT/voidix.cdp && ok "uBlock Origin Lite is installed ($(grep -o 'extensions-page: uBlock Origin Lite.\{0,40\}' $OUT/voidix.cdp | cut -c18-))" || bad "no uBOL: $(grep extension $OUT/voidix.cdp | cut -c1-200)"
if grep -q "pagead2.googlesyndication.com\|google-analytics.com" $OUT/voidix.hosts; then bad "the test page's ad and tracker requests left the browser"; else ok "the test page's ad script and tracker were stopped inside the browser (uBlock Origin Lite)"; fi
grep -q "pagead2.googlesyndication.com" $OUT/plain.hosts && ok "control: without it they reach the network" || echo "note: the plain run did not request the ad script either"
grep -q "Extension error" $OUT/voidix.log && bad "an extension error: $(grep 'Extension error' $OUT/voidix.log | head -1 | cut -c1-200)" || ok "no extension errors"
n=$(python3 -c 'import json,sys; print(len(json.load(open(sys.argv[1]))))' $T/dest/usr/share/voidix/app-etc/chromium/chromium/policies/managed/voidix.json)
grep -q "SavingBrowserHistoryDisabled" $OUT/voidix.cdp && ok "chrome://policy lists Voidix's policies" || bad "policies not shown: $(grep policy-page $OUT/voidix.cdp | cut -c1-300)"
nok=$(grep -o "policy-page:.*" $OUT/voidix.cdp | grep -o "Machine Mandatory OK Value" | wc -l)
[ "$nok" = "$n" ] && ok "all $n policies have the status OK" || bad "$nok of $n policies have the status OK"
if grep -q -i "unknown policy\|Status Deprecated\|Status Error\|Status Warning\|validation error" $OUT/voidix.cdp; then bad "a policy is unknown, deprecated or wrong: $(grep -o -i '.\{100\}\(unknown policy\|Status Deprecated\|Status Error\|Status Warning\|validation error\).\{60\}' $OUT/voidix.cdp | head -5)"; else ok "no policy is unknown, deprecated or wrong"; fi
grep -q "search-engines: DuckDuckGo (no JavaScript)" $OUT/voidix.cdp && ok "the search engine is DuckDuckGo (no JavaScript)" || bad "search: $(grep search-engines $OUT/voidix.cdp)"
grep -q '"dark":true' $OUT/voidix.cdp && ok "pages are told the colour scheme is dark" || bad "dark: $(grep page: $OUT/voidix.cdp)"
grep -q '"geo":"denied 1"' $OUT/voidix.cdp && ok "location is refused without asking" || bad "location: $(grep page: $OUT/voidix.cdp)"
grep -q '"notif":"denied"' $OUT/voidix.cdp && ok "notifications are refused without asking" || bad "notifications: $(grep page: $OUT/voidix.cdp)"
grep -o "policy-page:.*" $OUT/voidix.cdp | grep -q "HighEfficiencyModeEnabled true Platform Machine Recommended OK" && ok "Memory Saver is on (recommended: can be changed)" || bad "Memory Saver: $(grep -o 'HighEfficiencyModeEnabled.\{0,80\}' $OUT/voidix.cdp | head -1)"
grep -q '"audio":"' $OUT/voidix.cdp && ok "a page can make sound objects ($(grep -o '"audio":"[^"]*"' $OUT/voidix.cdp))" || bad "audio: $(grep page: $OUT/voidix.cdp)"
grep -q "Falling back to ALSA" $OUT/voidix.log && ok "the empty PulseAudio library makes Chromium use ALSA" || bad "no ALSA fallback message: $(grep -i 'pulse\|alsa' $OUT/voidix.log | head -3)"
grep -q "utility-sub-type=audio" $OUT/voidix.ps && bad "an audio service process runs" || ok "no separate audio process (audio inside the browser process)"
grep -q "utility-sub-type=audio" $OUT/plain.ps && ok "control: the plain run has its audio process" || echo "note: the plain run had no audio process either"
grep -q "sandbox-page:.*You are adequately sandboxed" $OUT/voidix.cdp && ok "chrome://sandbox: adequately sandboxed ($(grep -o 'Layer 1 Sandbox [A-Za-z]*\|Seccomp-BPF sandbox [A-Za-z]*\|PID namespaces [A-Za-z]*\|Network namespaces [A-Za-z]*' $OUT/voidix.cdp | tr '\n' ',' ))" || bad "sandbox: $(grep -o 'sandbox-page:.\{0,400\}' $OUT/voidix.cdp)"
grep -q "chrome_crashpad_handler" $OUT/voidix.ps && bad "the crash helper runs: $(grep chrome_crashpad_handler $OUT/voidix.ps | head -1)" || ok "no crash helper process"
if grep -q "history-page" $OUT/voidix.cdp && ! grep -q "history-page:.*voidix chromium test" $OUT/voidix.cdp; then ok "the visited test page is not in the history"; else bad "history: $(grep history-page $OUT/voidix.cdp | cut -c1-300)"; fi
idle() { sed '/^----- checks/,$d' $1 | awk '{print $2}' | sort -u | tr '\n' ' '; }
checks() { sed '1,/^----- checks/d' $1 | awk '{print $2}' | sort -u | tr '\n' ' '; }
v=$(idle $OUT/voidix.hosts)
[ -z "$v" ] && ok "Voidix's Chromium reached out to nothing by itself (${IDLE}s after the start)" || bad "Voidix's Chromium reached out by itself to: $v"
echo "note: while the checks opened chrome://policy, chrome://settings/searchEngines, a test page and chrome://history it reached: $(checks $OUT/voidix.hosts)"
p=$(idle $OUT/plain.hosts)
[ -n "$p" ] && ok "control: the plain run reached out by itself to: $p" || echo "note: the plain run reached out to nothing by itself either (the control shows nothing)"
echo "$pass passed, $fail failed (logs in $OUT)"
[ $fail = 0 ]
