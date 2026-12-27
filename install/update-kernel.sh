#!/bin/sh
# The kernel of an update: builds it on this PC from what the installer kept in /var/lib/voidix/pc. Comes with every new kernel, in the
# kernel kit (kit/make-kernel-kit.sh); vupdate starts it and puts the result on the boot partition. Changes nothing itself.
#   usage: sh KIT/repo/install/update-kernel.sh WORK VUNLOCK KERNEL-SOURCE NAME FROM TO      result: WORK/out/BOOTX64.EFI
# Prints on descriptor 3 what vupdate shows: progress PERCENT (FROM to TO), heat DEGREES [paused], failed TEXT.
# Which options it gets is worked out afresh from the drivers that the installer saw at work (install/options.sh), so what Voidix has
# learned since then reaches this PC too.
# VUPDATE_PC: the record to build for, when it is not the PC's own: vupdate made one for the parts that the PC has now. Its folder firmware/
# has what the new ones need. VUPDATE_NEW_PARTS=yes: the old options are no way out then, because they have no drivers for these parts.
# The kernel is for the disk and the boot partition of the running system. NAME is on its command line (voidix.kernel=), so that vupdate
# can tell after the restart whether it is this one that runs.
set -u
export LC_ALL=C PATH="${VUPDATE_PATH:-/usr/bin}"
umask 022
W=${1:?usage: see the top of this file} VUNLOCK=$2 SOURCE=$3 NAME=$4 FROM=$5 TO=$6
KIT=$(cd "$(dirname "$0")/../.." && pwd)
R=${VUPDATE_ROOT:-}
SYS=${SYS:-/sys} PC=${VUPDATE_PC:-$R/var/lib/voidix/pc} CMDLINE=${CMDLINE:-$(cat /proc/cmdline)}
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

[ -s "$PC/modules" ] || [ -s "$PC/kernel.config" ] || die "This computer has no record of its hardware, so no kernel can be built for it."
UUID=$(arg voidix.disk) ESPID=$(arg voidix.esp)
[ -n "$UUID" ] && [ -n "$ESPID" ] || die "This Voidix was not started from its own disk."
PROFILE=$W/profile/thispc FW=$W/firmware/thispc
mkdir -p "$PROFILE" "$FW" "$W/out" "$W/sources" "$W/tmp"
find "$PC" -maxdepth 1 -type f -exec cp {} "$PROFILE/" \; || die "The record of this computer's hardware could not be read."
[ -f "$PROFILE/cmdline" ] || die "The record of this computer's hardware is not complete."
grep -v '^voidix\.kernel=' "$PC/cmdline" > "$PROFILE/cmdline"
echo "voidix.kernel=$NAME" >> "$PROFILE/cmdline"
ln -sfn "$SOURCE" "$W/sources/$(sed -n 's/^LINUX=//p' "$KIT/repo/kernel/build.sh").tar.xz"
export TMPDIR="$W/tmp" TOOLS="$KIT/tools"
# Its firmware: the files that the installer kept in the system, those of new parts, and the processor's own update out of the kit.
for f in "$R/usr/lib/firmware" "$PC/firmware"; do
	[ ! -d "$f" ] || cp -a "$f/." "$FW/" || die "The firmware could not be copied. Is the disk full?"
done
(cd "$FW" && find . -type f) | sed 's/^\.\///' > "$W/firmware.names"

fresh() {
	[ -s "$PROFILE/modules" ] && [ -s "$KIT/stick.config" ] || return 1
	PATH=$TOOLS/bin:$PATH CPATH=$TOOLS/include LIBRARY_PATH=$TOOLS/lib LD_LIBRARY_PATH=$TOOLS/lib \
		setsid sh "$KIT/repo/install/options.sh" "$PROFILE" "$W" "$W/firmware.names" "$KIT/stick.config" &
	BUILDER=$!
	wait $BUILDER; rc=$?
	BUILDER=
	return $rc
}
if fresh; then
	grep '=y$' "$PC/kernel.config" 2>/dev/null | sort > "$W/before"
	grep '=y$' "$PROFILE/kernel.config" | sort > "$W/now"
	echo "options that go: $(comm -23 "$W/before" "$W/now" | tr '\n' ' ')"
	echo "options that come: $(comm -13 "$W/before" "$W/now" | tr '\n' ' ')"
elif [ -n "${VUPDATE_NEW_PARTS:-}" ]; then die "The drivers for the new parts could not be worked out. The old kernel stays."
elif [ -s "$PC/kernel.config" ]; then
	echo "the options could not be worked out afresh, so they are the ones from the installation and what every PC gets now"
	vendor=intel; ! grep -q -E 'AuthenticAMD|HygonGenuine' "${PROC:-/proc}/cpuinfo" || vendor=amd
	cat "$PC/kernel.config" "$KIT/repo/install/common.config" "$KIT/repo/install/common-$vendor.config" > "$PROFILE/kernel.config"
	cp "$PC/firmware.list" "$PROFILE/firmware.list"
else die "The options of the new kernel could not be worked out. The old one stays."
fi
sed 's/^ucode //' "$PROFILE/firmware.list" | while read -r u; do
	[ -f "$KIT/firmware/$u" ] || { echo "no update for this processor: $u" >&2; continue; }
	mkdir -p "$FW/$(dirname "$u")"
	cp "$KIT/firmware/$u" "$FW/$u" && echo "ucode $u"
done > "$PROFILE/firmware.list.new"
mv "$PROFILE/firmware.list.new" "$PROFILE/firmware.list"
FROM=$((FROM + 3)); progress "$FROM"
build_cool "$FROM" "$TO" "$VUNLOCK" "$UUID" "$ESPID" || { tail -40 "$W/out/kernel-build.log"; die "The new kernel could not be built. The old one stays."; }
firmware_inside || die "The new kernel lacks firmware that this computer needs. The old one stays."
progress "$TO"
