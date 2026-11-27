#!/bin/sh
# Test of installer part C without a reboot or hardware: makes a profile from a made-up lsmod (install/make-config.sh plus the
# Intel set), builds the kernel and the boot file with install/build-kernel.sh in a folder of its own, and prints the time.
# It checks that the build finishes, the file exists and has a sensible size; it cannot check that the file boots (that is the
# test on maintainer PC).
#   usage: [KCONFIGLIB=folder] sh tests/install/build-kernel.sh KERNEL-SOURCE KERNEL-TARBALL VUNLOCK [TOOLS-FOLDER]
R=$(cd "$(dirname "$0")/../.." && pwd)
KSRC=${1:?usage: sh tests/install/build-kernel.sh KERNEL-SOURCE KERNEL-TARBALL VUNLOCK [TOOLS-FOLDER]}
TAR=$2 VUN=$3 TOOLS_DIR=${4:-}
[ -n "$TOOLS_DIR" ] && { PATH=$TOOLS_DIR/bin:$PATH; export PATH; TOOLS=$TOOLS_DIR; export TOOLS; }
T=$(mktemp -d "${TMPDIR:-/var/tmp}/bk-test.XXXXXX"); trap 'rm -rf "$T"' EXIT
export WORK=$T/work
mkdir -p "$WORK/sources" "$T/profile/testpc"
ln -s "$TAR" "$WORK/sources/linux-7.3.5.tar.xz"
printf 'Module Size Used by\nxe 1 0\niwlwifi 1 0\niwlmvm 1 0\nnvme 1 0\nxhci_pci 1 0\n' > "$T/lsmod"
ALSO="$R/kernel/base.config $R/install/common-intel.config" sh "$R/install/make-config.sh" "$KSRC" "$T/lsmod" "$T/frag" || exit 1
{ cat "$R/install/common-intel.config" "$T/frag"; echo "CONFIG_NR_CPUS=$(nproc)"; } > "$T/profile/testpc/kernel.config"
start=$(date +%s)
sh "$R/install/build-kernel.sh" "$T/profile/testpc" "$VUN" 00000000-0000-0000-0000-000000000000 "$T/out/BOOTX64.EFI" || { echo "FAIL the build stopped"; exit 1; }
secs=$(( $(date +%s) - start ))
size=$(stat -c %s "$T/out/BOOTX64.EFI" 2>/dev/null || echo 0)
[ "$size" -gt 2000000 ] && echo "ok   boot file made: $size bytes in $secs s" || { echo "FAIL boot file missing or too small ($size)"; exit 1; }
echo "all passed"
