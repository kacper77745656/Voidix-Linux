#!/bin/bash
# The whole way of a PC whose parts were changed, with real kernels on a virtual PC: a PC with one set of parts gets its kernel from vupdate,
# starts with it, comes back with another graphics card (an old ATI one, with firmware), sound card, network card and a processor by the
# other maker, vupdate builds the next kernel, and that one has to have a driver for everything. Nothing of this computer is changed and
# nothing is downloaded. Two kernel builds: 10 to 30 minutes.
#   usage (root): QEMU=... OVMF=FOLDER GENCPIO=... VSTORE=... VX=... bash tests/update/parts-vm.sh KERNEL-KIT DRIVERS.zst LINUX.tar.xz PACKAGES ANY-KERNEL
# KERNEL-KIT: kit/make-kernel-kit.sh; DRIVERS.zst: kit/make-drivers.sh; PACKAGES: a folder with the packages of install/firmware-packages;
# ANY-KERNEL: a boot file that starts on the virtual PC and has the NVMe driver: it only lists the parts for the first round.
# KEEP: a folder for the two boot files and the logs. FROM: the KEEP folder of an earlier run, whose first kernel is used again.
# MARCH: the processor the kernels are for (the emulator cannot do all that this one can).
set -u
[ $# = 5 ] || { sed -n '2,13s/^# \{0,1\}//p' "$0"; exit 2; }
R0=$(cd "$(dirname "$0")/../.." && pwd) KIT=$(realpath "$1") TABLE=$(realpath "$2") LINUX=$(realpath "$3") PACKAGES=$(realpath "$4") ANY=$(realpath "$5")
T=$(mktemp -d /var/tmp/parts-vm.XXXXXX); chmod 755 "$T"; KEEP=${KEEP:-$T/keep}; mkdir -p "$KEEP" "$T/bin" "$T/boot" "$T/one" "$T/lib"
trap 'rm -rf "${T:?}"' EXIT
bad=0; ok() { echo "ok   $1"; }; no() { bad=1; printf 'FAIL %s\n' "$1"; }
check() { local t=$1; shift; if "$@"; then ok "$t"; else no "$t"; fi; }
ln -s "$VX" "$T/bin/vx"; printf '#!/bin/sh\necho 77\n' > "$T/bin/pidof"; printf '#!/bin/sh\necho "$1" >> "%s/told"\n' "$T" > "$T/bin/tell"; chmod 755 "$T"/bin/pidof "$T"/bin/tell; export PATH=$T/bin:$PATH

# ---- the update: only a kernel. The kit is the real one, but for a processor that the emulator has.
mkdir "$T/kit"; tar -C "$T/kit" -xf "$KIT"; sed -i "s/KERNEL_MARCH=-march=native/KERNEL_MARCH=-march=${MARCH:-znver2}/" "$T/kit/repo/install/build-kernel.sh"
grep -q "march=${MARCH:-znver2}" "$T/kit/repo/install/build-kernel.sh" || { echo "the kit has changed"; exit 1; }
name=$(cat "$T/kit/repo/kernel/NAME") W=$T/www; mkdir -p "$W/latest/download" "$W/download/u"
tar -C "$T/kit" -cf - . | zstd -q -1 -o "$W/download/u/kernel.tar.zst"; rm -rf "${T:?}/kit"; ln -s "$LINUX" "$W/download/u/${LINUX##*/}"
zstd -q -dc "$TABLE" | sed "s,	https://[^	]*/\([^/	]*\)	,	file://$PACKAGES/\1	," | zstd -q -o "$W/download/u/drivers.zst"
of() { echo "$(stat -L -c %s "$1") $(sha256sum < "$1" | cut -c1-64)"; }
{ printf 'voidix-update\nformat = 1\nname = m1\nserial = 1\ndate = 2026-12-27\n'; echo "kernel = $name ${name%-*} $(of "$W/download/u/kernel.tar.zst") u/kernel.tar.zst"
  echo "kernel-source = $(of "$LINUX") file://$W/download/u/${LINUX##*/}"; echo "drivers = $(of "$W/download/u/drivers.zst") u/drivers.zst"; } > "$W/latest/download/index"
openssl genpkey -algorithm ed25519 -out "$T/key" 2>/dev/null; openssl pkey -in "$T/key" -pubout -out "$T/lib/update.pub"; cp "$R0/core/update/bootentry.py" "$R0/core/update/parts.py" "$T/lib/"
openssl pkeyutl -sign -inkey "$T/key" -rawin -in "$W/latest/download/index" -out "$W/latest/download/index.sig"

# ---- the PC: a system version with nothing in it, and the record of an installation that saw only an SSD
S=$T/root G=$S/var/lib/vx/generations; mkdir -p "$T/r/base" "$G" "$S/var/lib/voidix/pc" "$S/var/cache" "$S/etc/voidix" "$S/run/vshell" "$T/esp/EFI/BOOT" "$T/vars"
printf 'name = base\nversion = 1\nrelease = 1\nstrip = no\n' > "$T/r/base/info"; echo 'mkdir -p "$DEST/usr/lib/voidix"; cp /usr/bin/true "$DEST/usr/lib/voidix/vunlock"' > "$T/r/base/build"; printf 'DEVICE = generic\nCFLAGS = -O2\n' > "$T/conf"
vx build "$T/r/base" --bootstrap "$T/boot" --flags "$T/conf" --out "$T" --work "$T/w" --cache "$T/c" > "$T/b.log" 2>&1 || { tail -3 "$T/b.log"; exit 1; }
vx --root "$T/one" install --nodeps "$T/base-1-1.vx" > /dev/null; mv "$T/one/usr" "$G/1"; ln -s var/lib/vx/generations/1 "$S/usr"; printf 'current = 1\nprevious = 0\ntries = 0\n' > "$S/var/lib/vx/boot"
: > "$S/etc/voidix/desktop"; python3 -I -c 'import socket,sys,os; os.chdir(sys.argv[1]); socket.socket(socket.AF_UNIX).bind("ctl")' "$S/run/vshell"
PC=$S/var/lib/voidix/pc; echo quiet > "$PC/cmdline"; : > "$PC/firmware.list"; echo CONFIG_X=y > "$PC/kernel.config"; printf 'Module Size Refs By Bound\nnvme 0 1 - bound\n' > "$PC/modules"; printf 'cpu\tan older one\n' > "$PC/hardware.txt"
PART="--guid 11111111-2222-3333-4444-555555555555 --part 1 --start 2048 --size 2097152"
echo "first kernel" > "$T/esp/EFI/BOOT/BOOTX64.EFI"; python3 -I "$R0/core/update/bootentry.py" --efivars "$T/vars" $PART > /dev/null
v() { env VUPDATE_ROOT="$S" VUPDATE_BASE="file://$W" VUPDATE_LIB="$T/lib" VUPDATE_FETCH="sh $T/fetch" VUPDATE_CPU="$CPU" SYS="$T/pc/sys" PROC="$T/pc/proc" VUPDATE_FITAPPS=true VUPDATE_NOTIFY="$T/bin/tell" VUPDATE_PATH="$T/bin:/usr/bin" \
	VUPDATE_ESP="$T/esp" VUPDATE_PART="$PART" VUPDATE_EFIVARS="$T/vars" CMDLINE="quiet voidix.disk=0-0 voidix.esp=1234-ABCD voidix.kernel=$(sed -n 's/^cmdline	.*voidix.kernel=\([^ ]*\).*/\1/p' "$T/report" 2>/dev/null)" VUPDATE_WAIT=2 VUPDATE_HOLD=0.2 sh "$R0/core/update/vupdate" "$@" 2>&1; }
echo 'cp "${1#file://}" "$2"' > "$T/fetch"

one()   { CPU=skylake; export VGA="-vga std" DEVICES="-device e1000e -device ich9-intel-hda -device hda-duplex"; PROCESSOR=max,vendor=GenuineIntel,family=6,model=60,stepping=3; }
other() { CPU=znver2; export VGA="-vga none -device ati-vga,model=rv100" DEVICES="-device rtl8139 -device igb -device ES1370 -device AC97"; PROCESSOR=max,vendor=AuthenticAMD,family=23,model=49,stepping=0; }
start() { ONLY_REPORT=yes REPORT=$T/report sh "$R0/tests/install/kernel-vm.sh" "$1" "$PROCESSOR" && python3 -I "$R0/tests/install/kernel-vm/pc.py" "$T/report" "$T/pc" > "$T/idle"; }
idle() { grep -v -E '^pci [^ ]+ 0x06' "$T/idle" || :; }          # (bridges need no driver)
fitted() {      # LETTER WHAT: vupdate offers WHAT, builds, and the kernel has everything
	local out; out=$(v check); check "$1: vupdate says what is new: $2" [ "$(sed -n 's/^fits //p' "$S/run/vupdate/status")" = "$2" ]
	out=$(v install) || { no "$1: the kernel: $(tail -n 3 <<< "$out")"; cp "$S/run/vupdate/log" "$KEEP/$1.log"; exit 1; }
	cp "$S/run/vupdate/log" "$KEEP/$1.log"; cp "$T/esp/EFI/voidix/next.efi" "$KEEP/$1.efi"; cp -r "$S/var/lib/voidix/pc.new" "$KEEP/$1.pc"
	grep -h -E '^(drivers|firmware) that' "$KEEP/$1.log" | cut -c1-400
	start "$KEEP/$1.efi"; check "$1: the new kernel starts, and every part has a driver: $(idle | tr '\n' ' ')" [ -z "$(idle)" ]
	cp "$T/report" "$KEEP/$1.report"
	v started > /dev/null; check "$1: it is kept" [ "$(cat "$S/var/lib/voidix/kernel" 2>/dev/null)" = "$(sed -n 's/^cmdline	.*voidix.kernel=\([^ ]*\).*/\1/p' "$T/report")" ]
	out=$(v check); check "$1: then nothing is left to do" grep -q "is up to date" <<< "$out"
}
cpu() { sed -n 's/^model name\t: //p' "$T/pc/proc/cpuinfo" | head -1 | sed 's/CPU //'; }
if [ -n "${FROM:-}" ]; then
	[ "$FROM" -ef "$KEEP" ] || cp -r "$FROM"/one.* "$KEEP/"
	rm -rf "$PC"; cp -r "$KEEP/one.pc" "$PC"; sed -n 's/^cmdline	.*voidix.kernel=\([^ ]*\).*/\1/p' "$KEEP/one.report" > "$S/var/lib/voidix/kernel"; cp "$KEEP/one.efi" "$T/esp/EFI/BOOT/BOOTX64.EFI"
else one; start "$ANY"; fitted one "$(cpu), graphics card, Intel sound card, Intel disk controller"; fi
other; start "$KEEP/one.efi"; echo "     without a driver after the change: $(cut -d' ' -f2,3 "$T/idle" | tr '\n' ' ')"
rm -f "$T/told"; v started > /dev/null; check "the person is told: $(cat "$T/told" 2>/dev/null)" grep -q "AMD graphics card" "$T/told"
fitted other "$(cpu), AMD graphics card, sound card, Intel sound card"
check "the graphics card got its firmware" grep -q -E 'log	.*(Loading R100 Microcode|radeon.*initialized|\[drm\] Initialized radeon)' "$KEEP/other.report"
check "and only the driver that names it" sh -c "grep -q '^radeon ' '$PC/modules' && ! grep -q '^amdgpu ' '$PC/modules'"
check "no driver of the old parts is left" sh -c "! grep -E '^(e1000e|bochs|snd_hda_intel) ' '$PC/modules'"
# (the emulator's card can show a picture, but has no command processor)
check "the kernel of the other parts passes all checks" env KNOWN="ring test failed|cp isn't working|failed initializing CP|Disabling GPU acceleration" sh "$R0/tests/install/kernel-vm.sh" "$KEEP/other.efi" "$PROCESSOR"
[ $bad = 0 ] && echo "parts-vm: all passed" || { echo "parts-vm: FAILED"; exit 1; }
