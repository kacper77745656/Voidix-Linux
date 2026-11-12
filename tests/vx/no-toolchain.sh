#!/bin/sh
# vx checks that need no toolchain (review, 2026-11-12): tiny packages made by shell recipes in bootstrap mode (the build
# machine's /usr), then installed into a test root. Covers what tests/vx/run-tests.sh (which needs the milestone 1
# toolchain) does not: a file that moves from one package to another in one install, in either order; upgrades that drop
# files; symlink refusals; a corrupt or missing package stopping the whole command; a full disk while writing a package.
# Usage: tests/vx/no-toolchain.sh [VX]      (run as root; the work folder must be reachable by the sandbox user)
VX=${1:-$(cd "$(dirname "$0")/../.." && pwd)/vx/vx}
T=/var/tmp/vx-nt; rm -rf $T; mkdir -p $T/boot $T/r; chmod 755 $T
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
mk() { d=$T/r/$1; n=$2; v=$3; shift 3; mkdir -p $d; printf 'name = %s\nversion = %s\nrelease = 1\nstrip = no\n' $n $v > $d/info; printf '%s\n' "$@" > $d/build; }
b() { $VX build $T/r/$1 --bootstrap $T/boot --out $T/p --work $T/w --cache $T/c > $T/$1.log 2>&1 || { echo "build $1 failed"; tail -5 $T/$1.log; }; }
mk a1 a 1 'mkdir -p "$DEST/usr/share/t/old"; echo a > "$DEST/usr/share/t/a"; echo moving > "$DEST/usr/share/t/moving"; echo x > "$DEST/usr/share/t/old/x"'
mk a2 a 2 'mkdir -p "$DEST/usr/share/t"; echo a2 > "$DEST/usr/share/t/a"'
mk b1 b 1 'mkdir -p "$DEST/usr/share/t"; echo b > "$DEST/usr/share/t/b"; echo moved > "$DEST/usr/share/t/moving"'
mk c1 c 1 'mkdir -p "$DEST/usr/share/t"; echo c > "$DEST/usr/share/t/moving"'
mk l1 l 1 'mkdir -p "$DEST/usr/share"; ln -s /tmp "$DEST/usr/share/l"' 
mk d1 d 1 'mkdir -p "$DEST/usr/share/sys"; echo d > "$DEST/usr/share/sys/d"'
for r in a1 a2 b1 c1 l1 d1; do b $r; done
P=$T/p

for order in "b a" "a b"; do
	R=$T/root-$(echo $order | tr -d ' '); mkdir -p $R
	$VX --root $R install --nodeps $P/a-1-1.vx > /dev/null
	set -- ; for x in $order; do [ $x = a ] && set -- "$@" $P/a-2-1.vx; [ $x = b ] && set -- "$@" $P/b-1-1.vx; done
	$VX --root $R install --nodeps "$@" > $T/out 2>&1; rc=$?
	[ $rc = 0 ] && [ "$(cat $R/usr/share/t/moving 2>/dev/null)" = moved ] && [ "$($VX --root $R owns /usr/share/t/moving)" = "/usr/share/t/moving is owned by b" ] && $VX --root $R verify > /dev/null 2>&1 \
		&& ok "a file that moves from a to b in one install ($order): installed, b's copy, owned by b, verify clean" || bad "($order) rc=$rc moving=$(cat $R/usr/share/t/moving 2>&1) $(cat $T/out | tr '\n' ' ')"
	[ ! -e $R/usr/share/t/old/x ] && [ ! -e $R/usr/share/t/old ] && ok "($order) the upgrade removed a's dropped file and its empty folder" || bad "($order) a's dropped file or folder is still there"
	$VX --root $R remove a > /dev/null 2>&1
	[ "$(cat $R/usr/share/t/moving 2>/dev/null)" = moved ] && ok "($order) removing a later leaves b's file" || bad "($order) removing a took b's file"
done

R=$T/root-c; mkdir -p $R
$VX --root $R install --nodeps $P/a-1-1.vx > /dev/null
$VX --root $R install --nodeps $P/c-1-1.vx > $T/out 2>&1 && bad "c takes a's file while a keeps it" || ok "a file that another package keeps is still refused"
[ "$(cat $R/usr/share/t/moving)" = moving ] && ok "and nothing changed" || bad "the file changed"

R=$T/root-l; mkdir -p $R/usr/share; ln -s /tmp $R/usr/share/sys
$VX --root $R install --nodeps $P/d-1-1.vx > $T/out 2>&1 && bad "installed through a symlink on the system" || { grep -q "goes through the symlink" $T/out && ok "a path through a symlink on the system is refused" || bad "refused, but not for the symlink: $(cat $T/out)"; }

R=$T/root-bad; mkdir -p $R
cp $P/a-1-1.vx $T/bad.vx; printf '\377\377\377\377\377\377\377\377' | dd of=$T/bad.vx bs=1 seek=100 conv=notrunc 2>/dev/null
$VX --root $R install --nodeps $P/b-1-1.vx $T/bad.vx > $T/out 2>&1 && bad "a corrupt package was accepted" || ok "a corrupt package stops the command"
[ -z "$(find $R -type f 2>/dev/null)" ] && ok "and nothing at all was installed (not even the good package)" || bad "files were installed: $(find $R -type f | head -3)"
$VX --root $R install --nodeps $P/b-1-1.vx $T/nope.vx > $T/out 2>&1; rc=$?
[ $rc != 0 ] && grep -q "nope.vx: No such file or directory" $T/out && [ -z "$(find $R -type f)" ] && ok "a missing package stops the command and says why" || bad "missing package: rc=$rc $(cat $T/out)"

R=$T/root-v; mkdir -p $R
$VX --root $R install --nodeps $P/b-1-1.vx > /dev/null; echo changed > $R/usr/share/t/b
$VX --root $R verify b > $T/out 2>&1 && bad "verify missed a changed file" || { grep -q "content changed\|size changed" $T/out && ok "verify finds a changed file" || bad "verify: $(cat $T/out)"; }
chmod 600 $R/usr/share/t/moving
$VX --root $R verify b > $T/out 2>&1; grep -q "moving: permissions changed" $T/out && ok "verify finds changed permissions" || bad "verify perms: $(cat $T/out)"

# A full disk while vx writes a package: it must stop with an error, not hang.
mkdir -p $T/full
mk big1 big 1 'mkdir -p "$DEST/usr/share/t"; head -c 3000000 /dev/urandom > "$DEST/usr/share/t/big"'
if unshare -m sh -c "mount -t tmpfs -o size=256k tmpfs $T/full && timeout 120 $VX build $T/r/big1 --bootstrap $T/boot --out $T/full --work $T/w2 --cache $T/c > $T/full.log 2>&1; echo \$? > $T/full.rc"; then
	rc=$(cat $T/full.rc)
	[ "$rc" != 124 ] && [ "$rc" != 0 ] && grep -q "cannot write" $T/full.log && ok "a full disk while writing a package stops with an error (exit $rc)" || bad "full disk: exit $rc $(tail -2 $T/full.log | tr '\n' ' ')"
else bad "could not make a small disk for the full-disk check"; fi
echo "vx (no toolchain): $pass passed, $fail failed"
