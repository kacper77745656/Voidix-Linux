#!/bin/sh
# Build packages for every kind of processor in devices/generic/processors, each in a folder of its own ($OUT/znver2 ...).
#   usage: sh install/build-tuned.sh RECIPE...       (install/build-any.sh with TUNE for each; built ones are skipped)
# The general packages have to be there first (sh install/build-any.sh RECIPE...). About a minute for each kind for Voidix's own programs.
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
grep -v '^#' "$R/devices/generic/processors" | while read -r cpu others; do
	[ -n "$cpu" ] || continue
	echo "==== $cpu ${others:+(also $others)}"
	TUNE=$cpu sh "$R/install/build-any.sh" "$@" < /dev/null
done
