#!/bin/sh
# Make the Voidix stick: a live system for any x86-64 PC with AVX2 that scans the PC and installs Voidix on it.
#   usage: sh install/make-stick.sh system|settings|live|app|kit|boot|check|image OUT.img|write /dev/sdX
# Work folder: LIVEWORK (default /var/tmp/live), with
#   any/        packages built for any PC (install/build-any.sh)
#   k/          the live kernel, built with modules (install/live-config.py)
#   firmware/   install/live-firmware.sh        dl/hwdata/   pci.ids and usb.ids
# The stick has two partitions: VOIDIX (FAT, the boot file and the installer's logs) and an ext4 one with
#   system/   exactly what gets installed: no personal files, no settings of the computer it was made on
#   live/     only for running from the stick: all drivers and firmware, the Installer app
#   kit/      what a PC needs to build its own kernel: source, tools, this repository's scripts
# write erases the whole stick and refuses anything that is not a USB disk.
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
W=${LIVEWORK:-/var/tmp/live}
S=$W/stick G=var/lib/vx/generations/1
KB=${KB:-/var/tmp/kb}
LINUX=$(sed -n 's/^LINUX=//p' "$R/kernel/build.sh")
KSRC=${KSRC:-$KB/kernel-src/$LINUX}
GEN=${GEN:-/var/lib/vx/generations/$(sed -n 's/^current *= *//p' /var/lib/vx/boot)}
DROP=${DROP:-siups homelab-launcher vmedia-local firmware-galaxybook5pro}     # the packages of the computer it is made on
OWNAPPS="writer spreadsheet database image pdf vmedia vmusic snipping mistral"
say() { echo "== $*"; }
die() { echo "STOPPED: $*" >&2; exit 1; }

# Packages that must come from any/: the laptop's own would run on the laptop only.
NEED="mesa libdrm libelf gcc python perl poppler ffmpeg cairo freetype libpng libwebp opus dav1d openh264 vx voidix-core voidix-desktop voidix-apps voidix-release"
# Voidix's own programs, which the stick also has for every kind of processor (install/build-tuned.sh with these names).
TUNED=${TUNED-vx voidix-core voidix-desktop voidix-apps}

# The packages in any/, each in its newest version (the ones of earlier sticks and updates may still lie there).
newest() {
	ls "$W"/any/*.vx | sort -V | awk '{ n = $0; sub(/-[^-]*-[^-]*[.]vx$/, "", n); f[n] = $0 } END { for (n in f) print f[n] }' | sort
}

cmd_system() {
	T=$S/system
	for p in $NEED; do ls "$W"/any/"$p"-[0-9]*.vx > /dev/null 2>&1 || die "$p was not built for any PC yet (install/build-any.sh $p)"; done
	rm -rf "${T:?}"; mkdir -p "$T"
	say "system tree from $GEN"
	for d in etc var home boot dev proc sys run tmp; do mkdir -p "$T/$d"; done
	ln -s usr/bin "$T/bin"; ln -s usr/bin "$T/sbin"; ln -s usr/lib "$T/lib"; ln -s usr/lib "$T/lib64"
	chmod 1777 "$T/tmp"
	cp -a "$GEN" "$T/usr"
	have=$(ls "$T/usr/lib/vx/db")
	gone=; for p in $DROP; do if echo "$have" | grep -qx "$p"; then gone="$gone $p"; fi; done
	# shellcheck disable=SC2086
	[ -z "$gone" ] || vx --root "$T" remove --nodeps $gone > "$W/system.log" 2>&1 || die "vx remove: $W/system.log"
	pk=$(newest | grep -v '/kmod-')
	# shellcheck disable=SC2086
	vx --root "$T" install --nodeps --force $pk >> "$W/system.log" 2>&1 || { tail -5 "$W/system.log"; die "vx install"; }
	mkdir -p "$T/usr/lib/gio/modules"          # glib's empty folder goes with the packages above
	vx --root "$T" verify > "$W/verify.log" 2>&1 || { tail -5 "$W/verify.log"; die "vx verify"; }
	rm -rf "$T/usr/lib/firmware"
	mkdir -p "$T/usr/lib/firmware" "$T/usr/lib/modules"
	cmd_settings
}

cmd_settings() {
	T=$S/system
	if [ -d "$T/$G" ]; then rmdir "$T/usr"; mv "$T/$G" "$T/usr"; fi          # run again
	rm -rf "$T/etc" "$T/home" "$T/var"; mkdir -p "$T/etc" "$T/home" "$T/var"
	say "settings of a new system"
	cp "$R/image/etc/hosts" "$T/etc/"
	for f in passwd group; do                  # only root and the services' own users; both files from the same system
		awk -F: '$3 == 0 || ($3 > 100 && $3 < 1000)' "/etc/$f" > "$T/etc/$f"
	done
	ln -sf /usr/share/zoneinfo/Europe/London "$T/etc/localtime"
	ln -sf ../usr/lib/os-release "$T/etc/os-release"
	mkdir -p "$T/etc/voidix"
	: > "$T/etc/voidix/desktop"
	echo terminal > "$T/etc/voidix/background"
	printf 'chromium allow\nmistral allow\n' > "$T/etc/voidix/network"      # what Apps writes when it installs a browser
	install -d -m 700 "$T/home/voidix"
	mkdir -p "$T/home/voidix/Documents" "$T/home/voidix/Gallery"
	install -d -m 2775 -o 0 -g 20000 "$T/home/voidix/Downloads"
	install -d -m 700 "$T/home/voidix/Trash"
	install -d -m 755 "$T/var/log" "$T/var/cache" "$T/var/empty" "$T/var/apps" "$T/var/lib/voidix"
	install -d -m 1777 "$T/var/tmp"
	say "apps"
	N=$T/usr/share/voidix/store
	VSTORE_ROOT=$T "$T/usr/bin/vstore" --from "$N" catalog "$N/catalog.tar.gz" > "$W/apps.log" 2>&1 || die "vstore catalog: $W/apps.log"
	for a in $OWNAPPS; do
		VSTORE_ROOT=$T "$T/usr/bin/vstore" --from "$N" install $a >> "$W/apps.log" 2>&1 || :
		[ -f "$T/var/apps/$a.app" ] || die "app $a was not installed: $W/apps.log"
	done
	cp -a /var/apps/chromium /var/apps/chromium.app "$T/var/apps/"
	ln -sfn /var/apps/chromium/etc/chromium "$T/etc/chromium"
	mkdir -p "$T/$(dirname $G)"
	mv "$T/usr" "$T/$G"; mkdir "$T/usr"
	printf '# System versions (generations). Written by vx; vunlock and vinit update tries.\ncurrent = 1\nprevious = 0\ntries = 0\n' > "$T/var/lib/vx/boot"
	say "system: $(du -sm "$T" | cut -f1) MB"
}

cmd_live() {
	L=$S/live
	rm -rf "${L:?}"; mkdir -p "$L/$G/lib/voidix/live" "$L/$G/lib/voidix/install" "$L/$G/bin" "$L/$G/share/apps" "$L/$G/share/hwdata" "$L/etc/voidix"
	say "module loader"
	K=$(mktemp -d "$W/kmod.XXXXXX"); mkdir -p "$K/usr"
	vx --root "$K" install --nodeps "$(newest | grep '/kmod-')" > /dev/null 2>&1 || die "kmod package"
	cp -a "$K"/usr/bin/* "$L/$G/bin/"; cp -a "$K"/usr/lib/libkmod.so* "$L/$G/lib/"
	say "drivers"
	export PATH="$KB/tools/bin:$K/usr/bin:$PATH" CPATH=$KB/tools/include LIBRARY_PATH=$KB/tools/lib LD_LIBRARY_PATH=$KB/tools/lib:$K/usr/lib
	make -s -C "$KSRC" O="$W/k" ARCH=x86_64 INSTALL_MOD_PATH="$W/mods" INSTALL_MOD_STRIP=1 DEPMOD="$K/usr/bin/depmod" modules_install > "$W/modules.log" 2>&1 ||
		{ tail -5 "$W/modules.log"; die "modules_install"; }
	V=$(cat "$W/k/include/config/kernel.release")
	rm -rf "$W/mods/lib/modules/$V/build" "$W/mods/lib/modules/$V/source"
	mkdir -p "$L/$G/lib/modules"; mv "$W/mods/lib/modules/$V" "$L/$G/lib/modules/"
	"$K/usr/bin/depmod" -b "$L/var/lib/vx/generations/depmod-root" "$V" 2>/dev/null || :
	rm -rf "$K" "$W/mods" "$L/var/lib/vx/generations/depmod-root"
	[ -s "$L/$G/lib/modules/$V/modules.dep" ] && [ -s "$L/$G/lib/modules/$V/modules.alias" ] || die "depmod wrote no lists"
	say "firmware"
	cp -a "$W/firmware" "$L/$G/lib/firmware"
	cmd_app
}

cmd_app() {
	L=$S/live
	say "names of devices, scripts, Installer app"
	mkdir -p "$L/$G/lib/voidix/live" "$L/$G/lib/voidix/install" "$L/$G/share/apps" "$L/$G/share/hwdata"
	cp "$W/dl/hwdata/pci.ids" "$W/dl/hwdata/usb.ids" "$L/$G/share/hwdata/"
	install -m 755 "$R"/install/live/* "$L/$G/lib/voidix/live/"
	install -m 755 "$R/install/vinstall" "$L/$G/lib/voidix/install/"
	install -m 644 "$R/core/update/bootentry.py" "$R/install/hardware.py" "$R/install/cool.sh" "$L/$G/lib/voidix/install/"
	install -m 644 "$R/desktop/apps-live/installer.app" "$L/$G/share/apps/"
	install -Dm644 "$R/desktop/apps-live/trusted" "$L/$G/share/voidix/trusted.d/installer"
	install -m 755 "${VINSTALLER:?the built desktop/vapps/vinstaller}" "$L/$G/bin/vinstaller"
	printf 'terminal\ninstaller\n' > "$L/etc/voidix/background"
	chown -R 0:0 "$L"
	say "live: $(du -sm "$L" | cut -f1) MB, $(find "$L/$G/lib/modules" -name '*.ko' | wc -l) drivers"
}

cmd_kit() {
	K=$S/kit
	sh "$R/install/stick-config.sh" "$W/k/.config" || die "the stick's kernel is older than what the PCs' kernels are made from"
	rm -rf "${K:?}"; mkdir -p "$K/repo" "$K/work/sources" "$K/tools" "$K/graphics" "$K/programs"
	for v in intel amd nvidia; do [ ! -d "$W/graphics/$v" ] || cp -a "$W/graphics/$v" "$K/graphics/"; done      # tailor.sh
	for c in $(sed -n 's/^\([a-z][^ ]*\).*/\1/p' "$R/devices/generic/processors"); do                             # tailor.sh, too
		mkdir "$K/programs/$c"
		for p in $TUNED; do
			m=$S/system/$G/lib/vx/db/$p/meta          # exactly the version that the system on the stick has
			f=$c/$p-$(sed -n 's/^version = //p' "$m")-$(sed -n 's/^release = //p' "$m").vx
			cp "$W/any/$f" "$K/programs/$c/" || die "$f is missing (sh install/build-tuned.sh $TUNED). Without them: TUNED= in front of this command"
		done
	done
	[ ! -d "$S/system" ] || du -sk "$S/system" | cut -f1 > "$S/system.kb"                                     # vinstall's progress
	for d in install kernel image devices; do cp -a "$R/$d" "$K/repo/"; done
	rm -rf "$K/repo/install/recipes" "$K/repo/install/__pycache__"
	cp "$R/core/update/parts.py" "$K/repo/install/"                         # scan.sh writes down the parts with it
	sh "$R/kernel/name.sh" > "$K/NAME"; mv "$K/NAME" "$K/repo/kernel/NAME"
	cp "$KB/sources/$LINUX.tar.xz" "$K/work/sources/"
	for d in bin include lib share; do cp -a "$KB/tools/$d" "$K/tools/"; done
	chown -R 0:0 "$K"
	say "kit: $(du -sm "$K" | cut -f1) MB, kernel $(cat "$K/repo/kernel/NAME")"
}

# The live kernel with its first program inside. UUID: of the stick's ext4 partition.
cmd_boot() {
	U=$(cat "$W/uuid" 2>/dev/null || cat /proc/sys/kernel/random/uuid); echo "$U" > "$W/uuid"
	export PATH="$KB/tools/bin:$PATH" CPATH=$KB/tools/include LIBRARY_PATH=$KB/tools/lib LD_LIBRARY_PATH=$KB/tools/lib
	export KBUILD_BUILD_TIMESTAMP="@1760400000" KBUILD_BUILD_USER=voidix KBUILD_BUILD_HOST=voidix
	mkdir -p "$W/initramfs"; cp "$S/system/$G/lib/voidix/vunlock" "$W/initramfs/init"
	{
		echo "dir /dev 0755 0 0"; echo "nod /dev/console 0600 0 0 c 5 1"
		for d in /proc /sys /sysroot /usr /usr/lib; do echo "dir $d 0755 0 0"; done
		echo "slink /lib usr/lib 0777 0 0"
		echo "file /init $W/initramfs/init 0755 0 0"
	} > "$W/initramfs/list"
	CMD="$(grep -v '^#' "$R/kernel/cmdline" | tr '\n' ' ' | sed 's/ $//') voidix.live=$U ${LIVE_OPTIONS:-}"
	{
		grep -v -E '^(# )?CONFIG_(CMDLINE|CMDLINE_BOOL|CMDLINE_OVERRIDE|INITRAMFS_SOURCE|INITRAMFS_COMPRESSION_[A-Z0-9]+|INITRAMFS_ROOT_[UG]ID)[ =]' "$W/k/.config"
		echo 'CONFIG_CMDLINE_BOOL=y'; echo "CONFIG_CMDLINE=\"$CMD\""; echo 'CONFIG_CMDLINE_OVERRIDE=y'
		echo "CONFIG_INITRAMFS_SOURCE=\"$W/initramfs/list\""; echo 'CONFIG_INITRAMFS_COMPRESSION_ZSTD=y'
	} > "$W/k/.config.new"
	mv "$W/k/.config.new" "$W/k/.config"
	make -s -C "$KSRC" O="$W/k" ARCH=x86_64 olddefconfig > "$W/boot.log" 2>&1
	grep -q "voidix.live=$U" "$W/k/.config" && grep -q '^CONFIG_INITRAMFS_COMPRESSION_ZSTD=y' "$W/k/.config" || die "boot options were not accepted"
	make -C "$KSRC" O="$W/k" ARCH=x86_64 -j"$(nproc)" bzImage >> "$W/boot.log" 2>&1 || { tail -5 "$W/boot.log"; die "boot file"; }
	cp "$W/k/arch/x86/boot/bzImage" "$W/BOOTX64.EFI"
	say "boot file: $(stat -c %s "$W/BOOTX64.EFI") bytes, stick id $U"
}

# Nothing of the computer it was made on, nothing that only the laptop's processor can run.
cmd_check() {
	bad=0
	for w in "$(sed -n 's/^\[user\]//p;s/^[[:space:]]*email *= *//p' "$HOME/.gitconfig" | head -1)"; do
		[ -z "$w" ] || ! grep -rlF -- "$w" "$S/system/etc" "$S/system/home" "$S/system/var/lib/voidix" "$S/kit/repo" 2>/dev/null | grep . || { echo "BAD: an email address is on the stick"; bad=1; }
	done
	find "$S/system/home" -type f | grep . && { echo "BAD: files in home"; bad=1; }
	for f in "$S"/kit/programs/*/*.vx; do
		[ -f "$f" ] || continue
		p=$(basename "$f"); p=${p%-*-*}; m=$S/system/$G/lib/vx/db/$p/meta
		[ "$p-$(sed -n 's/^version = //p' "$m")-$(sed -n 's/^release = //p' "$m").vx" = "$(basename "$f")" ] || { echo "BAD: $f is another version than the system's"; bad=1; }
	done
	[ -e "$S/system/var/lib/voidix/wifi" ] && { echo "BAD: Wi-Fi settings on the stick"; bad=1; }
	find "$S/system/$G" "$S/system/var/apps" "$S/live/$G/bin" "$S/kit/tools" \( -name '*.so*' -o -perm -u+x \) -type f -size +8k -print0 |
		xargs -0 -P "$(nproc)" -n 1 sh "$R/install/isa.sh" > "$W/isa.txt" 2>/dev/null
	grep -v -E "$(cat "$R/install/isa-dispatch.txt")" "$W/isa.txt" | grep . && { echo "BAD: programs with instructions other PCs lack"; bad=1; }
	[ $bad = 0 ] || exit 1
	say "check OK: $(wc -l < "$W/isa.txt") programs choose such instructions themselves, no personal files"
}

fill() {      # $1 = ext4 device or image, $2 = FAT device or image
	mkfs.fat -F 32 -n VOIDIX "$2" > /dev/null
	mkfs.ext4 -q -F -L voidix-stick -U "$(cat "$W/uuid")" -m 0 -O ^has_journal -E root_owner=0:0 -d "$S" "$1" 2>&1 | grep -v '^$' || :
}

cmd_image() {
	OUT=${1:?image file}
	need=$(( $(du -sm "$S" | cut -f1) * 11 / 10 + 600 ))
	rm -f "$OUT" "$OUT.p1" "$OUT.p2"
	truncate -s 512M "$OUT.p1"; truncate -s "${need}M" "$OUT.p2"
	fill "$OUT.p2" "$OUT.p1"
	truncate -s $((need + 514))M "$OUT"
	printf 'label: gpt\nstart=1MiB, size=512MiB, type=U, name="Voidix stick boot"\nstart=513MiB, size=%sMiB, type=L, name="Voidix stick"\n' "$need" | sfdisk -q "$OUT"
	python3 "$R/install/fatput.py" "$OUT.p1" "$W/BOOTX64.EFI" EFI/BOOT/BOOTX64.EFI
	dd if="$OUT.p1" of="$OUT" bs=1M seek=1 conv=notrunc,sparse status=none
	dd if="$OUT.p2" of="$OUT" bs=1M seek=513 conv=notrunc,sparse status=none
	rm -f "$OUT.p1" "$OUT.p2"
	say "image $OUT: $((need + 514)) MB"
}

cmd_write() {
	D=${1:?/dev/sdX}; n=$(basename "$D")
	[ -b "$D" ] && [ -e "/sys/block/$n" ] || die "$D is not a whole disk"
	readlink -f "/sys/block/$n" | grep -q /usb || die "$D is not a USB disk"
	[ "$(cat "/sys/block/$n/removable")" = 1 ] || die "$D is not a removable disk"
	grep -q "^$D" /proc/mounts && die "$D is mounted"
	say "erasing $D ($(cat "/sys/block/$n/device/model" | sed 's/ *$//'), $(( $(cat "/sys/block/$n/size") / 2097152 )) GB)"
	wipefs -q -a "$D"[0-9]* "$D" 2>/dev/null || wipefs -q -a "$D"
	printf 'label: gpt\nstart=1MiB, size=1024MiB, type=U, name="Voidix stick boot"\nstart=1025MiB, type=L, name="Voidix stick"\n' | sfdisk -q "$D"
	partx -u "$D" 2>/dev/null || :
	i=0; while [ ! -b "${D}2" ] && [ $i -lt 50 ]; do sleep 0.2; i=$((i + 1)); done
	[ -b "${D}2" ] || die "the partitions did not appear"
	fill "${D}2" "${D}1"
	M=$(mktemp -d); mount -t vfat "${D}1" "$M"
	mkdir -p "$M/EFI/BOOT"; cp "$W/BOOTX64.EFI" "$M/EFI/BOOT/"; umount "$M"; sync; blockdev --flushbufs "$D"
	mount -t vfat -o ro "${D}1" "$M"; cmp "$W/BOOTX64.EFI" "$M/EFI/BOOT/BOOTX64.EFI" || die "the boot file on the stick differs"; umount "$M"
	say "comparing every file on the stick"
	mount -t ext4 -o ro,noload "${D}2" "$M"
	if (cd "$S" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum) | (cd "$M" && sha256sum -c --quiet) ; then ok=1; else ok=0; fi
	umount "$M"; rmdir "$M"
	[ $ok = 1 ] || die "files on the stick differ from what was written: use another stick"
	say "stick OK"
}

c=${1:-}; [ $# -gt 0 ] && shift
case $c in system|settings|live|app|kit|boot|check|image|write) "cmd_$c" "$@" ;; *) sed -n '2,17p' "$0"; exit 1 ;; esac
