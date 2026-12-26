#!/bin/sh
# vluks and luks2_format: a new encrypted volume on a plain file, opened by our own code and by the real cryptsetup.
#   usage: sh tests/install/vluks.sh [CRYPTSETUP]     (CRYPTSETUP: a cryptsetup program; without it that part is skipped)
# ARGON2=DIR: where the argon2 package is unpacked (DIR/include, DIR/lib), if it is not installed: the kit repo has it.
# Uses only files in a folder of its own. Needs no root and no real disk.
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
CS=${1:-}
W=$(mktemp -d "${TMPDIR:-/var/tmp}/vluks-test.XXXXXX")
trap 'rm -rf "$W"' EXIT
bad=0
ok() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; bad=1; fi; }
same() { if [ "$1" = "$2" ]; then ok 0 "$3"; else ok 1 "$3 (got '$1', want '$2')"; fi; }
cp -r "$R/core" "$W/core" && rm -f "$W"/core/*/*.o
export CPPFLAGS="${ARGON2:+-I$ARGON2/include}"
make -C "$W/core" LDFLAGS="${ARGON2:+-L$ARGON2/lib}" vluks/vluks >"$W/make.log" 2>&1 || { tail -20 "$W/make.log"; echo "FAIL build"; exit 1; }
if grep -q warning: "$W/make.log"; then grep warning: "$W/make.log"; ok 1 "no compiler warnings"; else ok 0 "no compiler warnings"; fi
V=$W/core/vluks/vluks

PW='päss word "quoted" $HOME \n'
truncate -s 64M "$W/a.img"
# Old headers at another place, as a former volume leaves them: they must be gone afterwards.
printf 'SKUL\272\276\000\002' | dd of="$W/a.img" bs=1 seek=65536 conv=notrunc status=none
export VLUKS_MEMORY=65536 VLUKS_PASSES=4
u=$(printf '%s\n' "$PW" | "$V" format "$W/a.img"); ok $? "format a file"
case $u in ????????-????-4???-[89ab]???-????????????) ok 0 "prints a random UUID" ;; *) ok 1 "UUID: $u" ;; esac
same "$(printf '%s\n' "$PW" | "$V" test "$W/a.img")" "$u" "our own code opens it"
printf '%s\n' "wrong" | "$V" test "$W/a.img" >/dev/null 2>&1; same $? 2 "a wrong password is refused"
printf '\n' | "$V" test "$W/a.img" >/dev/null 2>&1; same $? 1 "an empty password is refused"
same "$(blkid -p -s UUID -o value "$W/a.img")" "$u" "blkid finds the UUID"
same "$(blkid -p -s TYPE -o value "$W/a.img")/$(blkid -p -s LABEL -o value "$W/a.img")" crypto_LUKS/voidix "blkid finds the type and label"
same "$(dd if="$W/a.img" bs=1 skip=65536 count=4 status=none | tr -d '\0' | tr -cd SKUL)" "" "headers of an older volume are gone"
v=$(printf 'x12345678\n' | "$V" format "$W/a.img"); [ "$u" != "$v" ]; ok $? "every volume has another UUID"
printf '%s\n' "$PW" | "$V" test "$W/a.img" >/dev/null 2>&1; same $? 2 "the password of the volume before no longer opens it"
# The second header takes over when the first is damaged.
cp "$W/a.img" "$W/b.img"; dd if=/dev/urandom of="$W/b.img" bs=4096 count=4 conv=notrunc status=none
same "$(printf 'x12345678\n' | "$V" test "$W/b.img")" "$v" "the second header is used when the first is damaged"
truncate -s 10M "$W/small.img"; printf 'x\n' | "$V" format "$W/small.img" >/dev/null 2>&1; same $? 1 "a disk that is too small is refused"
printf 'x\n' | "$V" open "$W/a.img" ../evil >/dev/null 2>&1; same $? 1 "a name with a path in it is refused"

if [ -n "$CS" ]; then
	printf %s "$PW" > "$W/pw"
	printf '%s\n' "$PW" | "$V" format "$W/a.img" > "$W/uuid"
	"$CS" isLuks --type luks2 "$W/a.img"; ok $? "cryptsetup: is LUKS2"
	same "$("$CS" luksUUID "$W/a.img")" "$(cat "$W/uuid")" "cryptsetup: same UUID"
	"$CS" luksDump "$W/a.img" > "$W/dump" 2>"$W/dump.err"; ok $? "cryptsetup: luksDump"
	same "$(cat "$W/dump.err")" "" "cryptsetup: no complaints about the header"
	"$CS" open --test-passphrase --key-file "$W/pw" "$W/a.img"; ok $? "cryptsetup: the password opens it"
	printf wrong | "$CS" open --test-passphrase --key-file - "$W/a.img" 2>/dev/null; same $? 2 "cryptsetup: a wrong password does not"
	before=$(sha256sum < "$W/a.img")
	"$CS" repair --batch-mode "$W/a.img" > "$W/repair" 2>&1; ok $? "cryptsetup: repair finds nothing to do"
	same "$(sha256sum < "$W/a.img")" "$before" "cryptsetup: repair changed nothing"
	# The same volume key: cryptsetup adds a second password, and our code opens the volume with it.
	printf 'second one' | "$CS" luksAddKey --batch-mode --key-file "$W/pw" --pbkdf-memory 65536 --pbkdf-force-iterations 4 "$W/a.img" - ; ok $? "cryptsetup: adds a password"
	same "$(printf 'second one\n' | "$V" test "$W/a.img")" "$(cat "$W/uuid")" "our code opens it with that password too"
	sed -n '/^Data segments/,/^Digests/p' "$W/dump" | grep -v Digests
fi
# The strength a real disk gets, and how long one try takes with it.
unset VLUKS_MEMORY VLUKS_PASSES
printf 'full strength\n' | "$V" format "$W/a.img" >/dev/null; ok $? "format at full strength"
t0=$(date +%s%N); printf 'full strength\n' | "$V" test "$W/a.img" >/dev/null; ok $? "opens at full strength"; t1=$(date +%s%N)
dd if="$W/a.img" bs=4096 skip=1 count=3 status=none | tr -d '\0' | grep -o '"time":[0-9]*,"memory":[0-9]*,"cpus":[0-9]*'
echo "one try: $(( (t1 - t0) / 1000000 )) ms"
[ $bad = 0 ] && echo "vluks: all passed" || echo "vluks: FAILED"
exit $bad
