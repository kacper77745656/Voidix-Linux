#!/bin/sh
# Starts a finished boot file (one that install/build-kernel.sh or an update made) on a virtual PC, with a first program of its own that
# writes down what the kernel says about itself. Finds a kernel that does not start, and protections and settings that got lost: until
# 2026-12-27 the kernels for PCs said "Vulnerable" about Retbleed, and nobody saw it.
#   usage: QEMU=... OVMF=FOLDER GENCPIO=gen_init_cpio sh tests/install/kernel-vm.sh BOOTFILE [PROCESSOR]
# PROCESSOR: how QEMU describes it. The default is one of the maker the kernel is for: AMD Zen 2, or Intel's fourth generation. (The
# emulator lacks what the 6th to the 10th need against Retbleed, IBRS: with these a good kernel says "Vulnerable", too.)
# DEVICES: more devices for the PC, as QEMU names them ("-device rtl8139"); VGA: its graphics card (default "-vga std"). REPORT: a file that
# gets everything the first program wrote (kernel-vm/pc.py reads it). ONLY_REPORT=yes: no checks, for a kernel that is not a finished one.
# KNOWN: errors in the log that come from the emulator (a pattern for grep -E).
# GENCPIO is in the usr folder of every kernel build. About 20 seconds.
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd)
K=${1:?usage: see the top of this file} CPU=${2:-}
T=$(mktemp -d "${TMPDIR:-/var/tmp}/kernel-vm.XXXXXX"); trap 'rm -rf "${T:?}"' EXIT
gcc -static -O2 -Wall -Wextra -o "$T/init" "$R/tests/install/kernel-vm/report.c"
printf 'dir /dev 0755 0 0\nnod /dev/console 0600 0 0 c 5 1\nfile /init %s 0755 0 0\n' "$T/init" > "$T/list"
"$GENCPIO" "$T/list" > "$T/initrd"
start() {
	cp "$OVMF/OVMF_VARS.4m.fd" "$T/vars.fd"; rm -f "$T"/*.img; truncate -s 16M "$T/nvme.img" "$T/sata.img"
	# shellcheck disable=SC2086
	timeout 300 nice "$QEMU" -machine q35 -accel tcg,thread=multi -cpu "$1" -smp 4 -m 1500 -display none ${VGA:--vga std} ${DEVICES:-} -no-reboot -net none \
		-drive if=pflash,format=raw,readonly=on,file="$OVMF/OVMF_CODE.4m.fd" -drive if=pflash,format=raw,file="$T/vars.fd" \
		-kernel "$K" -initrd "$T/initrd" -drive if=none,id=n,format=raw,file="$T/nvme.img" -device nvme,serial=report,drive=n \
		-drive if=none,id=s,format=raw,file="$T/sata.img" -device ide-hd,drive=s > "$T/qemu.log" 2>&1 || :
	cat "$T/nvme.img" "$T/sata.img" | tr -d '\0' > "$T/report"        # (a kernel for a PC without NVMe has no driver for it)
	grep -q '^END' "$T/report"
}
AMD=max,vendor=AuthenticAMD,family=23,model=49,stepping=0 INTEL=max,vendor=GenuineIntel,family=6,model=60,stepping=3
bad=0
check() { t=$1; shift; if "$@"; then echo "ok   $t"; else echo "FAIL $t"; bad=1; fi; }
has() { echo "$1" | grep -q -F "$2"; }
if [ -n "$CPU" ]; then start "$CPU" || :
else
	start "$AMD" || :
	if grep -q "unknown, using generic init" "$T/report"; then             # it is a kernel for the other maker
		start "$INTEL" || :
		sed -i '/^bug spec_store_bypass/d' "$T/report"                 # needs SSBD, which the emulator does not have either
	fi
fi
if ! grep -q '^END' "$T/report"; then tail -3 "$T/qemu.log"; echo "FAIL the kernel does not start"; exit 1; fi
[ -z "${REPORT:-}" ] || cp "$T/report" "$REPORT"
[ -z "${ONLY_REPORT:-}" ] || exit 0
get() { sed -n "s/^$1	//p" "$T/report"; }
echo "ok   the kernel starts: $(get version | cut -d' ' -f3), first program after $(get uptime | cut -d' ' -f1) s"
open=$(sed -n 's/^bug \([^	]*\)	Vulnerable$/\1/p' "$T/report" | tr '\n' ' ')
check "no known fault of the processor is left open${open:+: $open}" [ -z "$open" ]
echo "     retbleed: $(get "bug retbleed")"
check "memory is put together only when somebody asks (kernel/cmdline is in it)" [ "$(get compaction)" = 0 ]
check "Windows games: /dev/ntsync and system calls that are handed to Wine" [ "$(get ntsync) $(get dispatch)" = "yes yes" ]
[ -z "$(get "scheduler nvme0n1")" ] || check "NVMe: no scheduler" has "$(get "scheduler nvme0n1")" "[none]"
[ -z "$(get "scheduler sda")" ] || check "SATA: requests are sorted" has "$(get "scheduler sda")" "[mq-deadline]"
errors=$(sed -n 's/^log	<[0-3]>//p' "$T/report" | grep -v -E "unable to open an initial console${KNOWN:+|$KNOWN}" | head -3 || :)
check "no errors in the kernel's log${errors:+: $errors}" [ -z "$errors" ]
if [ $bad = 0 ]; then echo "kernel-vm: all passed"; else echo "kernel-vm: FAILED"; exit 1; fi
