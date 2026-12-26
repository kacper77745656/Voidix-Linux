#!/bin/sh
# Installer part B: from the drivers the live kernel loaded on this PC to the options its own kernel needs.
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
# Second step (2026-11-27, install/parents.py with Voidix's own Kconfig reader, install/kconfig.py): the yes/no options those drivers depend on that were
# already on in the live kernel (WIRELESS, WLAN for the Wi-Fi driver) are added, and hidden helper options are left out.
# ALSO: the other fragments the kernel is built from, in build order (default: kernel/base.config; the installer adds
# install/common.config and the maker's set, install/common-intel.config or install/common-amd.config).
# MAYBE: a fragment of wishes (install/fit.py): what the kernel accepts of them comes into OUT-FRAGMENT, the rest is left out.
set -e
REPO=$(cd "$(dirname "$0")/.." && pwd)
ALSO=${ALSO:-$REPO/kernel/base.config}
KSRC=$1; LSMOD=$2; OUT=$3; LIVE=$4
[ -d "$KSRC" ] && [ -f "$LSMOD" ] && [ -n "$OUT" ] || { sed -n '2,5p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
KSRC=$(cd "$KSRC" && pwd); LSMOD=$(cd "$(dirname "$LSMOD")" && pwd)/$(basename "$LSMOD")
case $OUT in /*) ;; *) OUT=$(pwd)/$OUT;; esac
W=$(mktemp -d "${TMPDIR:-/var/tmp}/make-config.XXXXXX")
trap 'wait; rm -rf "$W"' EXIT
mkdir "$W/o" "$W/start"
# Meanwhile: the kernel without any driver. install/parents.py sees from it which parents the drivers miss.
# shellcheck disable=SC2086
cat $ALSO > "$W/start.frag"
make -C "$KSRC" O="$W/start" KCONFIG_ALLCONFIG="$W/start.frag" allnoconfig </dev/null >"$W/start.log" 2>&1 &
version=$(sed -n '1,4s/^\(VERSION\|PATCHLEVEL\|SUBLEVEL\) = //p' "$KSRC/Makefile" | paste -s -d .)
if [ -z "$LIVE" ]; then make -C "$KSRC" O="$W/o" allmodconfig </dev/null >"$W/log" 2>&1
else
	cp "$LIVE" "$W/o/.config"      # (complete already if it is of this very Linux)
	grep -q "^# Linux/x86[^ ]* $version Kernel Configuration" "$LIVE" || make -C "$KSRC" O="$W/o" olddefconfig </dev/null >"$W/log" 2>&1
fi || { tail -5 "$W/log"; exit 1; }
cp "$W/o/.config" "$W/live"
make -C "$KSRC" O="$W/o" LSMOD="$LSMOD" localyesconfig </dev/null >"$W/log" 2>&1 || { tail -5 "$W/log"; exit 1; }
grep -E '^CONFIG_[A-Za-z0-9_]+=m$' "$W/live" | cut -d= -f1 | sort > "$W/was-m"
grep -E '^CONFIG_[A-Za-z0-9_]+=y$' "$W/o/.config" | cut -d= -f1 | sort > "$W/now-y"
comm -12 "$W/was-m" "$W/now-y" | sed 's/$/=y/' > "$W/drivers"
wait
# shellcheck disable=SC2086
START=$W/start/.config python3 "$REPO/install/parents.py" "$KSRC" "$W/o/.config" "$W/drivers" "$OUT" $ALSO
echo "make-config: $(grep -c '=y$' "$OUT") options written to $OUT"
