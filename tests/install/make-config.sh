#!/bin/sh
# Test of install/make-config.sh with a made-up lsmod (no reboot, no hardware): the options of the listed drivers must come
# out as built-in options, the ones of drivers not listed must not, and a name that is no driver must change nothing.
#   usage: PATH=...flex... sh tests/install/make-config.sh KERNEL-SOURCE
R=$(cd "$(dirname "$0")/../.." && pwd)
KSRC=${1:?usage: sh tests/install/make-config.sh KERNEL-SOURCE}
T=$(mktemp -d "${TMPDIR:-/var/tmp}/mc-test.XXXXXX"); trap 'rm -rf "$T"' EXIT
printf 'Module Size Used by\nxe 1 0\niwlwifi 1 0\nnvme 1 0\nsnd_hda_intel 1 0\nxhci_pci 1 0\ni2c_hid_acpi 1 0\nintel_pmc_core 1 0\nnot_a_driver 1 0\n' > "$T/lsmod"
fail=0
sh "$R/install/make-config.sh" "$KSRC" "$T/lsmod" "$T/frag" || exit 1
for o in DRM_XE IWLWIFI BLK_DEV_NVME SND_HDA_INTEL USB_XHCI_PCI I2C_HID_ACPI INTEL_PMC_CORE DRM_TTM CFG80211; do
	if grep -q "^CONFIG_$o=y\$" "$T/frag"; then echo "ok   $o is built in"; else echo "FAIL $o is not in the fragment"; fail=1; fi
done
for o in DRM_NOUVEAU DRM_AMDGPU BT_HCIBTUSB USB_STORAGE; do
	if grep -q "^CONFIG_$o=y\$" "$T/frag"; then echo "FAIL $o is in the fragment but its driver was not listed"; fail=1; else echo "ok   $o is not built in"; fi
done
[ "$(grep -c '=y$' "$T/frag")" -lt 400 ] && echo "ok   the fragment is small ($(grep -c '=y$' "$T/frag") options)" || { echo "FAIL the fragment is large"; fail=1; }
[ $fail = 0 ] && echo "all passed" || echo "FAILED"
exit $fail
