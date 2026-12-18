#!/bin/sh
# (2026-11-13) Test of install/ssd-install.sh on loop devices: a 40 GiB "SSD" with a boot partition and a mounted btrfs
# standing in for Arch (3 GB of random data), and a "stick" (boot partition with files, LUKS2 header with a system).
# Runs check, partition (twice: the second run is the "after a restart" path), copy and bootentry, then checks that
# Arch's data is intact, its btrfs is clean and fills its smaller partition, the table survives a re-attach (a
# restart), and the copy kept owners, hard links, symlinks, sparse files and file capabilities.
# The sandbox has no device-mapper, no vfat and no EFI variables, so stand-ins are written for cryptsetup open/close
# (the LUKS partitions map to plain images), FAT mounts (mtools) and efibootmgr; the real cryptsetup formats the
# headers. Needs: sfdisk, partx, btrfs-progs, mtools, attr, rsync, cryptsetup, e2fsprogs. About a minute.
set -eu
REPO=$(cd "$(dirname "$0")/../.." && pwd)
T=${T:-/tmp/claude-0/ssd-install-test}
pass=0 fail=0
ok()  { echo "ok   $1"; pass=$((pass+1)); }
bad() { echo "FAIL $1"; fail=$((fail+1)); }
cleanup() {
	umount -R $T/archroot 2>/dev/null || true; umount $T/m 2>/dev/null || true
	for f in nvme stick stick-plain ssd-plain; do for l in $(losetup -j $T/$f.img -O NAME -n 2>/dev/null); do partx -d $l 2>/dev/null || true; losetup -d $l || true; done; done
	[ -n "${UDEVPID:-}" ] && kill $UDEVPID 2>/dev/null || true
}
cleanup; rm -rf $T; mkdir -p $T/archroot $T/mock $T/m /dev/mapper; trap cleanup EXIT
# udev stand-in: /dev nodes for loop partitions
cat > $T/udev.sh <<'EOF'
while :; do
	for s in /sys/block/loop*/loop*p*; do [ -e "$s/dev" ] || continue; n=${s##*/}; mm=$(cat $s/dev)
		want=$(printf '%x:%x' ${mm%:*} ${mm#*:}); [ "$(stat -c '%t:%T' /dev/$n 2>/dev/null)" = "$want" ] || { rm -f /dev/$n; mknod /dev/$n b ${mm%:*} ${mm#*:}; }; done
	for d in /dev/loop*p*; do [ -e "$d" ] || continue; n=${d##*/}; [ -e /sys/block/${n%p*}/$n ] || rm -f $d; done
	sleep 0.2
done
EOF
sh $T/udev.sh & UDEVPID=$!
waitdev() { for d in "$@"; do i=0; while [ ! -b $d ] && [ $i -lt 100 ]; do sleep 0.1; i=$((i+1)); done; [ -b $d ] || { echo "no $d"; exit 1; }; done; }

cd $T
truncate -s 40G nvme.img; printf 'label: gpt\n,1GiB,U\n,,L\n' | sfdisk -q nvme.img
D=$(losetup -f --show nvme.img); { partx -d $D 2>/dev/null || true; partx -a $D; }; sleep 1
waitdev ${D}p1 ${D}p2; mkfs.fat -F32 ${D}p1 >/dev/null; mkfs.btrfs -q -f ${D}p2; mount ${D}p2 archroot
dd if=/dev/urandom of=archroot/data bs=1M count=3000 status=none; sync; SUM=$(sha256sum archroot/data | cut -c1-64)

truncate -s 3G stick.img; printf 'label: gpt\n,512MiB,U\n,,L\n' | sfdisk -q stick.img
S=$(losetup -f --show stick.img); { partx -d $S 2>/dev/null || true; partx -a $S; }; sleep 1
waitdev ${S}p1 ${S}p2; mkfs.fat -F32 -n VOIDIX ${S}p1 >/dev/null
printf voidix > pw
cryptsetup luksFormat -q --type luks2 --pbkdf argon2id --pbkdf-memory 65536 --pbkdf-force-iterations 4 \
	--uuid 11111111-2222-4333-8444-555555555555 --key-file pw ${S}p2
echo tool > t1; echo old > t2
MTOOLS_SKIP_CHECK=1 mmd -i ${S}p1 ::/tools ::/EFI ::/EFI/BOOT 2>/dev/null
for x in "t1 ::/tools/gcc-16.2.0-2.vx" "t2 ::/EFI/BOOT/BOOTX64.EFI" "t2 ::/EFI/BOOT/voidix-boot-before-m10a.efi"; do
	MTOOLS_SKIP_CHECK=1 mcopy -i ${S}p1 $x 2>/dev/null; done
truncate -s 2G stick-plain.img ssd-plain.img; mkfs.ext4 -q -L voidix stick-plain.img
mount stick-plain.img m
mkdir -p m/var/lib/vx/generations/25/bin m/root/kit/out m/home/voidix m/usr
cp /bin/ls m/var/lib/vx/generations/25/bin/pingx
setfattr -n security.capability -v 0sAQAAAgAgAAAAAAAAAAAAAAAAAAA= m/var/lib/vx/generations/25/bin/pingx
echo h > m/home/voidix/a; ln m/home/voidix/a m/home/voidix/hardlink; ln -s ../a m/home/voidix/sym
truncate -s 1G m/home/voidix/sparse; echo old-go > m/root/kit/go.sh; chown 20001:20001 m/home/voidix/a; chmod 700 m/home/voidix
dd if=/dev/urandom of=m/var/lib/vx/generations/25/bin/big bs=1M count=200 status=none
umount m
SL=$(losetup -f --show stick-plain.img); QL=$(losetup -f --show ssd-plain.img)

cat > mock/cryptsetup <<EOF
#!/bin/sh
REAL=\$(PATH=/usr/sbin:/sbin:/usr/bin:/bin command -v cryptsetup)
case "\$1" in
open) shift; while case "\$1" in --*) true;; *) false;; esac; do shift; done
	\$REAL isLuks "\$1" || exit 1; read -r pw; [ "\$pw" = voidix ] || exit 2
	case "\$1" in ${S}p2) ln -sf $SL /dev/mapper/\$2;; ${D}p4) ln -sf $QL /dev/mapper/\$2;; *) exit 3;; esac ;;
close) rm -f /dev/mapper/\$2 ;;
luksFormat) shift; read -r pw; read -r pw2; [ "\$pw" = "\$pw2" ] || exit 2; printf %s "\$pw" > $T/fmtpw
	exec \$REAL luksFormat --key-file $T/fmtpw --pbkdf-memory 65536 \$(echo "\$*" | sed 's/--verify-passphrase//; s/--pbkdf-memory [0-9]*//') ;;
*) exec \$REAL "\$@" ;;
esac
EOF
cat > mock/mount <<'EOF'
#!/bin/sh
args="$*"; ro=0; while case "$1" in -o) case "$2" in *ro*) ro=1;; esac; shift 2; true;; -*) shift; true;; *) false;; esac; do :; done
if [ -n "${2:-}" ] && [ "$(blkid -s TYPE -o value "$1" 2>/dev/null)" = vfat ]; then
	mkdir -p "$2"; /usr/bin/mount -t tmpfs vfatmock "$2"
	MTOOLS_SKIP_CHECK=1 mcopy -s -n -m -i "$1" '::/*' "$2/" 2>/dev/null || true
	echo "$1 $ro" > "$2/.vfatmock"; exit 0
fi
exec /usr/bin/mount $args
EOF
cat > mock/umount <<'EOF'
#!/bin/sh
for dir in "$@"; do
	if [ -f "$dir/.vfatmock" ]; then read -r dev ro < "$dir/.vfatmock"; rm "$dir/.vfatmock"
		[ "$ro" = 0 ] && for f in "$dir"/*; do MTOOLS_SKIP_CHECK=1 mcopy -s -o -m -i "$dev" "$f" ::/ 2>/dev/null; done
		/usr/bin/umount "$dir"
	else /usr/bin/umount "$dir" || exit 1; fi
done
EOF
cat > mock/efibootmgr <<EOF
#!/bin/sh
S=$T/efistate
[ -f \$S ] || printf 'BootCurrent: 0001\nBootOrder: 0000,0001,2001\nBoot0000* Windows Boot Manager\tHD(1)\nBoot0001* Linux Boot Manager\tHD(1)\nBoot2001* EFI USB Device\tRC\n' > \$S
case "\$1" in
--create) o=\$(sed -n 's/^BootOrder: //p' \$S); sed -i "s/^BootOrder: .*/BootOrder: 0003,\$o/" \$S; printf 'Boot0003* Voidix\tHD(3)\n' >> \$S ;;
-o) sed -i "s/^BootOrder: .*/BootOrder: \$2/" \$S; exit 0 ;;
esac
cat \$S
EOF
chmod +x mock/*; mkdir -p fakeefi
export PATH=$T/mock:$PATH DISK=$D ARCH_ROOT=$T/archroot LUKS_MIB=8192 ESP_MIB=512 \
	STICK_UUID=11111111-2222-4333-8444-555555555555 MNT=$T/mnt KITDIR=$REPO/kit EFI_SYSFS=$T/fakeefi
I=$REPO/install/ssd-install.sh
EFI=$T/test.efi
printf 'test EFI fixture\n' > "$EFI"
export LUKS_UUID=00000000-0000-4000-8000-000000000001 ESP_ID=1234ABCD
BOOT_SHA256=$(sha256sum "$EFI" | cut -d' ' -f1)
export BOOT_SHA256

sh $I check > check.log 2>&1 && grep -q "check OK" check.log && ok "check: plan shown, nothing changed" || bad "check: $(tail -2 check.log)"
echo no | sh $I partition > p0.log 2>&1 && bad "partition went on without yes" || { [ "$(sfdisk -d $D | grep -c '^/dev/')" = 2 ] && ok "partition stops without \"yes\"" || bad "partition changed something without yes"; }
echo yes | sh $I partition > p1.log 2>&1 && grep -q "partition OK" p1.log && ok "partition: Arch shrunk, two partitions added" || bad "partition: $(tail -3 p1.log)"
sh $I partition > p2.log 2>&1 && grep -q "already changed" p2.log && grep -q "partition OK" p2.log && ok "partition again (after a restart): finishes, changes nothing more" || bad "partition again: $(tail -3 p2.log)"
[ "$(sha256sum archroot/data | cut -c1-64)" = "$SUM" ] && ok "Arch's data intact" || bad "Arch's data changed"
[ "$(btrfs filesystem show --raw archroot | sed -n 's/.*devid *[0-9]* size \([0-9]*\) .*/\1/p')" = "$(blockdev --getsize64 ${D}p2)" ] && ok "Arch's btrfs fills its smaller partition" || bad "btrfs size"
btrfs scrub start -B archroot 2>&1 | grep -q "no errors" && ok "Arch's btrfs scrub: no errors" || bad "scrub"
printf 'yes\nvoidix\nvoidix\nvoidix\nvoidix\n' | sh $I copy "$EFI" > c.log 2>&1 && grep -q "copy OK" c.log && ok "copy: encrypted disk made, system and boot partition copied" || bad "copy: $(tail -3 c.log)"
mount ssd-plain.img m
getfattr -n security.capability m/var/lib/vx/generations/25/bin/pingx >/dev/null 2>&1 && ok "file capability kept" || bad "capability lost"
[ "$(stat -c '%h %u' m/home/voidix/hardlink)" = "2 20001" ] && [ "$(readlink m/home/voidix/sym)" = ../a ] && [ "$(stat -c %a m/home/voidix)" = 700 ] && ok "hard link, owner, symlink and mode kept" || bad "links/owners"
[ "$(du -k m/home/voidix/sparse | cut -f1)" -lt 100 ] && ok "sparse file stays sparse" || bad "sparse file filled"
grep -q boot_part m/root/kit/go.sh && [ -f m/root/kit/boot-part.sh ] && ok "the copy has the new kit scripts" || bad "kit scripts"
umount m
[ "$(cryptsetup luksUUID ${D}p4)" = 00000000-0000-4000-8000-000000000001 ] && ok "encrypted disk has the boot file's UUID" || bad "LUKS UUID"
[ "$(MTOOLS_SKIP_CHECK=1 mcopy -i ${D}p3 ::/EFI/BOOT/BOOTX64.EFI - 2>/dev/null | sha256sum | cut -c1-64)" = "$(sha256sum < $EFI | cut -c1-64)" ] &&
	MTOOLS_SKIP_CHECK=1 mdir -i ${D}p3 ::/tools 2>/dev/null | grep -q gcc && ok "boot partition: boot file and build tools" || bad "boot partition contents"
[ "$(blkid -s UUID -o value ${D}p3)" = 1234-ABCD ] && ok "boot partition volume id 1234-ABCD (voidix.esp)" || bad "volume id"
sh $I bootentry > b.log 2>&1 && grep -q "BootOrder: 0000,0001,2001,0003" b.log && ok "boot entry added last, Windows stays first" || bad "bootentry: $(tail -3 b.log)"
umount archroot; losetup -d $D; sleep 1; D2=$(losetup -f --show nvme.img); { partx -d $D2 2>/dev/null || true; partx -a $D2; }; sleep 1
waitdev ${D2}p2; mount ${D2}p2 archroot && [ "$(sha256sum archroot/data | cut -c1-64)" = "$SUM" ] && sfdisk --verify $D2 2>&1 | grep -q "No errors" &&
	ok "after a restart: table valid, Arch mounts, data intact" || bad "after restart"
echo "RESULT pass=$pass fail=$fail"
[ "$fail" = 0 ]
