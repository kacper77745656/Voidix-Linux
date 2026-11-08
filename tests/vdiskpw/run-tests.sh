#!/bin/sh
# Tests for vdiskpw (core/luks change-password code) against cryptsetup.
# Usage: tests/vdiskpw/run-tests.sh   (after: make -C core vdiskpw/vdiskpw luks-tool in the dev root)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
HERE=$REPO/tests/vdiskpw
T=${TMPDIR:-/tmp}/voidix-vdiskpw-tests
VD=$REPO/core/vdiskpw/vdiskpw
LT=$REPO/core/luks-tool
rm -rf "$T"; mkdir -p "$T"
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "PASS  $1"; }
bad() { fail=$((fail + 1)); echo "FAIL  $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }

cc -shared -fPIC -O1 -o "$T/crash.so" "$HERE/crash.c" -ldl || { echo "cannot build the crash shim"; exit 1; }

mk() { # name extra-cryptsetup-args...
	img=$T/$1.img; shift
	truncate -s 40M "$img"
	printf voidix > "$T/pw"
	cryptsetup luksFormat --batch-mode --type luks2 --key-file "$T/pw" "$@" "$img" >/dev/null 2>&1
}
volkey() { # image password -> volume key hex according to cryptsetup
	printf '%s' "$2" > "$T/kf"
	cryptsetup luksDump --batch-mode --dump-volume-key --key-file "$T/kf" "$1" 2>/dev/null |
		sed -n '/^MK dump:/,/^[^ \t]/p' | sed 's/MK dump://' | tr -d ' \t\n'
}
opens() { # image password -> 0 if cryptsetup accepts it
	printf '%s' "$2" > "$T/kf"
	cryptsetup open --test-passphrase --key-file "$T/kf" "$1" >/dev/null 2>&1
}
ours() { printf '%s' "$2" | $LT key "$1" 2>/dev/null; }
change() { # image old new -> prints the tool's line; status is the tool's
	printf '%s\n%s\n' "$2" "$3" | $VD "$1"
}
nslots() { cryptsetup luksDump "$1" 2>/dev/null | sed -n '/^Keyslots:/,/^Tokens:/p' | grep -c '^  [0-9]*: luks2'; }

ARGS="--pbkdf argon2id --pbkdf-memory 32768 --pbkdf-parallel 1 --pbkdf-force-iterations 4"

# --- the normal change ---------------------------------------------------
mk a $ARGS
want=$(volkey "$T/a.img" voidix)
out=$(change "$T/a.img" voidix "new password 1"); st=$?
check "change: exits 0" "[ $st -eq 0 ]"
check "change: says so" "echo '$out' | grep -q 'was changed'"
check "change: new password opens it (cryptsetup)" "opens $T/a.img 'new password 1'"
check "change: old password no longer opens it" "! opens $T/a.img voidix"
check "change: volume key unchanged (cryptsetup)" "[ \"$want\" = \"\$(volkey $T/a.img 'new password 1')\" ]"
check "change: volume key unchanged (ours)" "[ \"$want\" = \"\$(ours $T/a.img 'new password 1')\" ]"
check "change: exactly one keyslot left" "[ \$(nslots $T/a.img) -eq 1 ]"
check "change: luksDump reads the header (checksum, JSON)" "cryptsetup luksDump $T/a.img"
dd if=$T/a.img bs=1 skip=4096 count=12288 2>/dev/null | tr -d '\000' > $T/ja
dd if=$T/a.img bs=1 skip=20480 count=12288 2>/dev/null | tr -d '\000' > $T/jb
check "change: both header copies hold the same metadata (JSON)" "[ -s $T/ja ] && cmp -s $T/ja $T/jb"

# both header copies must carry the same sequence number and metadata
seq1=$(dd if=$T/a.img bs=1 skip=16 count=8 2>/dev/null | od -An -tx1 | tr -d ' \n')
seq2=$(dd if=$T/a.img bs=1 skip=16400 count=8 2>/dev/null | od -An -tx1 | tr -d ' \n')
check "change: both header copies have the same sequence number" "[ '$seq1' = '$seq2' ]"

# --- refusals leave the image alone ---------------------------------------
sum=$(sha256sum < "$T/a.img")
out=$(change "$T/a.img" wrong "another password"); st=$?
check "wrong old password: refused" "[ $st -ne 0 ]"
check "wrong old password: says so" "echo '$out' | grep -q 'wrong'"
check "wrong old password: image untouched" "[ '$sum' = \"\$(sha256sum < $T/a.img)\" ]"
out=$(change "$T/a.img" "new password 1" "short"); st=$?
check "too short: refused" "[ $st -ne 0 ] && echo '$out' | grep -q 'at least 8'"
check "too short: image untouched" "[ '$sum' = \"\$(sha256sum < $T/a.img)\" ]"
out=$(change "$T/a.img" "new password 1" "new password 1"); st=$?
check "same password: refused" "[ $st -ne 0 ] && echo '$out' | grep -q 'same'"
check "same password: image untouched" "[ '$sum' = \"\$(sha256sum < $T/a.img)\" ]"
out=$(printf 'only one line' | $VD "$T/a.img"); st=$?
check "one line only: refused" "[ $st -ne 0 ]"
check "no such device: refused" "! printf 'a\nbbbbbbbbb\n' | $VD $T/nothing.img"

# --- passwords with spaces, symbols and non-ASCII characters -----------------
pw2='pässwörd with spaces & "quotes" \ 日本'
out=$(change "$T/a.img" "new password 1" "$pw2"); st=$?
check "unusual characters: change works" "[ $st -eq 0 ]"
check "unusual characters: cryptsetup accepts it" "opens $T/a.img '$pw2'"

# --- a second keyslot stays as it is -------------------------------------
mk b $ARGS
printf second > "$T/pw2"
cryptsetup luksAddKey --batch-mode --key-file "$T/pw" $ARGS "$T/b.img" "$T/pw2" >/dev/null 2>&1
change "$T/b.img" voidix "changed first one" >/dev/null
check "two keyslots: the other password still works" "opens $T/b.img second"
check "two keyslots: the changed one works" "opens $T/b.img 'changed first one'"
check "two keyslots: the old one is gone" "! opens $T/b.img voidix"
check "two keyslots: still two" "[ \$(nslots $T/b.img) -eq 2 ]"

# --- many changes in a row: the keyslot area does not run out or overlap -------
mk c $ARGS
wc=$(volkey "$T/c.img" voidix)
cur=voidix
good=1
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do
	nxt="round $i password"
	if ! change "$T/c.img" "$cur" "$nxt" >/dev/null; then good=0; break; fi
	cur=$nxt
done
check "12 changes in a row all work" "[ $good -eq 1 ]"
check "after 12 changes the last password opens it" "opens $T/c.img '$cur'"
check "after 12 changes: header still valid" "cryptsetup luksDump $T/c.img"
check "after 12 changes: volume key unchanged" "[ \"$wc\" = \"\$(volkey $T/c.img '$cur')\" ]"

# --- other kinds of volume ------------------------------------------------
mk d --pbkdf pbkdf2 --hash sha256 --pbkdf-force-iterations 2000 --key-size 256 --sector-size 512
w=$(volkey "$T/d.img" voidix)
change "$T/d.img" voidix "pbkdf two password" >/dev/null
check "pbkdf2, 256-bit key: works and key unchanged" "[ \"$w\" = \"\$(volkey $T/d.img 'pbkdf two password')\" ]"
mk e --pbkdf argon2i --pbkdf-memory 32768 --pbkdf-parallel 1 --pbkdf-force-iterations 4 --sector-size 4096
w=$(volkey "$T/e.img" voidix)
change "$T/e.img" voidix "argon two i password" >/dev/null
check "argon2i, 4096-byte sectors: works and key unchanged" "[ \"$w\" = \"\$(volkey $T/e.img 'argon two i password')\" ]"

# --- a damaged primary header is healed -------------------------------------
mk f $ARGS
dd if=/dev/urandom of="$T/f.img" bs=1 seek=1000 count=64 conv=notrunc 2>/dev/null
out=$(change "$T/f.img" voidix "healed password"); st=$?
check "damaged primary: change works through the backup copy" "[ $st -eq 0 ] && opens $T/f.img 'healed password'"
check "damaged primary: both copies valid afterwards" "cryptsetup luksDump $T/f.img"

# --- a crash at any point must leave a disk that still opens -------------------
mk g $ARGS
cp "$T/g.img" "$T/g0.img"
VX_COUNT_FILE=$T/count LD_PRELOAD=$T/crash.so sh -c "printf 'voidix\nafter crash pw\n' | $VD $T/g.img" >/dev/null
total=$(cat "$T/count")
check "crash test: the tool makes some writes ($total)" "[ $total -ge 5 ]"
gw=$(volkey "$T/g0.img" voidix)
for torn in 0 1; do
	n=1
	while [ $n -le $total ]; do
		cp "$T/g0.img" "$T/g1.img"
		if [ $torn -eq 1 ]; then export VX_CRASH_TORN=1; else unset VX_CRASH_TORN; fi
		VX_CRASH_AT=$n LD_PRELOAD=$T/crash.so sh -c "printf 'voidix\nafter crash pw\n' | $VD $T/g1.img" >/dev/null 2>&1
		o=0; nw=0
		opens "$T/g1.img" voidix && o=1
		opens "$T/g1.img" "after crash pw" && nw=1
		k=""
		if [ $o -eq 1 ]; then k=$(volkey "$T/g1.img" voidix); else k=$(volkey "$T/g1.img" "after crash pw"); fi
		d=0
		cryptsetup luksDump "$T/g1.img" >/dev/null 2>&1 && d=1
		if [ "$k" = "$gw" ] && [ $d -eq 1 ] && { [ $o -eq 1 ] || [ $nw -eq 1 ]; }; then
			ok "crash at write $n of $total (torn=$torn): disk opens (old=$o new=$nw), key unchanged"
		else
			bad "crash at write $n of $total (torn=$torn): old=$o new=$nw dump=$d"
		fi
		# the image must also be usable for the next change
		if [ $o -eq 1 ]; then cur=voidix; else cur="after crash pw"; fi
		change "$T/g1.img" "$cur" "recovered password" >/dev/null
		check "crash at write $n (torn=$torn): another change works afterwards" "opens $T/g1.img 'recovered password'"
		n=$((n + 1))
	done
done
unset VX_CRASH_TORN

echo
echo "RESULT SUMMARY pass=$pass fail=$fail"
[ $fail -eq 0 ]
