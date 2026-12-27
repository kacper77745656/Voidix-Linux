#!/usr/bin/bash
# Runs inside the emulator (vinstall-vm.sh), as root, with a made-up stick and empty virtual disks.
export PATH=/usr/bin LC_ALL=C
OUT=/run/out; mkdir -p $OUT; exec > $OUT/result 2>&1
V="sh /run/live/stick/kit/repo/install/vinstall"
PW='pass "word" with $signs = and \ slash'
export VLUKS=/usr/lib/voidix/vluks WIFI_FROM=/run/wifi RECORD_EVERY=1
# A made-up processor: 60 degrees, one sensor that reads too high as on some Ryzens, and turbo that can be switched off.
export HWMON=/run/hwmon CPUS=/run/cpu
mkdir -p $HWMON/hwmon0 $HWMON/hwmon1 $CPUS/cpufreq; echo nvme > $HWMON/hwmon0/name; echo 99000 > $HWMON/hwmon0/temp1_input
echo k10temp > $HWMON/hwmon1/name; echo 87000 > $HWMON/hwmon1/temp1_input; echo Tctl > $HWMON/hwmon1/temp1_label
echo 60000 > $HWMON/hwmon1/temp2_input; echo Tdie > $HWMON/hwmon1/temp2_label; echo 1 > $CPUS/cpufreq/boost
LOGS=/run/live/boot/voidix-logs
bad=0
ok() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; bad=1; fi; }
same() { if [ "$1" = "$2" ]; then ok 0 "$3"; else ok 1 "$3 (got '$1', want '$2')"; fi; }
wish() { printf 'disk=%s\nsize=%s\nmodel=%s\npassword=%s\ntimezone=%s\nwifi=%s\nkeyboard=%s\n' "$1" "$2" "$3" "$4" "$5" "$6" "${7:-us}"; }
refused() { got=$(wish "$1" "$2" "$3" "$4" "$5" no | $V install); rc=$?; same "$rc $got" "1 failed $6" "refused: $7"; }
clean() { ! grep -q vinstall /proc/self/mountinfo && [ -z "$(ls /sys/block | grep '^dm-')" ]; ok $? "$1: nothing stays mounted or open"; }
mkdir -p /run/wifi && printf 'secret-of-the-wifi\n' > /run/wifi/net && chown -R 105:105 /run/wifi && chmod 700 /run/wifi && chmod 600 /run/wifi/net

$V disks > $OUT/disks; cat $OUT/disks
D=$(grep "NVMe" $OUT/disks | awk -F'\t' '$2 > 20000000000 {print $1; exit}')
S=$(grep "^$D	" $OUT/disks | cut -f2) M=$(grep "^$D	" $OUT/disks | cut -f3)
same "$(grep "^$D	" $OUT/disks | cut -f5,6)" "Empty	ok" "an empty disk"
same "$(grep USB $OUT/disks | cut -f6)" stick "the stick is known"
same "$(grep -c small $OUT/disks)" 2 "the small disks are known"
# Two made-up disks on SATA: only the way it turns tells an SSD from a hard disk.
mkdir -p /run/sata/dev/pci0000:00/ata1/block /run/sata/block
for x in sdx:0:SSD-1 sdy:1:HDD-1; do
	n=${x%%:*} r=${x#*:}; b=/run/sata/dev/pci0000:00/ata1/block/$n; mkdir -p $b/queue $b/device; ln -s ../dev/pci0000:00/ata1/block/$n /run/sata/block/$n
	echo 1000000000 > $b/size; echo ${r%%:*} > $b/queue/rotational; echo 0 > $b/ro; echo ${x##*:} > $b/device/model; echo ATA > $b/device/vendor
done
same "$(SYS=/run/sata $V disks | cut -f3,4 | tr '\t\n' '  ')" "SSD-1 SSD HDD-1 HDD " "an SSD and a hard disk on SATA"
mkdir -p /run/sata/bus/pci/drivers/ahci/0000:00:17.0; echo 1 > /run/sata/bus/pci/drivers/ahci/0000:00:17.0/remapped_nvme
same "$(SYS=/run/sata $V disks | tail -1)" "-	0	An SSD that this PC hides	NVMe		hidden" "an SSD that the firmware's RAID mode hides"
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
got=$(wish "$D" "$S" "$M" "$PW" Europe/London no "us quiet" | $V install); same "$got" "failed The keyboard layout is not known." "refused: a layout with more in it"
same "$(blkid -p "$D")" "" "after all these the disk is still empty"

# A disk as a PC with Windows has it, with an old encrypted partition too.
printf 'label: gpt\nsize=260MiB,type=U\nsize=16MiB,type=E3C9E316-0B5C-4DB8-817D-F92DF00215AE\nsize=2GiB,type=EBD0A0A2-B9E5-4433-87C0-68B6B72699C7\nsize=1GiB\n' | sfdisk -q "$D"
sleep 1; mkfs.fat -F 32 "${D}p1" >/dev/null; mkfs.ext4 -q "${D}p4"
same "$($V disks | grep "^$D	" | cut -f5)" "Windows and Linux, 4 partitions" "what is on it, in words"
oldguid=$(blkid -p -s PART_ENTRY_UUID -o value "${D}p1")
python3 -I /run/live/stick/kit/repo/install/bootentry.py --part 1 --guid "$oldguid" --start 2048 --size 532480; ok $? "an older Voidix entry in the boot menu"
# A graphics card whose driver runs, but whose firmware the kernel log does not name: nothing may be erased.
mkdir -p /run/sys/bus/pci/devices/0000:03:00.0 /run/sys/bus/pci/drivers/amdgpu; for f in block class devices dev fs firmware kernel; do ln -sfn /sys/$f /run/sys/$f; done
echo 0x030000 > /run/sys/bus/pci/devices/0000:03:00.0/class; ln -sfn ../../drivers/amdgpu /run/sys/bus/pci/devices/0000:03:00.0/driver
H="python3 /run/live/stick/kit/repo/install/hardware.py"
echo "[    4.2] amdgpu 0000:03:00.0: Loading firmware from /lib/firmware/amdgpu/navi10_sos.bin" > /run/kmsg-good; echo "[    4.2] other" > /run/kmsg-bad
same "$(SYS=/run/sys KMSG=/run/kmsg-good $H check; echo $?)" 0 "a graphics card with its firmware is fine"
got=$(wish "$D" "$S" "$M" "$PW" Europe/London no | SYS=/run/sys KMSG=/run/kmsg-bad $V install)
same "$got" "failed The firmware that the graphics card (amdgpu) needs was not found. Nothing was written to the disk." "refused: a graphics card without its firmware"
same "$(blkid -p -s PART_ENTRY_UUID -o value "${D}p1")" "$oldguid" "and the disk is as it was"
mkdir -p /run/m && mount "${D}p4" /run/m
refused "$D" "$S" "$M" "$PW" Europe/London "This disk is in use. Close it in Files first, then try again." "a disk that is open"
umount /run/m
clean "after refusals"
same "$(ls /run/live/boot | grep -c voidix-logs)" 0 "a refusal leaves nothing on the stick"

# What the last installation left when the PC went off in it: the app gets the last line, also when that was cut off.
same "$($V last)" "" "no crash log: nothing to say"
mkdir -p $LOGS/crash-log; printf 'time\tpercent\n10:00:00\t56\tBuilding\t90\t93\t-\t900\t4\n10:00:03\t57\tBuilding\t95\t95\t-\t900\t4\n10:0' > $LOGS/crash-log/heat.txt
mkdir -p /run/pstore; echo "Kernel panic" > /run/pstore/dmesg-efi-1
same "$(PSTORE=/run/pstore $V last)" "57	Building	95	95" "a crash log: what it says"
same "$(cat $LOGS/crash-log/dmesg-efi-1)" "Kernel panic" "the kernel's last words are saved with it"

t0=$(date +%s)
# While it builds: turbo is off, the crash log is written, and it waits when the processor is too hot.
(
	for _ in $(seq 1200); do grep -q 'progress 4' $OUT/lines 2>/dev/null && break; sleep 0.5; done
	cat $CPUS/cpufreq/boost > $OUT/turbo; cp -r $LOGS $OUT/logs-then
	echo 91000 > $HWMON/hwmon1/temp2_input
	for _ in $(seq 60); do grep -q 'heat 91 paused' $OUT/lines && break; sleep 0.5; done
	# (The new system is mounted for vinstall alone, so the build's log is seen through one of its processes.)
	log=$(ls /proc/[0-9]*/root/run/vinstall/target/var/tmp/vinstall/out/kernel-build.log 2>/dev/null | head -1)
	sleep 2; a=$(wc -l < "$log"); sleep 4; b=$(wc -l < "$log"); echo "$a $b" > $OUT/waits
	echo 80000 > $HWMON/hwmon1/temp2_input; sleep 3; grep heat $OUT/lines | tail -1 | cut -d' ' -f2- > $OUT/still
	echo 70000 > $HWMON/hwmon1/temp2_input
) & hot=$!
wish "$D" "$S" "$M" "$PW" America/New_York keep | $V install | while IFS= read -r l; do echo "$(($(date +%s) - t0))s $l"; done > $OUT/lines; same "${PIPESTATUS[1]}" 0 "the installation"
cp /run/vinstall/install.log $OUT/; grep -v progress $OUT/lines
same "$(tail -1 $OUT/lines | cut -d' ' -f2-)" "done" "ends with done"
grep -o 'progress [0-9]*' $OUT/lines | cut -d' ' -f2 > $OUT/p; same "$(sort -n -u $OUT/p | tr '\n' ' ')" "$(tr '\n' ' ' < $OUT/p)" "progress only grows"
same "$(tail -1 $OUT/p)" 100 "and reaches 100"
wait $hot
clean "after the installation"
same "$($V disks | grep "^$D	" | cut -f5)" "Voidix, 2 partitions" "the disk list says Voidix"
same "$(cat $OUT/turbo) $(cat $CPUS/cpufreq/boost)" "0 1" "turbo is off while it builds, and on again after"
[ "$(cut -d' ' -f1 $OUT/waits)" -gt 1 ] && same "$(cut -d' ' -f1 $OUT/waits)" "$(cut -d' ' -f2 $OUT/waits)" "too hot: nothing is built" || ok 1 "too hot: was something built before? ($(cat $OUT/waits))"
same "$(cat $OUT/still)" "heat 80 paused" "at 80 degrees it still waits"
same "$(grep heat $OUT/lines | tail -1 | cut -d' ' -f2-)" "heat 70" "at 70 it goes on"
same "$(grep heat $OUT/lines | head -1 | cut -d' ' -f2-)" "heat 60" "the right sensor is read"
cat $OUT/logs-then/crash-log/pc.txt; tail -4 $OUT/logs-then/crash-log/heat.txt
same "$(tail -1 $OUT/logs-then/crash-log/heat.txt | cut -f3,4,5)" "Building the kernel for this PC	60	60" "the crash log has the step and the heat"
[ -s $OUT/logs-then/crash-log/kernel.txt ]; ok $? "and the kernel's messages"
[ -s $OUT/logs-then/crash-log-1/heat.txt ]; ok $? "the older crash log is kept beside it"
same "$(ls $LOGS 2>&1 | grep -c -v 'No such file')" 0 "installed: no logs stay on the stick"
same "$(ps ax -o args | grep -c '[d]mesg --follow')" 0 "nothing goes on running"
sfdisk -d "$D"; sfdisk --verify "$D"; ok $? "the partition table is right"
P1=${D}p1 P2=${D}p2
same "$(blkid -p -s TYPE -o value $P1)/$(blkid -p -s LABEL -o value $P1)" vfat/VOIDIX "boot partition"
fsck.fat -n $P1 > $OUT/fsck.fat; ok $? "boot partition has no errors"
same "$(printf wrong123 | $VLUKS open $P2 x 2>&1)" "The password is wrong." "a wrong password does not open it"
DM=$(printf '%s\n' "$PW" | $VLUKS open $P2 check); ok $? "the password opens it"
fsck.ext4 -fn "$DM" > $OUT/fsck.ext4 2>&1; ok $? "system partition has no errors"
tune2fs -l "$DM" > $OUT/tune2fs; same "$(awk -F': *' '{ v[$1] = $2 } END { print v["Block count"] * v["Block size"] / v["Inode count"] }' $OUT/tune2fs | cut -d. -f1 | cut -c1-2)" 32 "a large disk: one place for a file on every 32 KB"
mkdir -p /run/t /run/b; mount -o ro "$DM" /run/t; mount -o ro $P1 /run/b
diff -r --no-dereference /run/live/stick/system /run/t | grep -v -E 'lost\+found|: (firmware|pc|wifi|kernel)$|Only in .*/(lib/firmware|etc/voidix): |Only in /run/t/etc' > $OUT/diff; same "$(cat $OUT/diff)" "" "the copy is the same as the stick's system"
(cd /run/live/stick/system && find . -path ./etc -prune -o -path ./var/lib/voidix -prune -o -path '*/lib/firmware*' -prune -o -path ./var/tmp -prune -o -printf '%P %m %U %G %y %l\n' | sort) > /run/want
(cd /run/t && find . -path ./etc -prune -o -path ./var/lib/voidix -prune -o -path '*/lib/firmware*' -prune -o -path ./var/tmp -prune -o -path ./lost+found -prune -o -printf '%P %m %U %G %y %l\n' | sort) > /run/have
same "$(diff /run/want /run/have)" "" "same owners, modes and links"
same "$(readlink /run/t/etc/localtime)" /usr/share/zoneinfo/America/New_York "time zone"
[ -e /run/t/etc/voidix/desktop ]; ok $? "starts the desktop"
same "$(stat -c '%u %g %a' /run/t/var/lib/voidix/wifi /run/t/var/lib/voidix/wifi/net | tr '\n' ' ')$(cat /run/t/var/lib/voidix/wifi/net)" "105 105 700 105 105 600 secret-of-the-wifi" "Wi-Fi is kept, with owner and modes"
same "$(cd /run/t/var/lib/vx/generations/1/lib/firmware && find . -type f | sort | tr '\n' ' ')" "./gpu/a.bin ./wifi.ucode " "only this PC's firmware"
same "$(ls /run/t/var/lib/voidix/pc | tr '\n' ' ')" "cmdline firmware.list hardware.txt kernel.config " "what the kernel was built from is kept"
same "$(cat /run/t/var/lib/voidix/kernel)" 7.3.5-202612270000 "the name of its kernel is kept for the updates"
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
mount -o ro "$(printf '%s\n' "$PW" | $VLUKS open $P2 check)" /run/t
same "$(cat /run/t/etc/voidix/keyboard)" us "the keyboard layout"
same "$(cat /run/t/var/lib/voidix/pc/cmdline)" "quiet
voidix.keys=us" "the password screen gets it too"
same "$(find /run/t -name 'crash-log*' -o -name heat.txt | wc -l)" 0 "no crash log in the new system"
umount /run/t; $VLUKS close check

# A kernel that does not build, and an installation that is stopped half-way.
touch /run/lose-firmware
wish "$D" "$S" "$M" "$PW" Europe/London keep gb | $V install > $OUT/lines0
same "$(tail -1 $OUT/lines0)" "failed The kernel for this PC lacks firmware that its devices need. The logs are on the stick, in the folder voidix-logs." "a kernel without the firmware is not accepted"
rm -rf /run/lose-firmware $LOGS
touch /run/fail-build; n=0
wish "$D" "$S" "$M" "$PW" Europe/London keep gb | $V install > $OUT/lines2; same "${PIPESTATUS[1]}" 1 "a kernel that does not build: fails"
same "$(tail -1 $OUT/lines2)" "failed The kernel for this PC could not be built. The logs are on the stick, in the folder voidix-logs." "and says so"
same "$(ls -d /run/live/boot/voidix-logs/* | wc -l)" $((n + 1)) "with its own logs"; clean "after that failure"
same "$(ls $LOGS/* | tr '\n' ' ')" "cmdline disks.txt dmesg.txt firmware.list hardware.txt heat install.log kernel-build.log kernel.config " "the logs are on the stick, the heat too"
same "$(cat $LOGS/*/cmdline)" quiet "UK needs no kernel option"
same "$($V last)" "" "a failure is not a PC that went off"
same "$($V disks | grep "^$D	" | cut -f5)" "An installation of Voidix that did not finish" "the disk list says that it did not finish"
rm /run/fail-build; touch /run/slow-build
wish "$D" "$S" "$M" "$PW" Europe/London keep > /run/w; $V install < /run/w > $OUT/lines3 & v=$!
for _ in $(seq 600); do grep -q 'step 6' $OUT/lines3 && break; sleep 0.5; done; sleep 3; kill -TERM $v; wait $v; same $? 1 "stopped while building: fails"
same "$(tail -1 $OUT/lines3)" "failed The installation was stopped. The disk is not ready to use." "and says so"
clean "after stopping"; same "$(cat $CPUS/cpufreq/boost)" 1 "turbo is on again after stopping"; rm -f /run/w; same "$(ps ax -o args | grep -c '[f]ake-compiler')" 0 "the build does not go on"
grep -r -l -F "$PW" /run/vinstall /run/live/boot $OUT > /run/leak; same "$(cat /run/leak)" "" "the password is in no log"
grep -r -l secret-of-the-wifi /run/vinstall /run/live/boot > /run/leak; same "$(cat /run/leak)" "" "nor is the Wi-Fi password"
[ $bad = 0 ] && echo "vinstall in the emulator: all passed" || echo "vinstall in the emulator: FAILED"
