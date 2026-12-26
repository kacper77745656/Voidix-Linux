#!/bin/sh
# Test of install/make-config.sh with a made-up lsmod (no reboot, no hardware). The fragment, built the way the installer
# builds it (allnoconfig + kernel/base.config + the sets for every PC and for Intel + the fragment, by the kernel's own tools), must give every
# requested option; the drivers listed must come out built in, with what they depend on; the drivers not listed must not;
# a name that is no driver must change nothing; COMPILE_TEST must stay off.
#   usage: PATH=...flex... sh tests/install/make-config.sh KERNEL-SOURCE
R=$(cd "$(dirname "$0")/../.." && pwd)
KSRC=${1:?usage: sh tests/install/make-config.sh KERNEL-SOURCE}
T=$(mktemp -d "${TMPDIR:-/var/tmp}/mc-test.XXXXXX"); trap 'rm -rf "$T"' EXIT
printf 'Module Size Used by\nxe 1 0\niwlwifi 1 0\niwlmvm 1 0\nnvme 1 0\nsnd_hda_intel 1 0\nxhci_pci 1 0\ni2c_hid_acpi 1 0\nintel_pmc_core 1 0\nnot_a_driver 1 0\n' > "$T/lsmod"
fail=0
ALSO="$R/kernel/base.config $R/install/common.config $R/install/common-intel.config" sh "$R/install/make-config.sh" "$KSRC" "$T/lsmod" "$T/frag" || exit 1
{ cat "$R/install/common.config" "$R/install/common-intel.config" "$T/frag"; echo "CONFIG_NR_CPUS=8"; } > "$T/kc"
cat "$R/kernel/base.config" "$T/kc" > "$T/all"
mkdir "$T/o"
make -C "$KSRC" O="$T/o" KCONFIG_ALLCONFIG="$T/all" allnoconfig </dev/null >"$T/log" 2>&1 || { tail -5 "$T/log"; exit 1; }
if python3 "$R/kernel/check-config.py" "$T/o/.config" "$R/kernel/base.config" "$T/kc" > "$T/check"; then
	echo "ok   every requested option is as requested ($(head -1 "$T/check" | cut -d, -f1))"
else echo "FAIL some options are not as requested:"; sed -n '2,10p' "$T/check"; fail=1; fi
on() { grep -q "^CONFIG_$1=y\$" "$T/o/.config"; }
for o in DRM_XE IWLWIFI IWLMVM BLK_DEV_NVME SND_HDA_INTEL USB_XHCI_PCI I2C_HID_ACPI INTEL_PMC_CORE DRM_TTM CFG80211 WLAN WIRELESS; do
	if on "$o"; then echo "ok   $o is built in"; else echo "FAIL $o is not built in"; fail=1; fi
done
for o in DRM_NOUVEAU DRM_AMDGPU DRM_RADEON BT_HCIBTUSB COMPILE_TEST; do
	if on "$o"; then echo "FAIL $o is on but was not asked for"; fail=1; else echo "ok   $o is off"; fi
done
[ "$(grep -c '=y$' "$T/frag")" -lt 400 ] && echo "ok   the fragment is small ($(grep -c '=y$' "$T/frag") options)" || { echo "FAIL the fragment is large"; fail=1; }
[ $fail = 0 ] && echo "all passed" || echo "FAILED"
exit $fail
