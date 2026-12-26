#!/bin/sh
# The kernel of an update: builds it on this PC from what the installer kept in /var/lib/voidix/pc. Comes with every new kernel, in the
# kernel kit (kit/make-kernel-kit.sh); vupdate starts it and puts the result on the boot partition. Changes nothing itself.
#   usage: sh KIT/repo/install/update-kernel.sh WORK VUNLOCK KERNEL-SOURCE NAME FROM TO      result: WORK/out/BOOTX64.EFI
# Prints on descriptor 3 what vupdate shows: progress PERCENT (FROM to TO), heat DEGREES [paused], failed TEXT.
# The kernel is for the disk and the boot partition of the running system. NAME is on its command line (voidix.kernel=), so that vupdate
# can tell after the restart whether it is this one that runs.
set -u
export LC_ALL=C PATH="${VUPDATE_PATH:-/usr/bin}"
umask 022
W=${1:?usage: see the top of this file} VUNLOCK=$2 SOURCE=$3 NAME=$4 FROM=$5 TO=$6
KIT=$(cd "$(dirname "$0")/../.." && pwd)
R=${VUPDATE_ROOT:-}
SYS=${SYS:-/sys} PC=$R/var/lib/voidix/pc CMDLINE=${CMDLINE:-$(cat /proc/cmdline)}
tell() { printf '%s\n' "$*" >&3; }
percent=0
progress() { [ "$1" -gt "$percent" ] || return 0; percent=$1; tell "progress $1"; }
. "$KIT/repo/install/cool.sh"
stop() {
	trap '' EXIT INT TERM HUP
	[ -n "$BUILDER" ] && { kill -TERM -- "-$BUILDER"; kill -CONT -- "-$BUILDER"; } 2>/dev/null
	uncalm
}
trap stop EXIT
trap 'exit 1' INT TERM HUP
die() { echo "FAILED: $1"; tell "failed $1"; exit 1; }
arg() { for a in $CMDLINE; do case $a in "$1"=*) echo "${a#*=}";; esac; done; }

[ -s "$PC/kernel.config" ] || die "This computer has no record of its hardware, so no kernel can be built for it."
UUID=$(arg voidix.disk) ESPID=$(arg voidix.esp)
[ -n "$UUID" ] && [ -n "$ESPID" ] || die "This Voidix was not started from its own disk."
PROFILE=$W/profile/thispc FW=$W/firmware/thispc
mkdir -p "$PROFILE" "$FW" "$W/out" "$W/sources" "$W/tmp"
cp "$PC"/* "$PROFILE/" || die "The record of this computer's hardware could not be read."
grep -v '^voidix\.kernel=' "$PC/cmdline" > "$PROFILE/cmdline"
echo "voidix.kernel=$NAME" >> "$PROFILE/cmdline"
# Its firmware: the files that the installer kept in the system, and the processor's own update out of the kit.
[ ! -d "$R/usr/lib/firmware" ] || cp -a "$R/usr/lib/firmware/." "$FW/" || die "The firmware could not be copied. Is the disk full?"
sed -n 's/^ucode //p' "$PROFILE/firmware.list" | while read -r u; do
	mkdir -p "$FW/$(dirname "$u")"
	cp "$KIT/firmware/$u" "$FW/$u" || exit 1
done || die "The kernel kit has no update for this processor."
ln -sfn "$SOURCE" "$W/sources/$(sed -n 's/^LINUX=//p' "$KIT/repo/kernel/build.sh").tar.xz"
export TMPDIR="$W/tmp" TOOLS="$KIT/tools"
build_cool "$FROM" "$TO" "$VUNLOCK" "$UUID" "$ESPID" || { tail -40 "$W/out/kernel-build.log"; die "The new kernel could not be built. The old one stays."; }
firmware_inside || die "The new kernel lacks firmware that this computer needs. The old one stays."
progress "$TO"
