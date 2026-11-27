#!/bin/sh
# Installer part B (maintainer, 2026-11-27): from the drivers the live kernel loaded on this PC to the options its own kernel needs.
#   usage: sh install/make-config.sh KERNEL-SOURCE LSMOD-FILE OUT-FRAGMENT [LIVE-CONFIG]
# KERNEL-SOURCE   the unpacked kernel source (it is not changed; the work goes in a folder of its own)
# LSMOD-FILE      what `lsmod` printed on the live system (the first line may be the header "Module Size Used by")
# OUT-FRAGMENT    written: a kernel config fragment (CONFIG_X=y), to go after kernel/base.config in kernel/build.sh
# LIVE-CONFIG     the .config the live kernel was built from (every driver a module); default: the source's own allmodconfig
# How: the kernel's own `make localyesconfig` turns every module that is not in the list off and the ones in it into
# built-in options (it also follows what they select: the display stack for the GPU, and so on). The fragment is what
# changed from module to built-in. Options that are always built in on the live kernel (processor, power and
# ACPI choices, which are yes/no options, not drivers) do not show up here: those stay in kernel/base.config and the
# device's own kernel.config. Needs make, gcc, flex, bison, perl on PATH; no network, no root; about 10 seconds.
# Second step (2026-11-27, install/parents.py with kconfiglib): the yes/no options those drivers depend on that were
# already on in the live kernel (WIRELESS, WLAN for the Wi-Fi driver) are added, and hidden helper options are left out.
# ALSO: the other fragments the kernel is built from, in build order (default: kernel/base.config; the installer adds
# the vendor set, install/common-intel.config or install/common-amd.config). KCONFIGLIB: a folder holding kconfiglib.py,
# when the python-kconfiglib package is not installed.
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
ALSO=${ALSO:-$REPO/kernel/base.config}
KSRC=$1; LSMOD=$2; OUT=$3; LIVE=$4
[ -d "$KSRC" ] && [ -f "$LSMOD" ] && [ -n "$OUT" ] || { sed -n '2,5p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
KSRC=$(cd "$KSRC" && pwd); LSMOD=$(cd "$(dirname "$LSMOD")" && pwd)/$(basename "$LSMOD")
case $OUT in /*) ;; *) OUT=$(pwd)/$OUT;; esac
W=$(mktemp -d "${TMPDIR:-/var/tmp}/make-config.XXXXXX")
trap 'rm -rf "$W"' EXIT
mkdir "$W/o"
if [ -n "$LIVE" ]; then cp "$LIVE" "$W/o/.config"; make -C "$KSRC" O="$W/o" olddefconfig </dev/null >"$W/log" 2>&1
else make -C "$KSRC" O="$W/o" allmodconfig </dev/null >"$W/log" 2>&1; fi || { tail -5 "$W/log"; exit 1; }
cp "$W/o/.config" "$W/live"
make -C "$KSRC" O="$W/o" LSMOD="$LSMOD" localyesconfig </dev/null >"$W/log" 2>&1 || { tail -5 "$W/log"; exit 1; }
grep -E '^CONFIG_[A-Za-z0-9_]+=m$' "$W/live" | cut -d= -f1 | sort > "$W/was-m"
grep -E '^CONFIG_[A-Za-z0-9_]+=y$' "$W/o/.config" | cut -d= -f1 | sort > "$W/now-y"
comm -12 "$W/was-m" "$W/now-y" | sed 's/$/=y/' > "$W/drivers"
# shellcheck disable=SC2086
PYTHONPATH=${KCONFIGLIB:-}${PYTHONPATH:+:$PYTHONPATH} python3 "$REPO/install/parents.py" "$KSRC" "$W/o/.config" "$W/drivers" "$OUT" $ALSO
echo "make-config: $(grep -c '=y$' "$OUT") options written to $OUT"
