#!/bin/sh
# (2026-11-13) A small encrypted test disk for unlock-test.py: LUKS2 like the stick (argon2id 1 GiB, 4 threads,
# 4 iterations, aes-xts 512-bit, 4096-byte sectors, password "voidix"), with the UUID the boot file expects, holding
# ext4 with one system version whose /usr/bin/vinit is a stand-in (fakeinit.c: writes a marker and powers off).
# Added after round 18: the m10a boot file was only smoke-tested without a disk, and crashed on the laptop right after
# the password (its vunlock was linked by the first-stage cross compiler, whose unwinder cannot end threads).
# usage: make-unlock-disk.sh UUID OUT.img   (needs cryptsetup, mkfs.ext4, luks-tool from core/)
set -eu
UUID=$1 OUT=$2
HERE=$(cd "$(dirname "$0")" && pwd)
LT=${LUKS_TOOL:-/home/claude/build/coreb/luks-tool}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
printf %s voidix > $T/pw
truncate -s 600M "$OUT"
cryptsetup luksFormat --batch-mode --type luks2 --cipher aes-xts-plain64 --key-size 512 --sector-size 4096 \
	--pbkdf argon2id --pbkdf-memory 1048576 --pbkdf-parallel 4 --pbkdf-force-iterations 4 --label voidix \
	--uuid "$UUID" --key-file $T/pw "$OUT"
gcc -static -O1 -o $T/fakeinit "$HERE/fakeinit.c"
R=$T/root
mkdir -p $R/var/lib/vx/generations/1/bin $R/usr $R/etc $R/dev $R/proc $R/sys $R/run $R/tmp $R/var/log
cp $T/fakeinit $R/var/lib/vx/generations/1/bin/vinit
printf '# System versions\ncurrent = 1\nprevious = 0\ntries = 0\n' > $R/var/lib/vx/boot
OFF=$($LT dump "$OUT" | sed -n 's/^segment offset \([0-9]*\).*/\1/p')
truncate -s $((600 * 1048576 - OFF)) $T/plain.img
mkfs.ext4 -q -F -b 4096 -L voidix -E lazy_itable_init=1,lazy_journal_init=1,nodiscard,root_owner=0:0 -d $R $T/plain.img
# All blocks counted as used (the image is small): simpler than reading the bitmaps.
echo "0 $(( (600 * 1048576 - OFF) / 4096 ))" > $T/used
$LT encrypt "$OUT" $T/plain.img $T/used < $T/pw
