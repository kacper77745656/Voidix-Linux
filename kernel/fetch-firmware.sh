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
SOFBIN=https://github.com/thesofproject/sof-bin/releases/download
# Start from an empty folder so files dropped from the list don't linger.
rm -rf "$DEST" && mkdir -p "$DEST"
grep -v '^#' "$REPO/devices/$1/firmware.list" | while read -r src path from; do
	[ -n "$src" ] || continue
	if [ "$src" = sofbin ]; then
		# The whole sof-bin release, checked against its pinned sha256.
		SOF=$WORK/vx-cache/sof-bin-$path.tar.gz
		[ -s "$SOF" ] || curl -sSfL -o "$SOF" "$SOFBIN/v$path/sof-bin-$path.tar.gz"
		echo "$from  $SOF" | sha256sum -c --quiet >&2
		rm -rf "$DEST.sof" && mkdir -p "$DEST.sof" && tar -C "$DEST.sof" --strip-components=1 -xzf "$SOF"
		continue
	fi
	mkdir -p "$DEST/$(dirname "$path")"
	case $src in
	lf) curl -sSfL -o "$DEST/$path" "$LF/$path";;
	regdb) curl -sSfL -o "$DEST/$path" "$REGDB/$path";;
	ucode) curl -sSfL -o "$DEST/$path" "$UCODE/$path";;
	sof) cp -L "$DEST.sof/$from" "$DEST/$path";;
	*) echo "unknown source $src" >&2; exit 1;;
	esac
	echo "$(sha256sum "$DEST/$path" | cut -c1-64)  $path"
done > "$DEST.sha256"
rm -rf "$DEST.sof"
# iwlwifi asks for its firmware by the short name in the top folder.
for f in "$DEST"/intel/iwlwifi/*.ucode; do ln -sfn "intel/iwlwifi/$(basename "$f")" "$DEST/$(basename "$f")"; done
cat "$DEST.sha256"
