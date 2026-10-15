#!/bin/sh
# Tests for the Voidix LUKS2 unlocker code (core/luks), using cryptsetup
# and Python's cryptography package as independent references.
# Usage: tests/luks/run-tests.sh   (after: make -C core luks-tool in the dev root)
set -u
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=${TMPDIR:-/tmp}/voidix-luks-tests
LT=$REPO/core/luks-tool
rm -rf "$T"; mkdir -p "$T"
pass=0 fail=0
ok()  { pass=$((pass + 1)); echo "PASS  $1"; }
bad() { fail=$((fail + 1)); echo "FAIL  $1"; }
check() { if eval "$2" >/dev/null 2>&1; then ok "$1"; else bad "$1"; fi; }

# --- AES-XTS against Python's cryptography (OpenSSL) --------------------
xts_case() { # name keybytes sector first_iv step
	python3 -I - "$T" "$2" "$3" "$4" "$5" <<'EOF'
import os, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
t, kb, sector, iv0, step = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
key, data = os.urandom(kb), os.urandom(sector * 4)
out = b''
for i in range(4):
    tweak = (iv0 + i * step).to_bytes(16, 'little')
    e = Cipher(algorithms.AES(key), modes.XTS(tweak)).encryptor()
    out += e.update(data[i * sector:(i + 1) * sector]) + e.finalize()
open(t + '/key', 'w').write(key.hex())
open(t + '/plain', 'wb').write(data)
open(t + '/cipher', 'wb').write(out)
EOF
	check "XTS $1: encrypt matches OpenSSL" \
		"$LT xts \$(cat $T/key) $3 $4 $5 enc < $T/plain | cmp - $T/cipher"
	check "XTS $1: decrypt gives the plain text back" \
		"$LT xts \$(cat $T/key) $3 $4 $5 dec < $T/cipher | cmp - $T/plain"
}
xts_case "512-bit key, 4096-byte sectors, IV in 512-byte units" 64 4096 16 8
xts_case "256-bit key, 512-byte sectors (keyslot layout)" 32 512 0 1

# --- LUKS2 volumes made by cryptsetup ----------------------------------
mk() { # name extra-cryptsetup-args...
	img=$T/$1.img; shift
	truncate -s 40M "$img"
	printf voidix > "$T/pw"
	cryptsetup luksFormat --batch-mode --type luks2 --key-file "$T/pw" "$@" "$img" >/dev/null 2>&1
}
volkey() { # image -> hex key according to cryptsetup
	cryptsetup luksDump --batch-mode --dump-volume-key --key-file "$T/pw" "$1" 2>/dev/null |
		sed -n '/^MK dump:/,/^[^ \t]/p' | sed 's/MK dump://' | tr -d ' \t\n'
}
same_key() { # name image
	want=$(volkey "$2"); got=$(printf voidix | $LT key "$2" 2>/dev/null)
	if [ -n "$want" ] && [ "$want" = "$got" ]; then ok "$1"; else bad "$1 (cryptsetup '$want', ours '$got')"; fi
}

mk a --pbkdf argon2id --pbkdf-memory 65536 --pbkdf-parallel 2 --pbkdf-force-iterations 4 --sector-size 4096
same_key "argon2id, 512-bit key, 4096-byte sectors: same volume key as cryptsetup" "$T/a.img"
check "data segment read correctly (offset 16 MiB, 4096-byte sectors)" \
	"$LT dump $T/a.img | grep -q 'segment offset 16777216 size 0 iv_tweak 0 sector 4096 cipher aes-xts-plain64'"

mk b --pbkdf pbkdf2 --hash sha256 --pbkdf-force-iterations 1000 --key-size 256 --sector-size 512
same_key "pbkdf2, 256-bit key, 512-byte sectors: same volume key" "$T/b.img"

mk c --pbkdf argon2i --pbkdf-memory 32768 --pbkdf-parallel 1 --pbkdf-force-iterations 4
same_key "argon2i: same volume key" "$T/c.img"

check "wrong password is refused" "! printf wrong | $LT key $T/a.img"
check "wrong password says so" "printf wrong | $LT key $T/a.img 2>&1 | grep -q 'wrong password'"

printf second > "$T/pw2"
cryptsetup luksAddKey --batch-mode --key-file "$T/pw" --pbkdf argon2id --pbkdf-memory 32768 \
	--pbkdf-force-iterations 4 "$T/a.img" "$T/pw2" >/dev/null 2>&1
check "second keyslot: new password works" "[ \"\$(printf second | $LT key $T/a.img)\" = \"$(volkey "$T/a.img")\" ]"
check "second keyslot: first password still works" "[ \"\$(printf voidix | $LT key $T/a.img)\" = \"$(volkey "$T/a.img")\" ]"

cp "$T/a.img" "$T/damaged.img"
dd if=/dev/urandom of="$T/damaged.img" bs=1 seek=1000 count=64 conv=notrunc 2>/dev/null
check "damaged primary header: the backup copy is used" \
	"[ \"\$(printf voidix | $LT key $T/damaged.img)\" = \"$(volkey "$T/a.img")\" ]"

dd if=/dev/urandom of="$T/a.img" bs=1 seek=32768 count=4096 conv=notrunc 2>/dev/null
check "damaged keyslot (slot 0) is refused, not mis-decoded" "! printf voidix | $LT key $T/a.img"

truncate -s 40M "$T/plain.img"
check "not a LUKS volume is refused" "! printf voidix | $LT key $T/plain.img"

echo "$pass passed, $fail failed"
[ "$fail" = 0 ]
