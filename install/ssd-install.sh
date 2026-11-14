#!/bin/sh
# Install Voidix next to Arch on the laptop's 1 TB SSD (maintainer, 2026-11-13). Run as root from Arch on the laptop,
# with the Voidix stick plugged in. One step at a time; each step checks what it needs and stops at anything unexpected.
#
#   sh ssd-install.sh check        read only: shows the disk and what would be done
#   sh ssd-install.sh partition    shrinks Arch's btrfs and its partition, adds Voidix's boot partition and its
#                                  encrypted partition at the end of the disk (asks you to type "yes")
#   sh ssd-install.sh copy
#                                  makes the encrypted disk (you type the password), copies the stick's whole system
#                                  onto it file by file, and the stick's boot partition plus the new boot file onto
#                                  the new boot partition (the stick is only read)
#   sh ssd-install.sh bootentry    adds "Voidix" to the laptop's boot menu and keeps the boot order as it was
#                                  (Windows stays first)
#
# Decisions (maintainer, 2026-11-13, one at a time): Voidix next to Arch on the 1 TB SSD, 200 GB, its own 512 MB boot
# partition, a copy of the stick's system, password "voidix" for now, Windows stays the default.
set -eu
DISK=${DISK:-/dev/nvme1n1}
ARCH_PARTNO=2
ESP_MIB=${ESP_MIB:-512}
LUKS_MIB=${LUKS_MIB:-204800}                      # 200 GiB
: "${LUKS_UUID:?set LUKS_UUID for the target}"
: "${ESP_ID:?set ESP_ID for the target}"
: "${STICK_UUID:?set STICK_UUID for the target}"
: "${BOOT_SHA256:?set BOOT_SHA256 for the target}"
ARCH_ROOT=${ARCH_ROOT:-/}                         # where Arch's btrfs is mounted (tests use another folder)
MNT=${MNT:-/mnt/voidix-install}
HERE=$(cd "$(dirname "$0")" && pwd)
KITDIR=${KITDIR:-$HERE/kit}                       # the new kit scripts (go.sh, build-set.sh, boot-part.sh)

die() { echo "STOPPED: $*" >&2; exit 1; }
say() { echo "== $*"; }
part() { echo "${DISK}p$1"; }
mib() { echo $(( $1 / 1048576 )); }
ask_yes() {
	printf '%s\nType yes to go on: ' "$1"
	read -r a
	[ "$a" = yes ] || die "you did not type yes; nothing more was done"
}
[ "$(id -u)" = 0 ] || die "run it with sudo"
for t in sfdisk partx btrfs blkid blockdev findmnt cryptsetup mkfs.fat mkfs.ext4 rsync efibootmgr sha256sum; do
	command -v $t >/dev/null || die "the program $t is missing (pacman -S it first)"
done

# ---- the facts every step relies on ----
facts() {
	[ -b "$DISK" ] || die "$DISK is not a disk"
	SS=$(blockdev --getss "$DISK")
	[ "$SS" = 512 ] || [ "$SS" = 4096 ] || die "odd sector size $SS"
	DISK_BYTES=$(blockdev --getsize64 "$DISK")
	DUMP=$(sfdisk -d "$DISK")
	echo "$DUMP" | grep -q '^label: gpt' || die "$DISK does not have a GPT partition table"
	NPARTS=$(echo "$DUMP" | grep -c '^/dev/')
	P2=$(part $ARCH_PARTNO)
	P2_START=$(echo "$DUMP" | sed -n "s|^$P2 : start= *\([0-9]*\), size= *\([0-9]*\).*|\1|p")
	P2_SIZE=$(echo "$DUMP" | sed -n "s|^$P2 : start= *\([0-9]*\), size= *\([0-9]*\).*|\2|p")
	[ -n "$P2_START" ] && [ -n "$P2_SIZE" ] || die "cannot read partition $ARCH_PARTNO of $DISK"
	[ $(( P2_START * SS % 1048576 )) = 0 ] || die "partition $ARCH_PARTNO does not start on a MiB boundary"
	P2_START_MIB=$(( P2_START * SS / 1048576 ))
	DISK_MIB=$(mib "$DISK_BYTES")
	# New layout, from the end of the disk: 1 MiB left for the backup partition table, Voidix's encrypted partition,
	# Voidix's boot partition, then Arch's partition ends.
	P4_START_MIB=$(( DISK_MIB - 1 - LUKS_MIB ))
	P3_START_MIB=$(( P4_START_MIB - ESP_MIB ))
	P2_NEW_MIB=$(( P3_START_MIB - P2_START_MIB ))
	FS_TARGET_MIB=$(( P2_NEW_MIB - 1024 ))            # btrfs first goes 1 GiB below the new partition size
}

arch_fs() {
	SRC=$(findmnt -n -o SOURCE --target "$ARCH_ROOT" | sed 's/\[.*//')
	FST=$(findmnt -n -o FSTYPE --target "$ARCH_ROOT")
	[ "$FST" = btrfs ] || die "Arch's root is $FST, not btrfs"
	[ "$SRC" = "$P2" ] || die "Arch's root is on $SRC, expected $P2"
	NDEV=$(btrfs filesystem show "$ARCH_ROOT" | grep -c 'devid')
	[ "$NDEV" = 1 ] || die "Arch's btrfs has $NDEV devices; this script only handles one"
	DEVID=$(btrfs filesystem show "$ARCH_ROOT" | sed -n 's/.*devid *\([0-9]*\) .*/\1/p')
	# The file system's own size on its device ("btrfs device usage" shows the partition's size instead).
	FS_DEV_BYTES=$(btrfs filesystem show --raw "$ARCH_ROOT" | sed -n 's/.*devid *[0-9]* size \([0-9]*\) .*/\1/p' | head -1)
	[ -n "$FS_DEV_BYTES" ] || die "cannot read the size of Arch's btrfs"
	USED_BYTES=$(btrfs device usage -b "$ARCH_ROOT" | sed -n 's/^ *Data,[^:]*: *\([0-9]*\).*/\1/p; s/^ *Metadata,[^:]*: *\([0-9]*\).*/\1/p; s/^ *System,[^:]*: *\([0-9]*\).*/\1/p' | awk '{n += $1} END {print n + 0}')
}

cmd_check() {
	facts
	echo "$DUMP"
	say "disk $DISK: $(( DISK_MIB / 1024 )) GiB, sector size $SS, $NPARTS partitions"
	if [ "$NPARTS" = 4 ] && echo "$DUMP" | grep -q "^$(part 4) : .*uuid=" && blkid -s UUID -o value "$(part 4)" 2>/dev/null | grep -qx "$LUKS_UUID"; then
		say "already partitioned for Voidix (partition 4 is its encrypted disk): the next step is copy (or bootentry)"
		return 0
	fi
	if [ "$NPARTS" = 4 ] && [ "$(echo "$DUMP" | sed -n "s|^$P2 : start= *[0-9]*, size= *\([0-9]*\).*|\1|p")" = $(( P2_NEW_MIB * 1048576 / SS )) ]; then
		say "the partitions for Voidix are there: run partition again to finish it (safe), then copy"
		return 0
	fi
	[ "$NPARTS" = 2 ] || die "expected 2 partitions (boot and Arch), found $NPARTS"
	[ $(( P2_START_MIB + P2_SIZE * SS / 1048576 )) -ge $(( DISK_MIB - 2 )) ] || die "Arch's partition is not the last thing on the disk"
	arch_fs
	say "Arch: $P2, btrfs, $(mib "$FS_DEV_BYTES") MiB, of which $(mib "$USED_BYTES") MiB allocated"
	[ $(( USED_BYTES / 1048576 + 20480 )) -lt "$FS_TARGET_MIB" ] || die "Arch's btrfs has too little free room to give $((LUKS_MIB + ESP_MIB)) MiB away"
	say "plan: Arch's partition $(( P2_SIZE * SS / 1048576 )) -> $P2_NEW_MIB MiB (btrfs first to $FS_TARGET_MIB MiB, then back up to the full partition)"
	say "plan: new $(part 3) at $P3_START_MIB MiB, $ESP_MIB MiB, FAT32 volume id $ESP_ID (Voidix boot partition)"
	say "plan: new $(part 4) at $P4_START_MIB MiB, $LUKS_MIB MiB, LUKS2 $LUKS_UUID (Voidix)"
	say "check OK, nothing was changed"
}

cmd_partition() {
	facts
	if [ "$NPARTS" = 4 ] && [ "$(echo "$DUMP" | sed -n "s|^$P2 : start= *[0-9]*, size= *\([0-9]*\).*|\1|p")" = $(( P2_NEW_MIB * 1048576 / SS )) ] &&
	   ! cryptsetup isLuks "$(part 4)" 2>/dev/null; then
		say "the partition table is already changed (an earlier run); finishing"
		finish_partition
		return 0
	fi
	[ "$NPARTS" = 2 ] || die "expected 2 partitions, found $NPARTS (already partitioned? run check)"
	arch_fs
	[ $(( USED_BYTES / 1048576 + 20480 )) -lt "$FS_TARGET_MIB" ] || die "too little free room in Arch's btrfs"
	echo "$DUMP" > "/root/voidix-install-table-before.txt"
	say "the partition table as it was is saved in /root/voidix-install-table-before.txt"
	ask_yes "This shrinks Arch's partition $P2 to $P2_NEW_MIB MiB and adds two partitions for Voidix."

	say "1/5 shrinking Arch's btrfs to $FS_TARGET_MIB MiB (it stays mounted; this can take a few minutes)"
	btrfs filesystem resize "$DEVID:${FS_TARGET_MIB}m" "$ARCH_ROOT"
	arch_fs
	[ "$FS_DEV_BYTES" -le $(( FS_TARGET_MIB * 1048576 )) ] || die "btrfs did not shrink (device size $FS_DEV_BYTES); the partitions were NOT changed"

	say "2/5 shrinking partition $ARCH_PARTNO to $P2_NEW_MIB MiB"
	P2_NEW_SECTORS=$(( P2_NEW_MIB * 1048576 / SS ))
	echo "$P2_START, $P2_NEW_SECTORS" | sfdisk --no-reread --no-tell-kernel --force -q -N $ARCH_PARTNO "$DISK"

	say "3/5 adding Voidix's boot partition and encrypted partition"
	printf '%s, %s, U, -\n%s, %s, L, -\n' \
		$(( P3_START_MIB * 1048576 / SS )) $(( ESP_MIB * 1048576 / SS )) \
		$(( P4_START_MIB * 1048576 / SS )) $(( LUKS_MIB * 1048576 / SS )) |
		sfdisk --no-reread --no-tell-kernel --force -q --append "$DISK"
	sfdisk --no-reread --no-tell-kernel --part-label "$DISK" 3 "Voidix boot" >/dev/null
	sfdisk --no-reread --no-tell-kernel --part-label "$DISK" 4 "Voidix" >/dev/null

	say "4/5 telling the running kernel (Arch's partition stays in use)"
	partx -u -n $ARCH_PARTNO "$DISK"
	partx -a -n 3:4 "$DISK" 2>/dev/null || partx -u -n 3:4 "$DISK"
	finish_partition
}

# The kernel knows the new table (right away, or after a restart of Arch): btrfs back up to the whole partition, the
# boot partition formatted. Safe to repeat.
finish_partition() {
	command -v udevadm >/dev/null && udevadm settle 2>/dev/null || true
	i=0; while ! { [ -b "$(part 3)" ] && [ -b "$(part 4)" ]; } && [ $i -lt 50 ]; do sleep 0.2; i=$((i + 1)); done
	[ -b "$(part 3)" ] && [ -b "$(part 4)" ] || die "the new partitions did not appear yet: restart Arch, then run: sh ssd-install.sh partition"
	[ "$(blockdev --getsize64 "$P2")" = $(( P2_NEW_MIB * 1048576 )) ] || die "the kernel still sees the old size of $P2: restart Arch, then run: sh ssd-install.sh partition"
	arch_fs
	say "5/5 growing Arch's btrfs back to fill its (smaller) partition"
	btrfs filesystem resize "$DEVID:max" "$ARCH_ROOT"
	arch_fs
	say "Arch's btrfs: $(mib "$FS_DEV_BYTES") MiB on a $P2_NEW_MIB MiB partition"
	[ "$FS_DEV_BYTES" = $(( P2_NEW_MIB * 1048576 )) ] || die "Arch's btrfs is not the size of its partition"
	if [ "$(blkid -s UUID -o value "$(part 3)" 2>/dev/null)" != "$(echo "$ESP_ID" | sed 's/\(....\)\(....\)/\1-\2/')" ]; then
		mkfs.fat -F 32 -i "$ESP_ID" -n VOIDIX-SSD "$(part 3)" >/dev/null
	fi
	sfdisk -d "$DISK"
	say "partition OK: next is copy"
}

cmd_copy() {
	EFI=${1:-$HERE/BOOTX64.EFI}
	[ -f "$EFI" ] || die "no boot file $EFI (it comes in the same folder as this script)"
	if [ -n "$BOOT_SHA256" ]; then
		echo "$BOOT_SHA256  $EFI" | sha256sum -c --quiet || die "the boot file $EFI is not the right one (checksum)"
	fi
	facts
	[ "$NPARTS" = 4 ] || die "expected 4 partitions; run partition first"
	P3=$(part 3) P4=$(part 4)
	[ "$(blkid -s UUID -o value "$P3")" = "$(echo "$ESP_ID" | sed 's/\(....\)\(....\)/\1-\2/')" ] || die "$P3 is not Voidix's boot partition"
	STICK=$(blkid -t "UUID=$STICK_UUID" -o device | head -1)
	[ -n "$STICK" ] || die "the Voidix stick is not plugged in (no disk with LUKS UUID $STICK_UUID)"
	STICK_ESP=$(echo "$STICK" | sed 's/2$/1/')
	[ "$(blkid -s LABEL -o value "$STICK_ESP")" = VOIDIX ] || die "cannot find the stick's boot partition ($STICK_ESP)"
	findmnt -n "$STICK_ESP" >/dev/null && die "the stick's boot partition is mounted; unmount it first"
	mkdir -p "$MNT/stick" "$MNT/ssd" "$MNT/stick-boot" "$MNT/ssd-boot"

	if ! cryptsetup isLuks "$P4" 2>/dev/null; then
		ask_yes "This makes $P4 an encrypted disk (everything on $P4 is erased; it is new and empty)."
		say "1/6 encrypted disk on $P4: type the password twice"
		cryptsetup luksFormat --batch-mode --verify-passphrase --type luks2 --cipher aes-xts-plain64 --key-size 512 \
			--sector-size 4096 --pbkdf argon2id --pbkdf-memory 1048576 --pbkdf-parallel 4 --pbkdf-force-iterations 4 \
			--label voidix --uuid "$LUKS_UUID" "$P4"
	else
		[ "$(cryptsetup luksUUID "$P4")" = "$LUKS_UUID" ] || die "$P4 is encrypted but not with Voidix's id"
		say "1/6 $P4 is already Voidix's encrypted disk"
	fi
	say "2/6 opening it (type the password)"
	[ -e /dev/mapper/voidix-ssd ] || cryptsetup open --allow-discards "$P4" voidix-ssd
	if ! blkid /dev/mapper/voidix-ssd >/dev/null 2>&1; then
		mkfs.ext4 -q -L voidix -b 4096 /dev/mapper/voidix-ssd
	fi
	say "3/6 opening the stick (type the password)"
	# Not --readonly: if the stick was not shut down cleanly, ext4 must replay its journal, which needs a writable
	# device even for a read-only mount (maintainer first run, 2026-11-14: "cannot mount ... read-only"). The file
	# system itself is mounted read only; only the journal replay writes, as Voidix would at its next start.
	if [ -e /dev/mapper/voidix-stick ] && [ "$(cat /sys/block/$(basename "$(readlink -f /dev/mapper/voidix-stick)")/ro)" = 1 ]; then
		cryptsetup close voidix-stick
	fi
	[ -e /dev/mapper/voidix-stick ] || cryptsetup open "$STICK" voidix-stick
	mount -o ro /dev/mapper/voidix-stick "$MNT/stick"
	mount /dev/mapper/voidix-ssd "$MNT/ssd"
	[ -d "$MNT/stick/var/lib/vx/generations" ] || die "the stick does not look like Voidix"

	say "4/6 copying the system ($(du -sh "$MNT/stick" 2>/dev/null | cut -f1); the stick is slow, this takes a while)"
	rsync -aHAXS --numeric-ids --info=progress2 "$MNT/stick/" "$MNT/ssd/"
	say "    checking the copy (a second pass that must find nothing to do)"
	left=$(rsync -aHAXSn --numeric-ids --itemize-changes "$MNT/stick/" "$MNT/ssd/" | wc -l)
	[ "$left" = 0 ] || die "the copy differs from the stick in $left places"
	# The kit scripts of the copy find their boot partition from the boot file (voidix.esp=), not /dev/sda1.
	install -m 644 "$KITDIR/go.sh" "$KITDIR/build-set.sh" "$KITDIR/boot-part.sh" "$MNT/ssd/root/kit/"

	say "5/6 the boot partition: the stick's files (build tools, kits) and the new boot file"
	mount -o ro "$STICK_ESP" "$MNT/stick-boot"
	mount "$P3" "$MNT/ssd-boot"
	rsync -rt --modify-window=2 --exclude '/EFI/BOOT/*.efi' --exclude '/EFI/BOOT/*.EFI' "$MNT/stick-boot/" "$MNT/ssd-boot/"
	mkdir -p "$MNT/ssd-boot/EFI/BOOT"
	cp "$EFI" "$MNT/ssd-boot/EFI/BOOT/BOOTX64.EFI"
	sync
	[ "$(sha256sum < "$EFI")" = "$(sha256sum < "$MNT/ssd-boot/EFI/BOOT/BOOTX64.EFI")" ] || die "the boot file on the new boot partition does not match"

	say "6/6 closing everything"
	umount "$MNT/stick-boot" "$MNT/ssd-boot" "$MNT/stick" "$MNT/ssd"
	cryptsetup close voidix-stick
	cryptsetup close voidix-ssd
	say "copy OK: next is bootentry"
}

cmd_bootentry() {
	facts
	[ "$NPARTS" = 4 ] || die "expected 4 partitions; run partition and copy first"
	[ -d "${EFI_SYSFS:-/sys/firmware/efi}" ] || die "Arch was not started in UEFI mode"
	efibootmgr | grep -q ' Voidix' && { efibootmgr; say "there is already a Voidix entry; nothing done"; return 0; }
	ORDER=$(efibootmgr | sed -n 's/^BootOrder: //p')
	[ -n "$ORDER" ] || die "cannot read the boot order"
	say "boot order now: $ORDER"
	efibootmgr --create --disk "$DISK" --part 3 --label Voidix --loader '\EFI\BOOT\BOOTX64.EFI' >/dev/null
	NEW=$(efibootmgr | sed -n 's/^Boot\([0-9A-Fa-f]\{4\}\)\*\{0,1\} Voidix.*/\1/p' | head -1)
	[ -n "$NEW" ] || die "the Voidix entry was not created"
	efibootmgr -o "$ORDER,$NEW" >/dev/null
	efibootmgr
	say "bootentry OK: Voidix is Boot$NEW, last in the order; Windows starts as before. Voidix: the boot menu key at start (F10 on Samsung laptops)"
}

case "${1:-}" in
	check) cmd_check ;;
	partition) cmd_partition ;;
	copy) shift; cmd_copy "$@" ;;
	bootentry) cmd_bootentry ;;
	*) sed -n '2,16p' "$0"; exit 1 ;;
esac
