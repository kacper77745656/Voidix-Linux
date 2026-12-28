#!/bin/bash
# A new kernel whose first start is cut short, on a virtual PC with a real boot menu: UEFI firmware, a disk with a boot partition, a Voidix
# boot file, and the real vunlock, vinit, vpower and vupdate over several starts. A click on Restart (before vupdate looks, and while it
# looks): the PC takes the new kernel again, and keeps it once it may finish. The power button: the kernel goes. About two minutes without KVM.
#   usage: QEMU=PROGRAM OVMF=FOLDER KERNEL=BOOTFILE GEN=FOLDER bash tests/update/again-vm.sh WORK [CORE]
# KERNEL: the stick's boot file (install/make-stick.sh); it finds its system without a password. GEN: a system version with python3 and the
# usual programs. CORE: a built core/ folder; without it, it is built in WORK.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd); W=${1:?usage: see the top of this file}/again-vm; CORE=${2:-}
rm -rf "$W"; mkdir -p "$W"; [ -z "$CORE" ] || CORE=$(cd "$CORE" && pwd); cd "$W"
[ -n "$CORE" ] || { cp -r "$R/core" core; find core -name '*.o' -delete; make -s -j4 -C core DEPS=/usr vinit/vinit power/vpower; CORE=$W/core; }
gcc -static -O1 -Wall -Wextra -o standin "$R/tests/update/again-vm.c"
ID=$(grep -a -o 'voidix\.live=[0-9a-f-]*' "${KCONFIG:-$(dirname "$KERNEL")/k/.config}" | head -1 | cut -d= -f2); [ ${#ID} = 36 ] || { echo "no voidix.live= in the kernel's settings"; exit 1; }
for k in old new; do cp "$KERNEL" $k.efi; printf '%-16s' "$k-kernel" | tr ' ' '\0' >> $k.efi; done          # the same kernel, with a name at the end of the file

# ---- the disk: boot partition, what the boot file takes for the stick, and the PC's system
mkfs.fat -C -F 32 -i ABCD1234 esp.img 131072 > /dev/null; python3 -I "$R/install/fatput.py" esp.img old.efi EFI/BOOT/BOOTX64.EFI
g=stub/system/var/lib/vx/generations/1; mkdir -p $g/bin $g/lib/voidix/live stub/live stub/system/{usr,dev,proc,sys,run,tmp,etc}; cp standin $g/lib/voidix/live/start
truncate -s 16M stub.img; mkfs.ext4 -q -F -O ^has_journal -U "$ID" -E root_owner=0:0 -d stub stub.img
g=root/var/lib/vx/generations/1; mkdir -p $g/bin $g/lib/voidix/services $g/lib/voidix/update root/{usr,dev,proc,sys,run,tmp,etc/voidix,home,efi} root/var/{log,cache} root/var/lib/voidix
for l in bin lib; do ln -s usr/$l root/$l; done; ln -s usr/lib root/lib64
for p in sh bash cat cp mv rm ls mkdir install sync cmp mount umount mountpoint findfs blkid sed awk gawk grep df stat cut wc tr sha256sum id readlink basename dirname pidof python3 python3.15 sleep date printf true env head tail sort touch chmod chown seq vlog; do
	[ ! -e "$GEN/bin/$p" ] || cp -a "$GEN/bin/$p" $g/bin/; done
for p in $g/bin/*; do [ ! -L "$p" ] || [ -e "$p" ] || cp -a "$GEN/bin/$(readlink "$p")" $g/bin/; done
cp "$CORE/vinit/vinit" "$CORE/power/vpower" "$R/core/update/vupdate" $g/bin/; cp standin $g/bin/vterm; cp standin $g/bin/vcomp; chmod 755 $g/bin/vupdate
cp -a "$GEN"/lib/python3.* $g/lib/; rm -rf $g/lib/python3.*/{test,site-packages,idlelib,ensurepip,config-*}
for p in $(find $g/bin $g/lib/python3.* -type f ! -name vterm ! -name vcomp \( -perm /111 -o -name '*.so' \)); do
	LD_TRACE_LOADED_OBJECTS=1 "$GEN/lib/ld-linux-x86-64.so.2" --library-path "$GEN/lib" "$p" 2>/dev/null || :; done | grep -o '=> /[^ ]*' | cut -c4- | sort -u | while read -r l; do cp -L "$GEN/lib/${l##*/}" $g/lib/; done
cp -L "$GEN/lib/ld-linux-x86-64.so.2" $g/lib/
cp "$R/core/update/bootentry.py" "$R/core/update/parts.py" $g/lib/voidix/update/; cp "$R/core/services/vlog" "$R/core/services/vpower" $g/lib/voidix/services/
sed "s|^run = .*|run = /usr/bin/vterm|" "$R/core/services/vterm" > $g/lib/voidix/services/vterm; printf 'about = test\nrun = /usr/bin/vcomp\n' > $g/lib/voidix/services/vcomp
{ echo 'root:x:0:0::/:/bin/sh'; grep '^vlog:' "$GEN/../../../../../etc/passwd"; } > root/etc/passwd; { echo 'root:x:0:'; grep '^vlog:' "$GEN/../../../../../etc/group"; } > root/etc/group
: > root/etc/voidix/desktop; printf 'current = 1\nprevious = 0\ntries = 0\n' > root/var/lib/vx/boot; echo old-kernel > root/var/lib/voidix/kernel; cp new.efi root/var/new.efi
cat > root/etc/setup <<S
# What an update leaves behind (install_kernel in vupdate).
set -eux
mount -t vfat /dev/sda1 /efi; mkdir -p /efi/EFI/voidix; cp /var/new.efi /efi/EFI/voidix/next.efi; umount /efi
P="--guid \$(blkid -p -s PART_ENTRY_UUID -o value /dev/sda1) --part 1 --start 2048 --size 262144"
python3 -I /usr/lib/voidix/update/bootentry.py \$P
python3 -I /usr/lib/voidix/update/bootentry.py \$P --label "Voidix (new kernel)" --loader '\\EFI\\voidix\\next.efi' --once
printf 'name = new-kernel\nversion = 2\nsum = $(sha256sum < new.efi | cut -c1-64)\ngraphics = 0\nnetwork = 0\nsound = 0\nparts = \n' > /var/lib/voidix/kernel-trial; sync
S
pc() {          # NAME, the plan on the input
	cat > root/etc/plan; truncate -s 420M $1.root; mkfs.ext4 -q -F -E root_owner=0:0 -d root $1.root
	truncate -s 568M $1.img; printf 'label: gpt\nstart=1MiB, size=128MiB, type=U\nstart=129MiB, size=16MiB, type=L\nstart=145MiB, size=420MiB, type=L\n' | sfdisk -q $1.img
	dd if=esp.img of=$1.img bs=1M seek=1 conv=notrunc,sparse status=none; dd if=stub.img of=$1.img bs=1M seek=129 conv=notrunc status=none; dd if=$1.root of=$1.img bs=1M seek=145 conv=notrunc,sparse status=none
	cp "$OVMF/OVMF_VARS.4m.fd" $1.vars; : > $1.said
}
run() {         # NAME: until the PC is off
	"$QEMU" -machine q35 -accel tcg,thread=multi -cpu max -smp 2 -m 900 -display none -vga std -nic none -monitor unix:$1.mon,server,nowait -debugcon file:$1.dbg \
		-drive if=pflash,format=raw,readonly=on,file="$OVMF/OVMF_CODE.4m.fd" -drive if=pflash,format=raw,file=$1.vars \
		-device qemu-xhci -drive if=none,id=d,format=raw,file=$1.img -device usb-storage,drive=d,bootindex=9 > $1.qemu 2>&1 &
	local q=$! n=0 pressed=
	while kill -0 $q 2>/dev/null; do
		n=$((n + 1)); if [ $n = 480 ] || grep -q STOP $1.dbg 2>/dev/null; then echo "STOPPED after $((n / 2)) s" >> $1.dbg; kill $q; fi
		if [ -z "$pressed" ] && grep -q press-now $1.dbg 2>/dev/null; then
			pressed=1; python3 -I -c 'import socket,sys,time; s=socket.socket(socket.AF_UNIX); s.connect(sys.argv[1]); s.sendall(b"system_powerdown\n"); time.sleep(.5)' $1.mon
		fi
		sleep 0.5
	done
	wait $q 2>/dev/null || :
	grep -a -v '^[^ s]' $1.dbg >> $1.said || :; grep -a STOP $1.dbg >> $1.said || :
	dd if=$1.img of=$1.root bs=1M skip=145 count=420 status=none; dd if=$1.img of=$1.esp bs=1M skip=1 count=128 status=none
}
printf 'setup\nclick 2\nclick 13\njudged\noff 1\n' | pc click
printf 'setup\nbutton\njudged\noff 1\n' | pc button
rm -rf root stub esp.img stub.img
run click & { run button; run button; } & wait

bad=0; check() { if [ "$2" = "$3" ]; then echo "ok   $1"; else printf 'FAIL %s\n  got  %s\n  want %s\n' "$1" "$2" "$3"; bad=1; fi; }
file() { debugfs -R "cat $2" $1.root 2>/dev/null; }
kernels() { sed -n 's/^start: .*, kernel \([a-z]*\)-kernel.*/\1/p' $1.said | tr '\n' ' '; }
check "clicks: the new kernel comes again until it was looked at, and then stays" "$(kernels click)" "old new new new new "
check "clicks: it is the normal one" "$(file click /var/lib/voidix/kernel)$(file click /var/lib/voidix/kernel-trial)$(file click /var/lib/voidix/kernel-failed)" new-kernel
check "power button: the old kernel comes back" "$(kernels button)" "old new old old "
check "power button: the new one is given up" "$(file button /var/lib/voidix/kernel) $(file button /var/lib/voidix/kernel-failed | sed -n 's/^why = //p')" "old-kernel it did not start, or was switched off too soon"
for c in click button; do echo "== $c"; cat $c.said; file $c /var/log/voidix/current.log | grep -a -h 'vupdate' | sed 's/^/     /' || :; done
rm -f ./*.root ./*.esp
exit $bad
