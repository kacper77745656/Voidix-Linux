#!/bin/sh
# vx v0 test suite. Builds packages in bootstrap mode and checks install,
# dependencies, ownership, verify, upgrade, reproducibility, conflicts,
# the /etc rule, corrupt packages and sandbox isolation.
# Usage: tests/vx/run-tests.sh   (needs the milestone 1 toolchain; run as root)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-/home/claude/build}
VX=$REPO/vx/vx
T=$WORK/vx-tests
CROSS=$WORK/sysroot
rm -rf "$T"; mkdir -p "$T"
B="--bootstrap $CROSS --cache $WORK/vx-cache --jobs $(nproc)"
FLAGS="--flags $REPO/devices/galaxybook5pro/build.conf"
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "PASS  $1"; }
bad() { fail=$((fail + 1)); echo "FAIL  $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }

check "vercmp: 1.10 is newer than 1.9" '[ "$($VX vercmp 1.10 1.9)" = newer ]'
check "vercmp: 1.0 is older than 1.0.1" '[ "$($VX vercmp 1.0 1.0.1)" = older ]'
check "vercmp: 7.2.10 is newer than 7.2.9" '[ "$($VX vercmp 7.2.10 7.2.9)" = newer ]'

for r in zstd mbedtls; do
	check "build $r" "$VX build $REPO/recipes/$r $B $FLAGS --out $T/pkgs --work $T/work"
done
make -s -C "$REPO/vx" dist
check "build vx (needs zstd + mbedtls from the package folder)" "$VX build $REPO/recipes/vx $B $FLAGS --out $T/pkgs --work $T/work"

Z=$T/pkgs/zstd-1.5.7-1.vx M=$T/pkgs/mbedtls-4.2.0-1.vx X=$(ls $T/pkgs/vx-[0-9]*.vx)
check "auto-detected: vx needs libzstd.so.1" "$VX info $X | grep -q 'needs-lib *libzstd.so.1'"
check "auto-detected: zstd-libs provides libzstd.so.1" "$VX info $T/pkgs/zstd-libs-1.5.7-1.vx | grep -q 'provides-lib *libzstd.so.1'"
check "reproducible: zstd rebuilt elsewhere is byte-identical" \
	"$VX build $REPO/recipes/zstd $B $FLAGS --out $T/repro --work $T/work2 && cmp $Z $T/repro/zstd-1.5.7-1.vx"

R=$T/root
mkdir -p "$R"
check "install refuses missing dependencies" "! $VX --root $R install $X"
check "install of a missing file fails and says why (no silent failure)" 'out=$($VX --root $R install --nodeps $T/nope.vx 2>&1); rc=$?; [ $rc -ne 0 ] && echo "$out" | grep -q "nope.vx: No such file or directory"'
check "install with --nodeps (bootstrap test packages)" "$VX --root $R install --nodeps $Z $T/pkgs/zstd-libs-1.5.7-1.vx $M $X"
check "list shows 4 packages" '[ "$($VX --root $R list | wc -l)" = 4 ]'
check "owns finds the owner" "$VX --root $R owns /usr/bin/vx | grep -q 'owned by vx'"
check "verify passes on a clean install" "$VX --root $R verify"
echo tampered >> "$R/usr/include/zstd.h"
check "verify catches a modified file" "! $VX --root $R verify zstd"
check "reinstall repairs it" "$VX --root $R install --nodeps $Z && $VX --root $R verify zstd"
check "remove refuses to break vx (needs libzstd)" "! $VX --root $R remove zstd-libs"
check "remove vx" "$VX --root $R remove vx && [ ! -e $R/usr/bin/vx ]"

mkdir -p "$T/clash" "$T/etc"
printf 'name = clash\nversion = 1\nrelease = 1\nstrip = no\n' > "$T/clash/info"
printf 'mkdir -p "$DEST/usr/bin"; echo x > "$DEST/usr/bin/zstd"\n' > "$T/clash/build"
printf 'name = etcpkg\nversion = 1\nrelease = 1\n' > "$T/etc/info"
printf 'mkdir -p "$DEST/etc"; echo x > "$DEST/etc/a.conf"\n' > "$T/etc/build"
check "packages may not install into /etc" "! $VX build $T/etc $B --out $T/x --work $T/work"
$VX build "$T/clash" $B --out "$T/x" --work "$T/work" >/dev/null 2>&1
check "install refuses another package's file" "! $VX --root $R install --nodeps $T/x/clash-1-1.vx"
cp "$Z" "$T/bad.vx"
printf '\0\0\0\0' | dd of="$T/bad.vx" bs=1 seek=200000 conv=notrunc 2>/dev/null
mkdir -p "$T/root-bad"
check "corrupt package is refused and leaves nothing behind" \
	"! $VX --root $T/root-bad install --nodeps $T/bad.vx && [ -z \"\$(find $T/root-bad -type f)\" ]"

mkdir -p "$T/escape"
printf 'name = escape\nversion = 1\nrelease = 1\nstrip = no\n' > "$T/escape/info"
printf 'mkdir -p "$DEST/usr/share"; ln -s /tmp "$DEST/usr/share/out"\n' > "$T/escape/build"
$VX build "$T/escape" $B --out "$T/x" --work "$T/work" >/dev/null 2>&1
mkdir -p "$T/escape2"
printf 'name = escape2\nversion = 1\nrelease = 1\nstrip = no\n' > "$T/escape2/info"
printf 'mkdir -p "$DEST/usr/share/out"; echo x > "$DEST/usr/share/out/pwned"\n' > "$T/escape2/build"
$VX build "$T/escape2" $B --out "$T/x" --work "$T/work" >/dev/null 2>&1
mkdir -p "$T/root-esc"
$VX --root "$T/root-esc" install --nodeps "$T/x/escape-1-1.vx" >/dev/null 2>&1
check "install refuses to write through a symlink" \
	"! $VX --root $T/root-esc install --nodeps $T/x/escape2-1-1.vx && [ ! -e /tmp/pwned ]"

check "sandbox probe builds" "$VX build $REPO/tests/vx/sandbox-probe $B --out $T/x --work $T/work"
# vx removes build folders after success, so read the result from the package.
mkdir -p "$T/root-probe"
$VX --root "$T/root-probe" install --nodeps "$T/x/sandbox-probe-1-1.vx" >/dev/null
P=$T/root-probe/usr/share/sandbox-probe.txt
check "sandbox: no internet" "grep -q '^blocked *internet' $P"
check "sandbox: no DNS" "grep -q '^blocked *DNS' $P"
check "sandbox: no raw IP" "grep -q '^blocked *raw IP' $P"
check "sandbox: cannot read Claude's files" "grep -q '^blocked *Claude' $P"
check "sandbox: /usr is read-only" "grep -q '^blocked *write into /usr' $P"
check "sandbox: cannot read /etc/shadow" "grep -q '^blocked *read /etc/shadow' $P"
check "sandbox: can write its output folder" "grep -q '^REACHABLE *write into /dest' $P"

# Whole-system generations (milestone 5): an installed system keeps its
# files in var/lib/vx/generations/N; install/remove build version N+1.
G=$T/genroot
GENS=$G/var/lib/vx/generations
mkdir -p "$T/plain" "$GENS" "$G/usr"
$VX --root "$T/plain" install --nodeps $Z $T/pkgs/zstd-libs-1.5.7-1.vx >/dev/null
mv "$T/plain/usr" "$GENS/1"
check "generations: install builds version 2" "$VX --root $G install --nodeps $M && [ -f $GENS/2/include/psa/crypto.h ]"
check "generations: version 1 is untouched" "[ ! -e $GENS/1/include/psa/crypto.h ]"
check "generations: unchanged files are shared (hard links)" "[ \$(stat -c %i $GENS/1/bin/zstd) = \$(stat -c %i $GENS/2/bin/zstd) ]"
check "generations: version 2 starts next, version 1 is the fallback" \
	"grep -q '^current = 2' $G/var/lib/vx/boot && grep -q '^previous = 1' $G/var/lib/vx/boot"
sum1=$(sha256sum "$GENS/2/bin/zstd" | cut -d' ' -f1)
$VX --root "$G" install --nodeps "$Z" >/dev/null 2>&1
check "generations: reinstalling replaces files without touching older versions" \
	"[ \$(sha256sum $GENS/2/bin/zstd | cut -d' ' -f1) = $sum1 ] && [ \$(stat -c %i $GENS/2/bin/zstd) != \$(stat -c %i $GENS/3/bin/zstd) ]"
check "generations: only the new version and its fallback are kept" "[ ! -e $GENS/1 ] && [ -d $GENS/2 ] && [ -d $GENS/3 ]"
check "generations: a failed install changes nothing" \
	"! $VX --root $G install --nodeps $T/x/clash-1-1.vx && [ ! -e $GENS/4 ] && grep -q '^current = 3' $G/var/lib/vx/boot"
mkdir -p "$G/var/lib/vx/stage/usr/junk"
check "generations: an interrupted update is cleaned up next time" \
	"$VX --root $G remove mbedtls && [ ! -e $G/var/lib/vx/stage ] && [ ! -e $GENS/4/include/psa ] && [ -e $GENS/3/include/psa ]"
check "generations: 'vx gen previous' switches back for the next restart" \
	"$VX --root $G gen previous && grep -q '^current = 3' $G/var/lib/vx/boot && grep -q '^previous = 4' $G/var/lib/vx/boot"
check "generations: 'vx gen list' shows them" "$VX --root $G gen list | grep -q 'next start'"

echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
