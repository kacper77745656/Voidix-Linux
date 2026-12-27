#!/bin/sh
# Installer: looks at this PC and makes the profile its kernel is built from (install/build-kernel.sh). Runs on the live system.
#   usage: sh install/scan.sh PROFILE-FOLDER WORK
# PROFILE-FOLDER gets hardware.txt, parts and modules (what the PC has and uses; the installed system keeps them for the next kernels), and
# kernel.config, cmdline and firmware.list, which are made from that (install/options.sh).
# WORK needs sources/linux-VERSION.tar.xz (unpacked here to kernel-src/, as kernel/build.sh wants it) and gets
# firmware/NAME/: the firmware files the kernel loaded here, and the processor's update.
# TOOLS: a folder with bin, include, lib for flex and bc. LIVE_CONFIG: the live kernel's .config (default: /proc/config.gz).
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=${1:?usage: sh install/scan.sh PROFILE-FOLDER WORK} WORK=${2:?usage: sh install/scan.sh PROFILE-FOLDER WORK}
FIRMWARE=${FIRMWARE:-/usr/lib/firmware}
HW="python3 $REPO/install/hardware.py"
mkdir -p "$PROFILE" "$WORK"
if [ -n "${TOOLS:-}" ]; then export PATH=$TOOLS/bin:$PATH CPATH=$TOOLS/include LIBRARY_PATH=$TOOLS/lib LD_LIBRARY_PATH=$TOOLS/lib; fi

$HW check || exit 1
$HW list > "$PROFILE/hardware.txt"
$HW modules "$PROFILE/modules" 2> "$PROFILE/unused.txt"
$HW firmware > "$WORK/firmware.loaded" 2> "$PROFILE/firmware-missing.txt"

# The parts themselves: an update that finds others later knows by this that something was changed (core/update/parts.py).
P=$REPO/install/parts.py; [ -f "$P" ] || P=$REPO/core/update/parts.py
CPU=${CPU:-$(gcc -march=native -Q --help=target 2>/dev/null | sed -n 's/^ *-march= *//p' | tr -d ' \t' | head -1)}
python3 "$P" now "${CPU:--}" > "$PROFILE/parts"

LIVE=${LIVE_CONFIG:-}
if [ -z "$LIVE" ]; then LIVE=$WORK/stick.config; gzip -dc /proc/config.gz > "$LIVE"; fi
sh "$REPO/install/options.sh" "$PROFILE" "$WORK" "$WORK/firmware.loaded" "$LIVE"

# Options for the kernel command line that belong to the hardware: only the laptop has some, for its panel.
: > "$PROFILE/cmdline"
case $(cat "${SYS:-/sys}/class/dmi/id/product_name" 2>/dev/null) in 940XHA*) cat "$REPO/devices/galaxybook5pro/cmdline" > "$PROFILE/cmdline";; esac

# Firmware: exactly the files the kernel loaded since the start, with the links that lead to them, the Wi-Fi rules, and the processor's update.
FW=$WORK/firmware/$(basename "$PROFILE")
rm -rf "$FW"; mkdir -p "$FW"
{ cat "$WORK/firmware.loaded"; echo regulatory.db; echo regulatory.db.p7s; sed -n 's/^ucode //p' "$PROFILE/firmware.list"; } | sort -u | while read -r f; do
	[ -n "$f" ] && [ -e "$FIRMWARE/$f" ] || continue
	mkdir -p "$FW/$(dirname "$f")"
	cp -L "$FIRMWARE/$f" "$FW/$f"            # the file itself, whatever the links in between were called
done
# A processor without an update (very new ones) starts without.
sed 's/^ucode //' "$PROFILE/firmware.list" | while read -r u; do [ ! -f "$FW/$u" ] || echo "ucode $u"; done > "$PROFILE/firmware.list.new"
mv "$PROFILE/firmware.list.new" "$PROFILE/firmware.list"
echo "scan: $(($(wc -l < "$PROFILE/modules") - 1)) drivers in use, $(find "$FW" -type f | wc -l) firmware files"
