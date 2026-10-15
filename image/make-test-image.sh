#!/bin/sh
# Build the Voidix test image for a USB stick (milestone 5, decided 2026-10-15):
#   4 GiB, GPT: 512 MiB FAT32 boot partition with EFI/BOOT/BOOTX64.EFI,
#   the rest one LUKS2 partition (password "voidix", test stick only)
#   holding ext4 with the system as generation 1.
# The LUKS2 header is made by the workspace's cryptsetup; the data is
# encrypted by our own code (luks-tool), which first unlocks that header,
# so the image also cross-checks the unlocker. Only blocks ext4 uses are
# encrypted; the rest stays zero, which keeps the compressed image small.
# Usage: image/make-test-image.sh [ARGON2_ITERATIONS]
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
DEVICE=galaxybook5pro
OUT=${IMAGE_OUT:-$WORK/image}
FINAL=$WORK/repo/final
VX=$REPO/vx/vx
LT=${LUKS_TOOL:-$WORK/bin/luks-tool}
PASSWORD=voidix
ITER=${1:-4}                       # Argon2 time cost; tuned to ~1 s on the laptop
MEM=${LUKS_MEMORY:-1048576}        # Argon2 memory in KiB (1 GiB; QEMU-only test images may use less)
SIZE_MB=4096 ESP_MB=512
LUKS_MB=$((SIZE_MB - 1 - ESP_MB - 1))   # 1 MiB before the ESP, 1 MiB for the backup GPT
mkdir -p "$OUT"

echo "== 1. system tree"
R=$OUT/root
rm -rf "${R:?}"
mkdir -p "$R"
for d in usr etc var home boot dev proc sys run tmp; do mkdir -p "$R/$d"; done
ln -s usr/bin "$R/bin"; ln -s usr/bin "$R/sbin"; ln -s usr/lib "$R/lib"; ln -s usr/lib "$R/lib64"
chmod 1777 "$R/tmp"
BASE="glibc gcc-libs bash coreutils grep sed gawk findutils diffutils tar gzip xz xz-libs
      util-linux util-linux-libs e2fsprogs dosfstools tzdata zstd zstd-libs zlib mbedtls vx
      nano ncurses-libs procps-ng curl curl-libs ca-certificates
      gmp mpfr file file-libs bzip2-libs ncurses voidix-core firmware-$DEVICE"
pkgs=
for p in $BASE; do
	f=$(ls -v "$FINAL/$p"-[0-9]*.vx 2>/dev/null | tail -1)
	[ -n "$f" ] || { echo "missing package $p"; exit 1; }
	pkgs="$pkgs $f"
done
$VX --root "$R" install $pkgs >/dev/null
$VX --root "$R" verify >/dev/null
# ncurses (for tic/clear/reset) brings its full terminfo database; fine for now.
mkdir -p "$R/var/lib/vx/generations"
mv "$R/usr" "$R/var/lib/vx/generations/1"
mkdir "$R/usr"
printf '# System versions (generations). Written by vx; vunlock and vinit update tries.\ncurrent = 1\nprevious = 0\ntries = 0\n' > "$R/var/lib/vx/boot"
install -m 644 "$REPO/image/etc/passwd" "$REPO/image/etc/group" "$REPO/image/etc/hosts" "$R/etc/"
install -d -m 700 "$R/home/voidix"
install -d -m 1777 "$R/var/tmp"
install -d -m 755 "$R/var/log" "$R/var/cache" "$R/var/empty"
echo "   $(du -sh "$R/var/lib/vx/generations/1" | cut -f1) system files"

echo "== 2. LUKS2 header (cryptsetup, argon2id $((MEM / 1024)) MiB, 4 threads, $ITER iterations)"
L=$OUT/luks.img
rm -f "$L"
truncate -s "${LUKS_MB}M" "$L"
printf %s "$PASSWORD" > "$OUT/pw"
cryptsetup luksFormat --batch-mode --type luks2 --cipher aes-xts-plain64 --key-size 512 \
	--sector-size 4096 --pbkdf argon2id --pbkdf-memory "$MEM" --pbkdf-parallel 4 \
	--pbkdf-force-iterations "$ITER" --label voidix --key-file "$OUT/pw" "$L"
UUID=$(cryptsetup luksUUID "$L")
echo "   LUKS UUID $UUID"

echo "== 3. ext4 filesystem with the system"
P=$OUT/plain.img
rm -f "$P"
OFF=$($LT dump "$L" | sed -n 's/^segment offset \([0-9]*\).*/\1/p')
truncate -s $((LUKS_MB * 1048576 - OFF)) "$P"
mkfs.ext4 -q -F -b 4096 -L voidix -i 32768 -J size=16 \
	-E lazy_itable_init=1,lazy_journal_init=1,nodiscard,root_owner=0:0 -d "$R" "$P"
e2fsck -fn "$P" >/dev/null
# Blocks in use according to the block bitmaps ("start count" per line).
dumpe2fs "$P" 2>/dev/null | python3 -I -c '
import re, sys
used = []
grp = None
for line in sys.stdin:
    m = re.match(r"Group \d+: \(Blocks (\d+)-(\d+)", line)
    if m:
        grp = (int(m.group(1)), int(m.group(2)))
        continue
    m = re.match(r"\s+Free blocks: (.*)", line)
    if m and grp:
        free = []
        for part in filter(None, (p.strip() for p in m.group(1).split(","))):
            a, _, b = part.partition("-")
            free.append((int(a), int(b or a)))
        pos = grp[0]
        for a, b in sorted(free):
            if a > pos: used.append((pos, a - pos))
            pos = b + 1
        if pos <= grp[1]: used.append((pos, grp[1] - pos + 1))
        grp = None
for s, n in used: print(s, n)
' > "$OUT/used-blocks"
echo "   $(awk '{n += $2} END {printf "%d MiB", n * 4096 / 1048576}' "$OUT/used-blocks") in use"

echo "== 4. encrypting it with our own code (unlocks the cryptsetup header first)"
$LT encrypt "$L" "$P" "$OUT/used-blocks" < "$OUT/pw"

echo "== 5. boot file (kernel + vunlock + firmware, command line with the disk UUID)"
STAGE=$OUT/initramfs
rm -rf "${STAGE:?}"
mkdir -p "$STAGE"
cp "$R/var/lib/vx/generations/1/lib/voidix/vunlock" "$STAGE/init"
FW=$WORK/firmware/$DEVICE
LIST=$STAGE/initramfs.list
{
	echo "dir /dev 0755 0 0"
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "dir /proc 0755 0 0"
	echo "dir /sys 0755 0 0"
	echo "dir /sysroot 0755 0 0"
	echo "dir /usr 0755 0 0"
	echo "dir /usr/lib 0755 0 0"
	echo "slink /lib usr/lib 0777 0 0"
	echo "file /init $STAGE/init 0755 0 0"
	echo "dir /usr/lib/firmware 0755 0 0"
	(cd "$FW" && find . -mindepth 1 ! -path './intel-ucode*' | sort) | while read -r f; do
		f=${f#./}
		if [ -L "$FW/$f" ]; then echo "slink /usr/lib/firmware/$f $(readlink "$FW/$f") 0777 0 0"
		elif [ -d "$FW/$f" ]; then echo "dir /usr/lib/firmware/$f 0755 0 0"
		else echo "file /usr/lib/firmware/$f $FW/$f 0644 0 0"; fi
	done
} > "$LIST"
# driver_async_probe=xe: the password screen appears (on the firmware's
# screen) while the GPU driver starts in parallel.
"$REPO/kernel/build.sh" "$DEVICE" "$LIST" "voidix.disk=$UUID driver_async_probe=xe" "$OUT/BOOTX64.EFI" > "$OUT/kernel-build.log" 2>&1 ||
	{ tail -20 "$OUT/kernel-build.log"; exit 1; }
grep -E "^[0-9]+ requested|^== built" "$OUT/kernel-build.log"

echo "== 6. boot partition"
E=$OUT/esp.img
rm -f "$E"
truncate -s "${ESP_MB}M" "$E"
mkfs.fat -F 32 -n VOIDIX "$E" >/dev/null
mmd -i "$E" ::/EFI ::/EFI/BOOT
mcopy -i "$E" "$OUT/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI

echo "== 7. disk image"
IMG=$OUT/voidix-test.img
rm -f "$IMG"
truncate -s "${SIZE_MB}M" "$IMG"
sfdisk -q "$IMG" <<EOF
label: gpt
start=1MiB, size=${ESP_MB}MiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="Voidix boot"
start=$((1 + ESP_MB))MiB, size=${LUKS_MB}MiB, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name="Voidix system"
EOF
dd if="$E" of="$IMG" bs=1M seek=1 conv=notrunc,sparse status=none
dd if="$L" of="$IMG" bs=1M seek=$((1 + ESP_MB)) conv=notrunc,sparse status=none
rm -f "$OUT/pw" "$P"
zstd -q -f -19 -T0 --long=27 "$IMG" -o "$IMG.zst"
echo "== done: $IMG ($(du -h --apparent-size "$IMG" | cut -f1)), compressed $(du -h "$IMG.zst" | cut -f1)"
sha256sum "$IMG.zst" | tee "$IMG.zst.sha256"
