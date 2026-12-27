#!/bin/sh
# install/vinstall on a virtual PC with empty virtual disks: a real start through UEFI, a real USB stick, NVMe disks,
# device-mapper and boot menu. Only the kernel build is a stand-in here (it writes a small file).
#   usage: QEMU=... OVMF=FOLDER KERNEL=bzImage GENCPIO=gen_init_cpio VLUKS=... PACKAGES="DIR DIR" sh tests/install/vinstall-vm.sh WORK
# KERNEL needs NVMe, USB storage, ext4, FAT and dm-crypt built in: a Voidix boot file has them (our /init replaces its own).
# The programs must run on the emulated processor: packages built for every PC (x86-64-v3), not for the laptop's only (its
# Python stops there). Folders named later in PACKAGES win when they hold the same version.
# Touches nothing outside WORK, needs about 2 GB there and 1.2 GB of memory. Takes several minutes.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
W=${1:?usage: see the top of this file}
rm -rf "$W/vm"; mkdir -p "$W/vm/root" "$W/vm/stick/kit/work/sources" "$W/vm/esp"; cd "$W/vm"
say() { echo "$(date +%T) $*"; }

say "programs for the virtual PC"
if [ ! -d "$W/tree" ]; then
	mkdir -p "$W/tree.new"
	set --
	for p in glibc gcc-libs bash readline ncurses-libs coreutils gmp grep pcre2 sed gawk mpfr findutils diffutils tar util-linux util-linux-libs \
		dosfstools e2fsprogs python openssl libffi zlib xz-libs zstd-libs bzip2-libs sqlite expat libcap tzdata procps-ng; do
		f=$(for d in $PACKAGES; do ls "$d/$p"-[0-9]*.vx 2>/dev/null || true; done | sed 's|.*/|& |' | sort -s -V -k2 | tail -1 | tr -d ' ')
		[ -n "$f" ] || { echo "no package $p"; exit 1; }
		set -- "$@" "$f"
	done
	vx --root "$W/tree.new" install --nodeps "$@" >/dev/null
	rm -rf "$W/tree.new/usr/lib/python3.15/test" "$W/tree.new/usr/include"
	mv "$W/tree.new" "$W/tree"
fi
cp -a "$W/tree/." root/
for l in bin:usr/bin sbin:usr/bin lib:usr/lib lib64:usr/lib; do ln -sfn "${l#*:}" "root/${l%%:*}"; done
mkdir -p root/proc root/sys root/dev root/run root/tmp root/var root/etc root/usr/lib/voidix
printf 'root:x:0:0:root:/:/usr/bin/bash\nvwifi:x:105:105::/:/usr/bin/false\n' > root/etc/passwd
printf 'root:x:0:\nvwifi:x:105:\n' > root/etc/group
cp "$VLUKS" root/usr/lib/voidix/vluks
cp "$R/tests/install/vinstall-vm/guest.sh" root/guest.sh

say "the system to install and the made-up installer kit"
S=stick/system
mkdir -p $S/var/lib/vx/generations $S/var/tmp $S/usr $S/etc/voidix $S/home/voidix $S/boot $S/var/lib/voidix
cp -a "$W/tree/usr" $S/var/lib/vx/generations/1
rm -rf $S/var/lib/vx/generations/1/lib/python3.*
printf '#!/bin/sh\n' > $S/var/lib/vx/generations/1/bin/vinit; chmod 755 $S/var/lib/vx/generations/1/bin/vinit
mkdir -p $S/var/lib/vx/generations/1/lib/firmware/other $S/var/lib/vx/generations/1/lib/voidix
echo x > $S/var/lib/vx/generations/1/lib/firmware/other/notthispc.bin
echo vunlock > $S/var/lib/vx/generations/1/lib/voidix/vunlock
printf 'current = 1\nprevious = 0\ntries = 0\n' > $S/var/lib/vx/boot
for l in bin:usr/bin lib:usr/lib; do ln -sfn "${l#*:}" "$S/${l%%:*}"; done
chmod 1777 $S/var/tmp; chmod 700 $S/home/voidix
echo src > stick/kit/work/sources/linux-7.3.5.tar.xz
mkdir -p stick/kit/repo/install stick/kit/repo/kernel stick/kit/tools
echo 7.3.5-202612270000 > stick/kit/repo/kernel/NAME
cp "$R/install/vinstall" "$R/core/update/bootentry.py" "$R/install/hardware.py" "$R/install/cool.sh" stick/kit/repo/install/
cat > stick/kit/repo/install/scan.sh <<'X'
set -e; [ -f "$2/sources/linux-7.3.5.tar.xz" ]
echo CONFIG_DRM_I915=y > "$1/kernel.config"; echo quiet > "$1/cmdline"; echo "lf gpu/a.bin" > "$1/firmware.list"; echo "made-up PC" > "$1/hardware.txt"
N=$2/firmware/$(basename "$1"); mkdir -p "$N/gpu" "$N/intel-ucode"; echo g > "$N/gpu/a.bin"; echo w > "$N/wifi.ucode"; echo u > "$N/intel-ucode/06-bd-01"
X
cat > stick/kit/repo/install/build-kernel.sh <<'X'
set -e; [ -f "$1/kernel.config" ]; [ "$(cat "$2")" = vunlock ]; [ -d "$TOOLS" ]; [ -d "$WORK/firmware/thispc" ]
L=$(dirname "$4")/kernel-build.log; echo "nproc $(nproc)" > "$L"
[ ! -e /run/fail-build ] || { echo "error: made up" >> "$L"; exit 1; }
mkdir -p "$(dirname "$4")/initramfs"; (cd "$WORK/firmware/thispc"; for f in gpu/a.bin wifi.ucode; do [ -e /run/lose-firmware ] || echo "file /usr/lib/firmware/$f $PWD/$f 0644 0 0"; done) > "$(dirname "$4")/initramfs/initramfs.list"
i=0; while [ $i -lt 14 ]; do i=$((i + 1)); seq 200 | sed 's/^/  CC      a/' >> "$L"
	if [ -e /run/slow-build ]; then bash -c 'exec -a fake-compiler sleep 60'; else sleep 0.5; fi; done
{ echo "boot file for $3 $5"; head -c 12000000 /dev/urandom; } > "$4"
X

say "the virtual stick"
truncate -s 256M esp.img; mkfs.fat -F 32 -n VOIDIXLIVE esp.img >/dev/null
mkdir stick/vmroot; cp -a root/. stick/vmroot/
truncate -s 1500M data.img; mkfs.ext4 -q -F -d stick data.img
truncate -s 1800M stick.img
printf 'label: gpt\nstart=1MiB,size=256MiB,type=U\nsize=1500MiB\n' | sfdisk -q stick.img
dd if=esp.img of=stick.img bs=1M seek=1 conv=notrunc,sparse status=none
dd if=data.img of=stick.img bs=1M seek=257 conv=notrunc,sparse status=none
rm data.img esp.img
truncate -s 120G target.img; truncate -s 64M out.img; truncate -s 1G small.img

say "the start file system"
cat > init <<'X'
#!/usr/bin/bash
export PATH=/usr/bin
mount -t devtmpfs dev /dev; mount -t proc proc /proc; mount -t sysfs sys /sys
for i in $(seq 300); do [ -b /dev/sda2 ] && break; sleep 0.2; done
mkdir -p /new /stk; mount -o ro /dev/sda2 /stk; mount --bind /stk/vmroot /new
mount -t tmpfs run /new/run; mount -t tmpfs tmp /new/tmp; mount --move /dev /new/dev; mount -t proc proc /new/proc; mount -t sysfs sys /new/sys
mkdir -p /new/run/live/stick /new/run/live/boot; mount --move /stk /new/run/live/stick 2>/dev/null || mount -o ro /new/dev/sda2 /new/run/live/stick
mount /new/dev/sda1 /new/run/live/boot
chroot /new /usr/bin/bash /guest.sh
cp /new/run/vinstall/install.log /new/run/out/last.log
o=; for d in /new/sys/block/nvme*; do [ "$(cat $d/size)" = 131072 ] && o=/new/dev/${d##*/}; done
dmesg > /new/run/out/dmesg 2>/dev/null || cat /new/dev/kmsg > /new/run/out/dmesg & sleep 1
chroot /new tar -cf "${o#/new}" -C /run out; sync
chroot /new python3 -I -c 'import ctypes; ctypes.CDLL(None).reboot(0x4321fedc)'
X
{
	for d in dev proc sys new stk usr usr/bin usr/lib; do echo "dir /$d 0755 0 0"; done
	echo "nod /dev/console 0600 0 0 c 5 1"
	echo "slink /lib64 usr/lib 0777 0 0"; echo "slink /lib usr/lib 0777 0 0"
	echo "file /init $PWD/init 0755 0 0"
	echo "file /usr/lib/ld-linux-x86-64.so.2 $(readlink -f root/usr/lib/ld-linux-x86-64.so.2) 0755 0 0"
	for b in bash mount seq sleep mkdir cat cp sync dmesg chroot; do echo "file /usr/bin/$b $PWD/root/usr/bin/$b 0755 0 0"; done
	for b in bash mount seq sleep mkdir cat cp sync dmesg chroot; do
		LD_TRACE_LOADED_OBJECTS=1 root/usr/lib/ld-linux-x86-64.so.2 --library-path "$PWD/root/usr/lib" "root/usr/bin/$b"
	done | grep -o '/[^ ]*\.so[^ ]*' | sort -u | grep -v ld-linux | while read -r l; do
		echo "file /usr/lib/$(basename "$l") $(readlink -f "$PWD/root/usr/lib/$(basename "$l")") 0755 0 0"; done
} > initrd.list
"$GENCPIO" initrd.list > initrd
cp "$OVMF/OVMF_VARS.4m.fd" vars.fd
say "starting it"
"$QEMU" -machine q35 -accel tcg,thread=multi -cpu max -smp 4 -m 1200 -display none -vga std -monitor unix:mon,server,nowait -no-reboot \
	-drive if=pflash,format=raw,readonly=on,file="$OVMF/OVMF_CODE.4m.fd" -drive if=pflash,format=raw,file=vars.fd \
	-kernel "$KERNEL" -initrd initrd -device qemu-xhci -drive if=none,id=s,format=raw,file=stick.img -device usb-storage,drive=s,removable=on \
	-drive if=none,id=t,format=raw,file=target.img,discard=unmap -device nvme,serial=target,drive=t \
	-drive if=none,id=m,format=raw,file=small.img -device nvme,serial=small,drive=m \
	-drive if=none,id=o,format=raw,file=out.img -device nvme,serial=out,drive=o > qemu.log 2>&1 &
echo $! > qemu.pid
wait $! || { cat qemu.log; exit 1; }
tar -xf out.img 2>/dev/null || { echo "the virtual PC gave no results"; exit 1; }
say "finished"
cat out/result
grep -q ': all passed$' out/result
