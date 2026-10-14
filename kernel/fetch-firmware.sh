#!/bin/sh
# Download a device's firmware files into $WORK/firmware/DEVICE.
# Usage: kernel/fetch-firmware.sh DEVICE
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
DEST=$WORK/firmware/$1
LF=https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain
REGDB=https://git.kernel.org/pub/scm/linux/kernel/git/wens/wireless-regdb.git/plain
UCODE=https://raw.githubusercontent.com/intel/Intel-Linux-Processor-Microcode-Data-Files/main
mkdir -p "$DEST"
grep -v '^#' "$REPO/devices/$1/firmware.list" | while read -r src path; do
	[ -n "$src" ] || continue
	case $src in lf) url=$LF/$path;; regdb) url=$REGDB/$path;; ucode) url=$UCODE/$path;; *) echo "unknown source $src"; exit 1;; esac
	mkdir -p "$DEST/$(dirname "$path")"
	curl -sSfL -o "$DEST/$path" "$url"
	echo "$(sha256sum "$DEST/$path" | cut -c1-64)  $path"
done > "$DEST.sha256"
# iwlwifi asks for its firmware by the short name in the top folder.
for f in "$DEST"/intel/iwlwifi/*.ucode; do ln -sfn "intel/iwlwifi/$(basename "$f")" "$DEST/$(basename "$f")"; done
cat "$DEST.sha256"
