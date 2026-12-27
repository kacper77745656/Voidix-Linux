#!/bin/bash
# Stands in for /usr/lib/voidix/install/vinstall in installer.sh: touches no disk. FAKE is a folder: every call goes to FAKE/calls
# (its command line), what `install` was told to FAKE/input. FAKE/mode says how it behaves: ok, fail, crash (ends without a word),
# noscan (the scans fail), hot (the PC went off last time, and now gets too hot), slow (waits for FAKE/go before it ends), odd (broken output),
# dark (no driver for the graphics card), none (no disk), raid (only a disk that the firmware hides). FAKE/slow: how much longer everything takes than on an idle computer (SLOW in installer.sh).
if [ "$1" = last ]; then             # what a record on the stick says; not one of the calls that are counted
	case $(cat "$FAKE/mode" 2>/dev/null) in
	hot) printf '57\tBuilding the kernel for this PC\t96\t97\n' ;;
	odd) printf 'x\n\t\t\n' ;;
	esac
	exit 0
fi
echo "$*" >> "$FAKE/calls"
mode=$(cat "$FAKE/mode" 2>/dev/null)
t() { local IFS=$'\t'; printf '%s\n' "$*"; }
case $1 in
rescan) echo again > "$FAKE/rescanned" ;;
hardware)
	[ "$mode" = noscan ] && exit 3
	t cpu "AMD Ryzen 5 5600X 6-Core Processor" amd-pstate ok
	t memory "32 GB" "" ok
	if [ "$mode" = dark ]; then t graphics "NVIDIA GeForce RTX 3060" "" nodriver; else t graphics "NVIDIA GeForce RTX 3060" nouveau ok; fi
	t network "Intel Wi-Fi 6 AX200" iwlwifi ok
	t network "Realtek RTL8125 2.5GbE Controller" r8169 ok
	t storage "Samsung SSD 980 PRO 1TB" nvme ok
	t storage "WDC WD20EZBX-00AYRA0" ahci ok
	t sound "AMD Starship/Matisse HD Audio Controller" snd_hda_intel ok
	t input "Logitech G502 HERO Gaming Mouse" usbhid ok
	t input "Keychron K8 Pro" usbhid ok
	[ -f "$FAKE/rescanned" ] || t other "Corsair iCUE LINK System Hub" "" nodriver
	[ "$mode" = odd ] && { printf 'junk\n\t\t\t\ncpu\tonly two\n\xff\xfe\tbad \xc3\x28 bytes\tx\tok\n'; head -c 3000 /dev/zero | tr '\0' A; echo; }
	;;
disks)
	[ "$mode" = noscan ] && exit 3
	[ "$mode" = none ] && exit 0
	[ "$mode" = raid ] && { t - 0 "An SSD that this PC hides" NVMe "" hidden; exit 0; }
	t /dev/nvme0n1 1000204886016 "Samsung SSD 980 PRO 1TB" nvme "Windows 11, 3 partitions" ok
	t /dev/sda 2000398934016 "WDC WD20EZBX-00AYRA0" hdd "1 partition (ntfs), Games" ok
	t /dev/sdb 62008590336 "SanDisk Ultra Fit" usb "Voidix live stick" stick
	t /dev/sdc 8004304896 "Kingston DataTraveler" usb "empty" small
	t /dev/sdd 500107862016 "CT500MX500SSD1" ssd "" readonly
	;;
install)
	cat > "$FAKE/input"
	n=0
	for s in "Checking the disk" "Making the partitions" "Encrypting the disk" "Copying the system" "Building the drivers for this PC" "Writing the start entry"; do
		n=$((n + 1))
		echo "step $n 6 $s"
		for i in 1 2 3 4 5; do echo "log $s, part $i of 5"; done
		[ $n = 4 ] && echo "progress 55"
		[ $n = 5 ] && [ "$mode" = hot ] && { echo "heat 71"; sleep "$(cat "$FAKE/slow")"; echo "heat 91 paused"; for _ in $(seq 100); do sleep 0.1; done; echo "heat 70"; }
		[ $n = 3 ] && [ "$mode" = fail ] && { echo "log cryptsetup: no space left on device" ; echo "failed The disk could not be encrypted: it reports a write error. The disk may be broken."; exit 1; }
		[ $n = 3 ] && [ "$mode" = crash ] && exit 9
		[ $n = 5 ] && [ "$mode" = slow ] && while [ ! -f "$FAKE/go" ]; do sleep 0.1; done
		sleep 0.05
	done
	echo "progress 100"
	echo done
	;;
esac
exit 0
