#!/bin/sh
# The firmware search of the installer against the stick's real kernel, in the emulator: what the kernel says when it loads a
# firmware file, and what install/hardware.py makes of it. (The first real PC was installed without its graphics firmware because
# the made-up kernel messages of the older tests had another path than the real ones.)
#   usage: QEMU=... OVMF=FOLDER GENCPIO=gen_init_cpio TREE=FOLDER sh tests/install/firmware-vm.sh WORK
# TREE: programs for the emulated PC (WORK/tree of vinstall-vm.sh). LIVEWORK: as for install/make-stick.sh (default /var/tmp/live).
# Loads cfg80211 (regulatory.db) and starts an emulated Intel network card (e100 ucode). About a minute.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd); L=${LIVEWORK:-/var/tmp/live}
W=${1:?usage: see the top of this file}/fw; rm -rf "$W"; mkdir -p "$W/root"; cd "$W"
G=$L/stick/live/var/lib/vx/generations/1
cp -a "$TREE/usr" root/; for l in bin:usr/bin sbin:usr/bin lib:usr/lib lib64:usr/lib; do ln -sfn "${l#*:}" "root/${l%%:*}"; done
mkdir -p root/proc root/sys root/dev root/run root/tmp root/usr/lib/firmware root/usr/lib/modules
cp -a "$G"/bin/*mod* root/usr/bin/; cp -a "$G"/lib/libkmod* root/usr/lib/; cp -a "$G"/lib/modules/* root/usr/lib/modules/
mkdir fw; cp -aL "$G"/lib/firmware/regulatory.db* "$G/lib/firmware/e100" fw/      # goes where the kernel looks: the first root, as in an installed system
cp "$R/install/hardware.py" root/hardware.py
cat > root/guest.sh <<'G'
export PATH=/usr/bin LC_ALL=C
echo 'file drivers/base/firmware_loader/main.c +p' > /proc/dynamic_debug/control
modprobe -a cfg80211 e100; ls /sys/bus/pci/drivers/e100 | grep 0000
sleep 2
python3 -I - <<'P'
import fcntl, os, socket, struct
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
for n in os.listdir("/sys/class/net"):
    if n != "lo":
        try: fcntl.ioctl(s, 0x8914, struct.pack("16sh14x", n.encode(), 1))      # up
        except OSError as e: print(n, e)
P
sleep 1
echo "== the kernel says"; dmesg | grep -i -E 'firmware from|e100' ; echo "== found"; python3 -I /hardware.py firmware; echo "check: $(python3 -I /hardware.py check; echo $?)"
G
cat > init <<'I'
#!/usr/bin/bash
export PATH=/usr/bin
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys
for i in $(seq 300); do [ -b /dev/sda ] && [ -b /dev/sdb ] && break; sleep 0.2; done
sleep 1; a=/dev/sda b=/dev/sdb; [ "$(cat /sys/block/sda/size)" -gt 100000 ] || { a=/dev/sdb; b=/dev/sda; }
mount -o ro $a /new; mount --move /dev /new/dev; mount -t proc proc /new/proc; mount -t sysfs sys /new/sys; mount -t tmpfs t /new/run; mount -t tmpfs t /new/tmp
chroot /new /usr/bin/bash /guest.sh > /new/run/result 2>&1
{ cat /new/run/result; echo "== end"; } > /new$b; sync
chroot /new python3 -I -c 'import ctypes; ctypes.CDLL(None).reboot(0x4321fedc)'
I
{
	for d in dev proc sys new usr usr/bin usr/lib; do echo "dir /$d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"; echo "slink /lib64 usr/lib 0777 0 0"; echo "slink /lib usr/lib 0777 0 0"
	echo "file /init $PWD/init 0755 0 0"; echo "dir /usr/lib/firmware 0755 0 0"; echo "dir /usr/lib/firmware/e100 0755 0 0"
	(cd fw && find . -type f) | while read -r f; do echo "file /usr/lib/firmware/${f#./} $PWD/fw/${f#./} 0644 0 0"; done
	echo "file /usr/lib/ld-linux-x86-64.so.2 $(readlink -f root/usr/lib/ld-linux-x86-64.so.2) 0755 0 0"
	for b in bash mount seq sleep cat sync chroot; do echo "file /usr/bin/$b $PWD/root/usr/bin/$b 0755 0 0"; done
	for b in bash mount seq sleep cat sync chroot; do
		LD_TRACE_LOADED_OBJECTS=1 root/usr/lib/ld-linux-x86-64.so.2 --library-path "$PWD/root/usr/lib" "root/usr/bin/$b"
	done | grep -o '/[^ ]*\.so[^ ]*' | sort -u | grep -v ld-linux | while read -r l; do
		echo "file /usr/lib/$(basename "$l") $(readlink -f "$PWD/root/usr/lib/$(basename "$l")") 0755 0 0"; done
} > initrd.list
"$GENCPIO" initrd.list > initrd
truncate -s 1500M data.img; mkdir -p root/new; mkfs.ext4 -q -F -d root data.img; truncate -s 8M out.img; rm -rf root
cp "$OVMF/OVMF_VARS.4m.fd" vars.fd
timeout 300 "$QEMU" -machine q35 -accel tcg,thread=multi -cpu max -smp 4 -m 1200 -display none -vga std -no-reboot \
	-drive if=pflash,format=raw,readonly=on,file="$OVMF/OVMF_CODE.4m.fd" -drive if=pflash,format=raw,file=vars.fd \
	-kernel "${KERNEL:-$L/BOOTX64.EFI}" -initrd initrd -device qemu-xhci -drive if=none,id=s,format=raw,file=data.img -device usb-storage,drive=s \
	-drive if=none,id=o,format=raw,file=out.img -device usb-storage,drive=o -nic user,model=i82551 > qemu.log 2>&1 || cat qemu.log
tr -d '\0' < out.img > result; cat result; rm -f data.img
grep -q '^== end' result || { echo "FAIL: no result"; exit 1; }
bad=0
for f in regulatory.db e100/d102e_ucode.bin; do
	if sed -n '/^== found/,$p' result | grep -qx "$f"; then echo "ok   $f is found in the real kernel's log"; else echo "FAIL $f is not found"; bad=1; fi
done
exit $bad
