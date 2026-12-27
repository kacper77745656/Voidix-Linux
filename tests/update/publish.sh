#!/bin/bash
# kit/publish-update.sh make and check, with small packages and a key made for the test, and the file for the first update (first) on a
# made-up system. Nothing is uploaded and nothing of this computer is changed. About 15 seconds.
#   usage (root): VX=FILE VSTORE=FILE bash tests/update/publish.sh
set -u
R0=$(cd "$(dirname "$0")/../.." && pwd); VX=${VX:-/usr/bin/vx}
T=$(mktemp -d /var/tmp/publish-test.XXXXXX); chmod 755 "$T"; trap 'rm -rf "$T"' EXIT
mkdir "$T/bin" "$T/boot"; ln -s "$VX" "$T/bin/vx"; export PATH=$T/bin:$PATH
pass=0 bad=0
has() { case $1 in *"$2"*) pass=$((pass + 1)); echo "ok   $3" ;; *) bad=$((bad + 1)); printf 'FAIL %s\n  got  %s\n  want ...%s...\n' "$3" "$1" "$2" ;; esac; }
b() {          # NAME VERSION DEVICE
	d=$T/r/$1-$2-$3; mkdir -p "$d" "$T/$3"
	printf 'name = %s\nversion = %s\nrelease = 1\nstrip = no\n' "$1" "$2" > "$d/info"
	printf 'mkdir -p "$DEST/usr/share/t"; echo %s > "$DEST/usr/share/t/%s"\n' "$2-$3" "$1" > "$d/build"
	printf 'DEVICE = %s\nCFLAGS = -O2\n' "$3" > "$T/$1-$2-$3.conf"
	vx build "$d" --bootstrap "$T/boot" --flags "$T/$1-$2-$3.conf" --out "$T/$3" --work "$T/w-$1-$2-$3" --cache "$T/c-$1-$2-$3" > "$d.log" 2>&1 || { tail -3 "$d.log"; exit 1; }
}
b base 1 generic & b base 2 generic & b base 2 laptop9 & b tool 1 generic & b mesa 3 generic & b tool 1 laptop9 & b base 2 kind1 & b base 2 kind2 & wait
mkdir "$T/tuned"; mv "$T/kind1" "$T/kind2" "$T/tuned/"; printf '# kinds\nkind1 kind1b kind1c\nkind2\n' > "$T/processors"
openssl genpkey -algorithm ed25519 -out "$T/key" 2>/dev/null; openssl pkey -in "$T/key" -pubout -out "$T/pub"; openssl genpkey -algorithm ed25519 -out "$T/other" 2>/dev/null
p() { env KEY="${K:-$T/key}" PUB="$T/pub" OUT="$T/out" ME=laptop9 PROCESSORS="$T/processors" bash "$R0/kit/publish-update.sh" "$@" 2>&1; }
l() { printf '%s\n' "news = One thing" "news = Another" "$@" > "$T/list"; p make u1 "$T/list"; }

out=$(l "packages = - $T/generic base tool" "packages = dev:laptop9 $T/laptop9 base tool" "add = tool")
has "$out" "check OK: 4 packages" "an update is made, signed and checked"
has "$(cat "$T/out/u1/index")" "package = base 2-1 - " "the newest version is taken"
has "$(cat "$T/out/u1/index")" "u1/base-2-1.dev-laptop9.vx" "a version for one computer has a name of its own"
has "[$(ls "$T/out/u1" | tr -d 'A-Za-z0-9._\n-')]" "[]" "no file name that the server would change"
has "$(l "packages = - $T/generic base")" "base has no version for laptop9" "a package without this computer's own version is refused"
has "$(l "packages = - $T/laptop9 base")" "is made for laptop9, not for every computer" "a package of one computer is not offered to all"
has "$(l "packages = cpu:znver3 $T/generic base")" "is made for generic, but listed for cpu:znver3" "a general package is not called a tuned one"
out=$(l "packages = - $T/generic base" "tuned = $T/tuned base" "packages = dev:laptop9 $T/laptop9 base")
has "$out" "check OK: 4 packages" "versions for every kind of processor"
has "$(cat "$T/out/u1/index")" "processor = kind1 kind1b kind1c" "the list says which processors get the same"
has "$(cat "$T/out/u1/index")" "base 2-1 cpu:kind2" "each kind has its line"
printf 'kind3\n' >> "$T/processors"; has "$(l "packages = - $T/generic base" "tuned = $T/tuned base" "packages = dev:laptop9 $T/laptop9 base")" "no package base in $T/tuned/kind3" "no kind is forgotten"
has "$(l "packages = - $T/generic nothing")" "no package nothing" "a package that is not there"
has "$(l "pakages = - $T/generic base")" "what is pakages?" "a word that it does not know"
has "$(K=$T/other l "packages = - $T/generic tool")" "the key does not belong" "another key"

# ---- a new kernel. Its name comes with its kit. publish_update itself needs the internet, so only its rule is tried here.
kit() { mkdir -p "$T/kk/repo/kernel"; echo "$1" > "$T/kk/repo/kernel/NAME"; echo "LINUX=linux-$2" > "$T/kk/repo/kernel/build.sh"; tar -C "$T/kk" --zstd -cf "$T/kk.tar.zst" repo; }
two="packages = - $T/generic base"; three="packages = dev:laptop9 $T/laptop9 base"
kit 9.9-202612262130 9.9; echo source > "$T/linux-9.9.tar.xz"
src=("kernel = $T/kk.tar.zst" "kernel-source = $T/linux-9.9.tar.xz https://example.org/linux-9.9.tar.xz"); printf 'kernel\t9.9\nmodule\ta\tsound\t-\n' | zstd -q > "$T/drv.zst"; printf 'kernel\t9.8\n' | zstd -q > "$T/old.zst"
fit=("fit = - $T/generic mesa" "fit = gpu:intel $T/generic mesa" "fit = gpu:amd $T/generic mesa" "fit = gpu:nvidia $T/generic mesa")
out=$(l "$two" "$three" "${src[@]}" "drivers = $T/drv.zst" "${fit[@]}")
has "$out" "2 packages, kernel 9.9-202612262130 (9.9)" "a kernel with the name out of its kit"
has "$(cat "$T/out/u1/index")" "u1/kernel-9.9-202612262130.tar.zst" "and a file name of its own"
has "$(cat "$T/out/u1/index")" "u1/drivers-9.9.zst" "with the table of its drivers"
has "$(cat "$T/out/u1/index")" "fit = mesa 3-1 gpu:nvidia " "and Mesa for a card by another maker"
cp -a "$T/out/u1" "$T/out/u4"; echo x >> "$T/out/u4/mesa-3-1.gpu-amd.vx"; has "$(p check u4)" "does not match the list" "a file of a fit line that changed after signing"
has "$(l "$two" "$three" "${src[@]}" "${fit[@]}")" "a kernel needs the table of its drivers" "a kernel without the table"
has "$(l "$two" "$three" "${src[@]}" "drivers = $T/old.zst" "${fit[@]}")" "a kernel needs the table of its drivers" "the table of another kernel"
has "$(l "$two" "$three" "${src[@]}" "drivers = $T/linux-9.9.tar.xz" "${fit[@]}")" "is not a table of drivers" "something else"
has "$(l "$two" "$three" "${src[@]}" "drivers = $T/drv.zst" "${fit[@]:0:3}")" "fit = gpu:nvidia FOLDER mesa" "no maker is forgotten"
has "$(l "$two" "$three" "kernel = $T/kk.tar.zst")" "a kernel needs its kernel-source" "a kernel without Linux itself"
kit 9.8-202612262130 9.9; has "$(l "$two" "$three" "kernel = $T/kk.tar.zst")" "is not a kernel kit" "a name that does not fit the Linux inside"
eval "$(sed -n '/^die() /p; /^newer_kernel() {/,/^}/p' "$R0/kit/publish-update.sh")"
rule() { (newer_kernel "$1" "$2") 2>&1 && echo fine; }
has "$(rule "" "")" fine "no kernel yet"
has "$(rule "" "9.9-5 9.9 10 aa u")" fine "the first kernel"
has "$(rule "9.9-5 9.9 10 aa u" "9.9-6 9.9 10 bb u")" fine "a newer kernel"
has "$(rule "9.9-5 9.9 10 aa u" "9.9-5 9.9 10 aa v")" fine "the same kernel again"
has "$(rule "9.9-5 9.9 10 aa u" "")" "needs that one or a newer one" "the kernel of the update before is missing"
has "$(rule "9.9-5 9.9 10 aa u" "9.9-4 9.9 10 bb u")" "is older than the one that is out" "an older kernel"
has "$(rule "9.9-5 9.9 10 aa u" "9.9-5 9.9 10 bb u")" "but has the same name" "another kernel with the same name"

# ---- after signing
l "packages = - $T/generic base tool" "packages = dev:laptop9 $T/laptop9 base tool" > /dev/null
cp -a "$T/out/u1" "$T/out/u2"; echo x >> "$T/out/u2/base-2-1.vx"; has "$(p check u2)" "does not match the list" "a file that changed after signing"
cp -a "$T/out/u1" "$T/out/u3"; echo "add = siups" >> "$T/out/u3/index"; has "$(p check u3)" "the signature is wrong" "a list that changed after signing"

# ---- the first update: only this one file is on the computer. It checks the folder of the real system, so that line is changed here.
S=$T/root; mkdir -p "$T/one" "$S/var/lib/vx/generations" "$S/var/lib/voidix" "$S/etc" "$T/www/latest/download" "$T/www/download"
vx --root "$T/one" install --nodeps "$T/generic/base-1-1.vx" > /dev/null; mv "$T/one/usr" "$S/var/lib/vx/generations/1"; ln -s var/lib/vx/generations/1 "$S/usr"
printf 'current = 1\nprevious = 0\ntries = 0\n' > "$S/var/lib/vx/boot"
cp -a "$T/out/u1" "$T/www/download/u1"; cp "$T/out/u1/index" "$T/out/u1/index.sig" "$T/www/latest/download/"
sed "s,^D=/run/vupdate-first,D=$T/first-run,; s,--proto =https --proto-redir =https,,; s,^\[ ! -x /usr/bin/vupdate \] || .*,,; s,-d /var/lib/vx/generations,-d $S/var/lib/vx/generations," "$T/out/u1/first" > "$T/first"
out=$(VUPDATE_ROOT=$S VUPDATE_BASE="file://$T/www" VUPDATE_CPU=x VUPDATE_PATH="$T/bin:/usr/bin" SYS=$T/nosys CMDLINE=quiet sh "$T/first" 2>&1)
has "$out" "Voidix u1 is installed" "the first update on a system without vupdate"
has "$(cat "$S"/var/lib/vx/generations/*/share/t/base | tr '\n' ' ')" "2-generic" "and it has the new version"
has "$(grep -c -- '--proto =https --proto-redir =https' "$T/out/u1/first")" 1 "the real one downloads with https only"
echo "publish: $pass passed, $bad failed"; [ $bad = 0 ]
