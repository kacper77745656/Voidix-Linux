#!/bin/sh
# Installer part C (maintainer, 2026-11-27): build this PC's kernel and make its boot file, on the PC itself.
#   usage: sh install/build-kernel.sh PROFILE VUNLOCK LUKS-UUID OUT.EFI [ESP-VOLUME-ID]
# PROFILE is a folder made by the installer's earlier parts: kernel.config (the vendor set plus install/make-config.sh's
# fragment, plus CONFIG_NR_CPUS), cmdline (may be empty), firmware.list (may be empty). Its name is the device's name.
# Environment: WORK (default /var/tmp/vinstall): needs sources/linux-7.3.5.tar.xz and firmware/NAME/ (the firmware files
# the scan asked for; may be empty); TOOLS (a folder with bin, include, lib, if the compiler and flex, bison, bc are not
# on the PATH). The kernel is built with the system's own gcc for this PC's own processor (-march=native), with no
# fallback boot file (maintainer decision), so the build must end with every requested option accepted (kernel/check-config.py;
# it stops otherwise) and the file is made only then.
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
PROFILE=${1:?usage: sh install/build-kernel.sh PROFILE VUNLOCK LUKS-UUID OUT.EFI [ESP-VOLUME-ID]}
VUNLOCK=$2 UUID=$3 OUT=$4 ESP=${5:-}
[ -f "$PROFILE/kernel.config" ] && [ -f "$VUNLOCK" ] || { echo "needs PROFILE/kernel.config and the vunlock file"; exit 1; }
for f in cmdline firmware.list; do [ -f "$PROFILE/$f" ] || : > "$PROFILE/$f"; done
case $PROFILE in /*) ;; *) PROFILE=$(pwd)/$PROFILE;; esac
case $OUT in /*) ;; *) OUT=$(pwd)/$OUT;; esac
DEVICE=$(basename "$PROFILE")
export WORK=${WORK:-/var/tmp/vinstall}
export DEVICES=$(dirname "$PROFILE") CROSS= KERNEL_MARCH=-march=native ASYNC=
[ -z "${TOOLS:-}" ] || export TOOLS
mkdir -p "$WORK/firmware/$DEVICE" "$(dirname "$OUT")"
exec sh "$REPO/image/make-boot-file.sh" "$DEVICE" "$UUID" "$VUNLOCK" "$OUT" "$ESP" ""
