#!/usr/bin/bash
# Runs inside the emulator (vinstall-vm.sh), as root, with a made-up stick and empty virtual disks.
export PATH=/usr/bin LC_ALL=C
OUT=/run/out; mkdir -p $OUT; exec > $OUT/result 2>&1
V="sh /run/live/stick/kit/repo/install/vinstall"
PW='pass "word" with $signs = and \ slash'
export VLUKS=/usr/lib/voidix/vluks WIFI_FROM=/run/wifi
bad=0
ok() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; bad=1; fi; }
same() { if [ "$1" = "$2" ]; then ok 0 "$3"; else ok 1 "$3 (got '$1', want '$2')"; fi; }
wish() { printf 'disk=%s\nsize=%s\nmodel=%s\npassword=%s\ntimezone=%s\nwifi=%s\n' "$1" "$2" "$3" "$4" "$5" "$6"; }
refused() { got=$(wish "$1" "$2" "$3" "$4" "$5" no | $V install); rc=$?; same "$rc $got" "1 failed $6" "refused: $7"; }
clean() { ! grep -q vinstall /proc/self/mountinfo && [ -z "$(ls /sys/block | grep '^dm-')" ]; ok $? "$1: nothing stays mounted or open"; }
mkdir -p /run/wifi && printf 'secret-of-the-wifi\n' > /run/wifi/net && chown -R 105:105 /run/wifi && chmod 700 /run/wifi && chmod 600 /run/wifi/net

$V disks > $OUT/disks; cat $OUT/disks
D=$(grep "NVMe" $OUT/disks | awk -F'\t' '$2 > 20000000000 {print $1; exit}')
S=$(grep "^$D	" $OUT/disks | cut -f2) M=$(grep "^$D	" $OUT/disks | cut -f3)
same "$(grep "^$D	" $OUT/disks | cut -f5,6)" "Empty	ok" "an empty disk"
same "$(grep USB $OUT/disks | cut -f6)" stick "the stick is known"
same "$(grep -c small $OUT/disks)" 2 "the small disks are known"
U=$(grep USB $OUT/disks | cut -f1) us=$(grep USB $OUT/disks | cut -f2) um=$(grep USB $OUT/disks | cut -f3)
L=$(grep -m1 small $OUT/disks | cut -f1) ls=$(grep -m1 small $OUT/disks | cut -f2) lm=$(grep -m1 small $OUT/disks | cut -f3)
CH="The disks have changed since you chose one. Go back and choose the disk again."
refused "$D" 123 "$M" "$PW" Europe/London "$CH" "another size"
refused "$D" "$S" "Other disk" "$PW" Europe/London "$CH" "another model"
refused "$U" "$us" "$um" "$PW" Europe/London "Voidix is running from this disk now, so it cannot be erased." "the stick"
refused "$L" "$ls" "$lm" "$PW" Europe/London "This disk is too small. Voidix needs at least 20 GB." "a small disk"
refused "$D" "$S" "$M" short Europe/London "The password must have at least 8 characters." "a short password"
refused "$D" "$S" "$M" "$PW" ../../etc/passwd "The time zone is not known." "a time zone with a path in it"
refused /dev/nvme9n9 "$S" "$M" "$PW" Europe/London "The chosen disk is not there any more. Choose it again." "a disk that is gone"
refused "" "" "" "$PW" Europe/London "No disk was chosen." "no disk"
same "$(blkid -p "$D")" "" "after all these the disk is still empty"

# A disk as a PC with Windows has it, with an old encrypted partition too.
printf 'label: gpt\nsize=260MiB,type=U\nsize=16MiB,type=E3C9E316-0B5C-4DB8-817D-F92DF00215AE\nsize=2GiB,type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\nsize=1GiB\n' | sfdisk -q "$D"
sleep 1; mkfs.fat -F 32 "${D}p1" >/dev/null; mkfs.ext4 -q "${D}p4"
same "$($V disks | grep "^$D	" | cut -f5)" "Windows and Linux, 4 partitions" "what is on it, in words"
oldguid=$(blkid -p -s PART_ENTRY_UUID -o value "${D}p1")
python3 -I /run/live/stick/kit/repo/install/bootentry.py --part 1 --guid "$oldguid" --start 2048 --size 532480; ok $? "an older Voidix entry in the boot menu"
mkdir -p /run/m && mount "${D}p4" /run/m
refused "$D" "$S" "$M" "$PW" Europe/London "This disk is in use. Close it in Files first, then try again." "a disk that is open"
umount /run/m
clean "after refusals"
same "$(ls /run/live/boot | grep -c voidix-logs)" 0 "a refusal leaves nothing on the stick"

t0=$(date +%s)
wish "$D" "$S" "$M" "$PW" America/New_York keep | $V install | while IFS= read -r l; do echo "$(($(date +%s) - t0))s $l"; done > $OUT/lines; same "${PIPESTATUS[1]}" 0 "the installation"
cp /run/vinstall/install.log $OUT/; grep -v progress $OUT/lines
same "$(tail -1 $OUT/lines | cut -d' ' -f2-)" "done" "ends with done"
grep -o 'progress [0-9]*' $OUT/lines | cut -d' ' -f2 > $OUT/p; same "$(sort -n -u $OUT/p | tr '\n' ' ')" "$(tr '\n' ' ' < $OUT/p)" "progress only grows"
same "$(tail -1 $OUT/p)" 100 "and reaches 100"
clean "after the installation"
sfdisk -d "$D"; sfdisk --verify "$D"; ok $? "the partition table is right"
P1=${D}p1 P2=${D}p2
same "$(blkid -p -s TYPE -o value $P1)/$(blkid -p -s LABEL -o value $P1)" vfat/VOIDIX "boot partition"
fsck.fat -n $P1 > $OUT/fsck.fat; ok $? "boot partition has no errors"
same "$(printf wrong123 | $VLUKS open $P2 x 2>&1)" "The password is wrong." "a wrong password does not open it"
DM=$(printf '%s\n' "$PW" | $VLUKS open $P2 check); ok $? "the password opens it"
fsck.ext4 -fn "$DM" > $OUT/fsck.ext4 2>&1; ok $? "system partition has no errors"
mkdir -p /run/t /run/b; mount -o ro "$DM" /run/t; mount -o ro $P1 /run/b
diff -r --no-dereference /run/live/stick/system /run/t | grep -v -E 'lost\+found|: (firmware|pc|wifi)$|Only in .*/(lib/firmware|etc/voidix): |Only in /run/t/etc' > $OUT/diff; same "$(cat $OUT/diff)" "" "the copy is the same as the stick's system"
(cd /run/live/stick/system && find . -path ./etc -prune -o -path ./var/lib/voidix -prune -o -path '*/lib/firmware*' -prune -o -path ./var/tmp -prune -o -printf '%P %m %U %G %y %l\n' | sort) > /run/want
(cd /run/t && find . -path ./etc -prune -o -path ./var/lib/voidix -prune -o -path '*/lib/firmware*' -prune -o -path ./var/tmp -prune -o -path ./lost+found -prune -o -printf '%P %m %U %G %y %l\n' | sort) > /run/have
same "$(diff /run/want /run/have)" "" "same owners, modes and links"
same "$(readlink /run/t/etc/localtime)" /usr/share/zoneinfo/America/New_York "time zone"
[ -e /run/t/etc/voidix/desktop ]; ok $? "starts the desktop"
same "$(stat -c '%u %g %a' /run/t/var/lib/voidix/wifi /run/t/var/lib/voidix/wifi/net | tr '\n' ' ')$(cat /run/t/var/lib/voidix/wifi/net)" "105 105 700 105 105 600 secret-of-the-wifi" "Wi-Fi is kept, with owner and modes"
same "$(cd /run/t/var/lib/vx/generations/1/lib/firmware && find . -type f | sort | tr '\n' ' ')" "./gpu/a.bin ./wifi.ucode " "only this PC's firmware"
same "$(ls /run/t/var/lib/voidix/pc | tr '\n' ' ')" "cmdline firmware.list hardware.txt kernel.config " "what the kernel was built from is kept"
same "$(ls -A /run/t/var/tmp)" "" "no build files stay"
id=$(blkid -p -s UUID -o value $P1) uu=$(blkid -p -s UUID -o value $P2)
same "$(head -1 /run/b/EFI/BOOT/BOOTX64.EFI)" "boot file for $uu $id" "the boot file names this disk"
umount /run/t /run/b; $VLUKS close check; clean "after the check"
E=/sys/firmware/efi/efivars; g=8be4df61-93ca-11d2-aa0d-00e098032b8c
first=$(od -An -tx2 -j4 -N2 $E/BootOrder-$g | tr -d ' ' | tr a-f A-F); echo "first in the boot order: Boot$first"
python3 -I - "$first" "$(blkid -p -s PART_ENTRY_UUID -o value $P1)" "$oldguid" <<'P'; ok $? "Voidix is first in the PC's boot menu, the older entry is gone"
import sys; sys.path.insert(0, "/run/live/stick/kit/repo/install"); import bootentry as b
v = b.Vars(b.EFIVARS); e = {n: b.parse(d) for n, d in v.entries().items()}; print(e)
sys.exit(0 if e[int(sys.argv[1], 16)] == ("Voidix", sys.argv[2]) and sum(x[0] == "Voidix" for x in e.values()) == 1 and len(e) > 1 else 1)
P
same "$(ls /run/live/boot/voidix-logs/*/ | tail -8 | tr '\n' ' ')" "cmdline disks.txt dmesg.txt firmware.list hardware.txt install.log kernel-build.log kernel.config " "the logs are on the stick"

# A kernel that does not build, and an installation that is stopped half-way.
touch /run/fail-build; n=$(ls -d /run/live/boot/voidix-logs/* | wc -l)
wish "$D" "$S" "$M" "$PW" Europe/London keep | $V install > $OUT/lines2; same "${PIPESTATUS[1]}" 1 "a kernel that does not build: fails"
same "$(tail -1 $OUT/lines2)" "failed The kernel for this PC could not be built. The logs are on the stick, in the folder voidix-logs." "and says so"
same "$(ls -d /run/live/boot/voidix-logs/* | wc -l)" $((n + 1)) "with its own logs"; clean "after that failure"
rm /run/fail-build; touch /run/slow-build
wish "$D" "$S" "$M" "$PW" Europe/London keep > /run/w; $V install < /run/w > $OUT/lines3 & v=$!
for _ in $(seq 600); do grep -q 'step 6' $OUT/lines3 && break; sleep 0.5; done; sleep 3; kill -TERM $v; wait $v; same $? 1 "stopped while building: fails"
same "$(tail -1 $OUT/lines3)" "failed The installation was stopped. The disk is not ready to use." "and says so"
clean "after stopping"; rm -f /run/w; same "$(ps ax -o args | grep -c '[f]ake-compiler')" 0 "the build does not go on"
grep -r -l -F "$PW" /run/vinstall /run/live/boot $OUT > /run/leak; same "$(cat /run/leak)" "" "the password is in no log"
grep -r -l secret-of-the-wifi /run/vinstall /run/live/boot > /run/leak; same "$(cat /run/leak)" "" "nor is the Wi-Fi password"
[ $bad = 0 ] && echo "vinstall in the emulator: all passed" || echo "vinstall in the emulator: FAILED"
