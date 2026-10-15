#!/bin/sh
# Pack a device's downloaded firmware (kernel/fetch-firmware.sh) into a
# reproducible source archive for its firmware recipe, and pin its sha256.
# Usage: kernel/pack-firmware.sh DEVICE VERSION
set -eu
REPO=$(cd "$(dirname "$0")/.." && pwd)
WORK=${WORK:-/home/claude/build}
DEV=$1 VER=$2
NAME=firmware-$DEV-$VER
mkdir -p "$WORK/vx-cache"
tar --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner \
	--exclude=./intel-ucode --transform "s,^\.,$NAME," \
	-C "$WORK/firmware/$DEV" -cf - . | gzip -n9 > "$WORK/vx-cache/$NAME.tar.gz"
sum=$(sha256sum "$WORK/vx-cache/$NAME.tar.gz" | cut -d' ' -f1)
sed -i "s/^sha256 *=.*/sha256      = $sum/" "$REPO/recipes/firmware-$DEV/info"
echo "$sum  $NAME.tar.gz"
