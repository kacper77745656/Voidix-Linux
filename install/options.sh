#!/bin/sh
# From the record of this PC to the options that its kernel is built with. The installer runs it on the stick (install/scan.sh), and every
# new kernel on the installed PC (install/update-kernel.sh): what Voidix learned since the installation reaches that PC too, and a driver
# that got another name in the new Linux is found by the name of its module.
#   usage: sh install/options.sh PROFILE-FOLDER WORK FIRMWARE-NAMES LIVE-CONFIG
# PROFILE-FOLDER   has `modules` (install/hardware.py modules); gets kernel.config, and firmware.list with the processor's own update
# WORK             has sources/linux-VERSION.tar.xz; gets kernel-src/, unpacked as kernel/build.sh wants it
# FIRMWARE-NAMES   a file with the names of the firmware files that this PC loaded
# LIVE-CONFIG      the .config of the stick's kernel, which has every driver as a module
# Needs make, gcc, flex, bison, bc, perl and python. SYS and PROC: other folders than /sys and /proc for the tests.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=${1:?usage: see the top of this file} WORK=$2 NAMES=$3 LIVE=$4
CPUINFO=${PROC:-/proc}/cpuinfo
if grep -q -E 'AuthenticAMD|HygonGenuine' "$CPUINFO"; then VENDOR=amd; else VENDOR=intel; fi
LINUX=$(sed -n 's/^LINUX=//p' "$REPO/kernel/build.sh")
. "$REPO/kernel/source.sh"
mkdir -p "$WORK/tmp"
export TMPDIR="$WORK/tmp"

python3 "$REPO/install/fit.py" modules "$PROFILE/modules" > "$WORK/modules"
python3 "$REPO/install/fit.py" options "$PROFILE/modules" "$NAMES" > "$WORK/fit.config"
cat "$REPO/install/common.config" "$REPO/install/common-$VENDOR.config" > "$WORK/common.config"
sed 's/^CONFIG_UEVENT_HELPER=y/# CONFIG_UEVENT_HELPER is not set/' "$LIVE" > "$WORK/live.config"
ALSO="$REPO/kernel/base.config $WORK/common.config" MAYBE=$WORK/fit.config \
	sh "$REPO/install/make-config.sh" "$KSRC" "$WORK/modules" "$WORK/drivers.config" "$WORK/live.config"
cat "$WORK/common.config" "$WORK/drivers.config" > "$PROFILE/kernel.config.new"
mv "$PROFILE/kernel.config.new" "$PROFILE/kernel.config"

# The processor's own update goes inside the kernel (kernel/build.sh reads the "ucode" lines).
if [ $VENDOR = intel ]; then
	awk -F: '/^cpu family/ {f=$2} /^model\t/ {m=$2} /^stepping/ {printf "ucode intel-ucode/%02x-%02x-%02x\n", f, m, $2; exit}' "$CPUINFO"
else
	awk -F: '/^cpu family/ {if ($2 + 0 < 21) print "ucode amd-ucode/microcode_amd.bin"; else printf "ucode amd-ucode/microcode_amd_fam%02xh.bin\n", $2; exit}' "$CPUINFO"
fi > "$PROFILE/firmware.list"
echo "options: $VENDOR, $(($(wc -l < "$WORK/modules") - 1)) drivers, $(grep -c '=y$' "$PROFILE/kernel.config") options"
