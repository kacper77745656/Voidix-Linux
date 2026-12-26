#!/bin/sh
# Installer: from this PC's scan to the profile its kernel is built from (install/build-kernel.sh). Runs on the live system.
#   usage: sh install/scan.sh PROFILE-FOLDER WORK
# PROFILE-FOLDER gets kernel.config, cmdline, firmware.list, modules (what the scan kept) and hardware.txt.
# WORK needs sources/linux-7.3.5.tar.xz (unpacked here to kernel-src/, as kernel/build.sh wants it) and gets
# firmware/NAME/: the firmware files the kernel loaded here, and the processor's update.
# TOOLS: a folder with bin, include, lib for flex and bc. LIVE_CONFIG: the live kernel's .config (default: /proc/config.gz).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=${1:?usage: sh install/scan.sh PROFILE-FOLDER WORK} WORK=${2:?usage: sh install/scan.sh PROFILE-FOLDER WORK}
FIRMWARE=${FIRMWARE:-/usr/lib/firmware}
HW="python3 $REPO/install/hardware.py"
mkdir -p "$PROFILE" "$WORK"
NAME=$(basename "$PROFILE")
if [ -n "${TOOLS:-}" ]; then export PATH=$TOOLS/bin:$PATH CPATH=$TOOLS/include LIBRARY_PATH=$TOOLS/lib LD_LIBRARY_PATH=$TOOLS/lib; fi

$HW list > "$PROFILE/hardware.txt"
$HW modules "$PROFILE/modules" 2> "$PROFILE/unused.txt"
if grep -q AuthenticAMD "${PROC:-/proc}/cpuinfo"; then VENDOR=amd; else VENDOR=intel; fi

# The kernel source, unpacked and patched exactly as kernel/build.sh does it (same stamp, so it is not done twice).
LINUX=linux-7.3.5
STAMP=$( (echo "$LINUX"; cat "$REPO"/kernel/patches/*.patch) 2>/dev/null | sha256sum | cut -c1-16)
if [ "$(cat "$WORK/kernel-src/.stamp" 2>/dev/null)" != "$STAMP" ]; then
	rm -rf "$WORK/kernel-src"; mkdir -p "$WORK/kernel-src"
	tar -C "$WORK/kernel-src" -xf "$WORK/sources/$LINUX.tar.xz"
	for p in "$REPO"/kernel/patches/*.patch; do patch -d "$WORK/kernel-src/$LINUX" -p1 --quiet < "$p"; done
	echo "$STAMP" > "$WORK/kernel-src/.stamp"
fi

LIVE=$WORK/live.config
if [ -n "${LIVE_CONFIG:-}" ]; then cp "$LIVE_CONFIG" "$LIVE"; else gzip -dc /proc/config.gz > "$LIVE"; fi
sed -i 's/^CONFIG_UEVENT_HELPER=y/# CONFIG_UEVENT_HELPER is not set/' "$LIVE"
mkdir -p "$WORK/tmp"
ALSO="$REPO/kernel/base.config $REPO/install/common-$VENDOR.config" TMPDIR=$WORK/tmp \
	sh "$REPO/install/make-config.sh" "$WORK/kernel-src/$LINUX" "$PROFILE/modules" "$WORK/drivers.config" "$LIVE"
# Drivers that are built into the stick's kernel, so that no module names them: those with a device here.
has_device() { for e in /sys/bus/"$1"/drivers/"$2"/*; do [ -L "$e" ] && [ "${e##*/}" != module ] && return 0; done; return 1; }
{
	if has_device pci ehci-pci; then echo "CONFIG_USB_EHCI_HCD=y"; echo "CONFIG_USB_EHCI_PCI=y"; fi
	if has_device pci ohci-pci; then echo "CONFIG_USB_OHCI_HCD=y"; echo "CONFIG_USB_OHCI_HCD_PCI=y"; fi
	if has_device pci uhci_hcd; then echo "CONFIG_USB_UHCI_HCD=y"; fi
	# A graphics card with several screens has more sound outputs than the 32 fixed numbers allow.
	if grep -q '^CONFIG_SND=y' "$WORK/drivers.config"; then echo "CONFIG_SND_DYNAMIC_MINORS=y"; fi
} > "$WORK/builtin.config"
{
	cat "$REPO/install/common-$VENDOR.config"
	echo "CONFIG_NR_CPUS=$(grep -c '^processor' "${PROC:-/proc}/cpuinfo")"
	cat "$WORK/drivers.config" "$WORK/builtin.config"
} > "$PROFILE/kernel.config"

# Options for the kernel command line that belong to the hardware.
: > "$PROFILE/cmdline"
# A game on NVIDIA and AMD needs nothing here; the laptop's panel fixes stay in devices/galaxybook5pro.
case $(cat /sys/class/dmi/id/product_name 2>/dev/null) in 940XHA*) cat "$REPO/devices/galaxybook5pro/cmdline" > "$PROFILE/cmdline";; esac

# Firmware: exactly the files the kernel loaded since the start, with the links that lead to them, and the Wi-Fi rules.
FW=$WORK/firmware/$NAME
rm -rf "$FW"; mkdir -p "$FW"
$HW check || exit 1
$HW firmware > "$WORK/firmware.loaded" 2> "$PROFILE/firmware-missing.txt"
# amdgpu's part for the first GCN cards only where such a card loaded its firmware.
old() { grep -q -E "^(amdgpu|radeon)/($1)_" "$WORK/firmware.loaded"; }
old 'tahiti|pitcairn|verde|oland|hainan' || sed -i '/^CONFIG_DRM_AMDGPU_SI=/d' "$PROFILE/kernel.config"
old 'bonaire|hawaii|kaveri|kabini|mullins' || sed -i '/^CONFIG_DRM_AMDGPU_CIK=/d' "$PROFILE/kernel.config"
{ cat "$WORK/firmware.loaded"; echo regulatory.db; echo regulatory.db.p7s; } | sort -u | while read -r f; do
	[ -n "$f" ] && [ -e "$FIRMWARE/$f" ] || continue
	mkdir -p "$FW/$(dirname "$f")"
	cp -L "$FIRMWARE/$f" "$FW/$f"            # the file itself, whatever the links in between were called
done
# The processor's own update goes inside the kernel (kernel/build.sh reads the "ucode" lines).
: > "$PROFILE/firmware.list"
if [ $VENDOR = intel ]; then
	U=intel-ucode/$(awk -F: '/^cpu family/ {f=$2} /^model\t/ {m=$2} /^stepping/ {s=$2; printf "%02x-%02x-%02x", f, m, s; exit}' "${PROC:-/proc}/cpuinfo")
else
	U=amd-ucode/$(awk -F: '/^cpu family/ {if ($2 + 0 < 21) print "microcode_amd.bin"; else printf "microcode_amd_fam%02xh.bin", $2; exit}' "${PROC:-/proc}/cpuinfo")
fi
if [ -f "$FIRMWARE/$U" ]; then mkdir -p "$FW/$(dirname "$U")"; cp -L "$FIRMWARE/$U" "$FW/$U"; echo "ucode $U" > "$PROFILE/firmware.list"; fi
echo "scan: $VENDOR, $(($(wc -l < "$PROFILE/modules") - 1)) drivers, $(grep -c '=y$' "$PROFILE/kernel.config") options, $(find "$FW" -type f | wc -l) firmware files"
