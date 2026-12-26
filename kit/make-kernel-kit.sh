#!/bin/sh
# The kernel kit of an update: everything but Linux itself that a computer needs to build its own new kernel (install/update-kernel.sh).
#   usage: sh kit/make-kernel-kit.sh OUT.tar.zst
# Inside: repo/ (this repository's install, kernel, image and devices folders, with the kernel's name in kernel/NAME), tools/ (flex, bison,
# bc ... for any PC), firmware/ (the updates of all processors: a computer takes its own) and stick.config (the options of the stick's
# kernel, in which every driver is a module). TOOLS, FIRMWARE and STICK_CONFIG: where the last three are; the defaults are what
# install/make-stick.sh uses. Make one only when the kernel, its settings or its first program (vunlock) changed.
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
OUT=${1:?usage: sh kit/make-kernel-kit.sh OUT.tar.zst}
W=${LIVEWORK:-/var/tmp/live}
TOOLS=${TOOLS:-$W/stick/kit/tools} FIRMWARE=${FIRMWARE:-$W/firmware} STICK_CONFIG=${STICK_CONFIG:-$W/k/.config}
[ -x "$TOOLS/bin/flex" ] && [ -x "$TOOLS/bin/bc" ] || { echo "no tools in $TOOLS"; exit 1; }
[ -d "$FIRMWARE/amd-ucode" ] && [ -d "$FIRMWARE/intel-ucode" ] || { echo "no processor updates in $FIRMWARE"; exit 1; }
sh "$R/install/stick-config.sh" "$STICK_CONFIG" || exit 1
K=$(mktemp -d "${TMPDIR:-/var/tmp}/kernel-kit.XXXXXX"); trap 'rm -rf "${K:?}"' EXIT
chmod 755 "$K"; mkdir -p "$K/repo" "$K/firmware"
for d in install kernel image devices; do
	(cd "$R" && git ls-files -z --cached --others --exclude-standard "$d") | (cd "$R" && tar --null -T - -cf -) | tar -C "$K/repo" -xf -
done
rm -rf "$K/repo/install/recipes"
sh "$R/kernel/name.sh" > "$K/NAME"; mv "$K/NAME" "$K/repo/kernel/NAME"
grep -v -E '^(# )?CONFIG_(CMDLINE|INITRAMFS|EXTRA_FIRMWARE)' "$STICK_CONFIG" > "$K/stick.config"          # those are the stick's own
cp -a "$TOOLS" "$K/tools"
cp -a "$FIRMWARE/amd-ucode" "$FIRMWARE/intel-ucode" "$K/firmware/"
for f in update-kernel.sh cool.sh options.sh fit.py; do [ -s "$K/repo/install/$f" ] || { echo "$f is missing"; exit 1; }; done
tar -C "$K" --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner -cf - repo tools firmware stick.config | zstd -q -19 -T4 -f -o "$OUT"
echo "$OUT: $(($(stat -c %s "$OUT") / 1000000)) MB, kernel $(cat "$K/repo/kernel/NAME")"
