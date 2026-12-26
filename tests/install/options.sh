#!/bin/sh
# install/options.sh with the kernel's own tools, for three made-up PCs at the same time: a new AMD laptop, an old Intel laptop, and a workstation
# whose record is from an installation up to m106. Every option that comes out has to be accepted by the kernel, as in the build
# (kernel/check-config.py), and what these PCs need has to be on. No root, nothing of this computer is changed. About 80 seconds.
#   usage: PATH=...flex... sh tests/install/options.sh SOURCES KERNEL-SRC STICK-CONFIG
# SOURCES: a folder with linux-VERSION.tar.xz. KERNEL-SRC: the folder kernel-src of an earlier kernel/build.sh (used if it fits, never changed).
# STICK-CONFIG: the options of the stick's kernel (install/live-config.py)
R=$(cd "$(dirname "$0")/../.." && pwd)
SOURCES=${1:?usage: sh tests/install/options.sh SOURCES KERNEL-SRC STICK-CONFIG} SRC=$2 STICK=$3
T=$(mktemp -d "${TMPDIR:-/var/tmp}/options-test.XXXXXX"); trap 'rm -rf "$T"' EXIT
sh "$R/install/stick-config.sh" "$STICK" || exit 1
fail=0
ok() { if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2"; fail=1; fi; }

put() { mkdir -p "$(dirname "$1")"; echo "$2" > "$1"; }
pc() {               # NAME MAKER FAMILY THREADS LEVEL-3-CACHES: the list of drivers on the input
	P=$T/$1; mkdir -p "$P/profile/thispc" "$P/work/sources" "$P/sys" "$P/proc"
	cat > "$P/profile/thispc/modules"
	i=0; while [ $i -lt "$4" ]; do
		printf 'processor\t: %d\nvendor_id\t: %s\ncpu family\t: %s\nmodel\t\t: 60\nstepping\t: 3\n\n' $i "$2" "$3" >> "$P/proc/cpuinfo"
		put "$P/sys/devices/system/cpu/cpu$i/cache/index3/shared_cpu_list" "part $((i * $5 / $4))"
		i=$((i + 1))
	done
	for f in "$SOURCES"/linux-*.tar.xz; do ln -s "$f" "$P/work/sources/"; done
	ln -s "$SRC" "$P/work/kernel-src"          # (kernel/source.sh takes away only this link if the source is another one)
	: > "$P/names"
}
work() {             # NAME: the options, and then what the kernel makes of them, as kernel/build.sh asks
	P=$T/$1
	SYS=$P/sys PROC=$P/proc sh "$R/install/options.sh" "$P/profile/thispc" "$P/work" "$P/names" "$STICK" > "$P/log" 2>&1 || { echo stopped >> "$P/log"; return; }
	mkdir "$P/o"; cat "$R/kernel/base.config" "$P/profile/thispc/kernel.config" > "$P/all"
	make -C "$P/work/kernel-src/$(sed -n 's/^LINUX=//p' "$R/kernel/build.sh")" O="$P/o" KCONFIG_ALLCONFIG="$P/all" allnoconfig < /dev/null > "$P/make.log" 2>&1
	python3 "$R/kernel/check-config.py" "$P/o/.config" "$R/kernel/base.config" "$P/profile/thispc/kernel.config" > "$P/check" 2>&1
	echo $? > "$P/rc"
}
judge() {            # NAME "OPTIONS THAT HAVE TO BE ON" "OPTIONS THAT HAVE TO BE OFF"
	P=$T/$1
	[ "$(cat "$P/rc" 2>/dev/null)" = 0 ]; r=$?; ok $r "$1: the kernel accepts all of it ($(head -1 "$P/check" 2>/dev/null))"
	[ $r = 0 ] || { tail -5 "$P/log"; sed -n 2,9p "$P/check" 2>/dev/null; return; }
	no=; for o in $2; do case $o in *=*) ;; *) o=$o=y;; esac; grep -q -x "CONFIG_$o" "$P/o/.config" || no="$no $o"; done
	ok "${no:+1}${no:-0}" "$1: it has what it needs${no:+, but not$no}" 2>/dev/null
	no=; for o in $3; do ! grep -q -x "CONFIG_$o=y" "$P/o/.config" || no="$no $o"; done
	ok "${no:+1}${no:-0}" "$1: and nothing of what it does not use${no:+, but$no}" 2>/dev/null
	sed -n 's/^parents: left out:/     left out:/p' "$P/log"
}

pc laptop AuthenticAMD 26 24 2 <<E1
Module                  Size  Used by, bound to a device
amdgpu 1 0 - bound
mt7921e 1 0 - bound
nvme 1 0 - bound
snd_hda_intel 1 0 - bound
snd_hda_codec_alc269 1 0 - bound
i2c_hid_acpi 1 0 - bound
hid_multitouch 1 0 - bound
psmouse 1 0 - bound
sdhci_pci 1 0 - bound
sdhci 1 1 sdhci_pci -
mmc_core 1 1 sdhci -
ucsi_acpi 1 0 - bound
typec_ucsi 1 1 ucsi_acpi -
typec 1 1 typec_ucsi -
thunderbolt 1 0 - bound
btusb 1 0 - bound
bluetooth 1 1 btusb -
spi_intel_pci 1 0 - bound
not_a_driver 1 0 - bound
E1
put "$T/laptop/sys/class/power_supply/BAT0/type" Battery
put "$T/laptop/sys/bus/acpi/devices/AMDI0104:00/status" 15
pc old-laptop GenuineIntel 6 4 1 <<E2
Module                  Size  Used by, bound to a device
i915 1 0 - bound
iwlmvm 1 0 - bound
iwlwifi 1 1 iwlmvm bound
brcmfmac 1 0 - bound
e1000e 1 0 - bound
ahci 1 0 - bound
snd_hda_intel 1 0 - bound
psmouse 1 0 - bound
E2
put "$T/old-laptop/sys/class/power_supply/BAT0/type" Battery
put "$T/old-laptop/sys/bus/acpi/devices/INT33C3:00/status" 15
i=0; for c in 0x0c0320 0x0c0310 0x0c0300; do put "$T/old-laptop/sys/bus/pci/devices/$i/class" $c; i=$((i + 1)); done
pc workstation AuthenticAMD 25 96 12 <<E3
Module                  Size  Used by
amdgpu                 1  0 
igc                    1  0 
nvme                   1  0 
snd_hda_intel          1  0 
spi_intel              1  0 
E3
mkdir -p "$T/workstation/sys/devices/system/node/node0" "$T/workstation/sys/devices/system/node/node1"
echo amdgpu/verde_mc.bin > "$T/workstation/names"
for p in laptop old-laptop workstation; do work $p & done; wait

ALWAYS="MITIGATION_RETBLEED EFI_DXE_MEM_ATTRIBUTES SND_USB_AUDIO SND_DYNAMIC_MINORS KEYBOARD_ATKBD USB_STORAGE VMAP_STACK HARDENED_USERCOPY_DEFAULT_ON"
judge laptop "$ALWAYS MITIGATION_SRSO DRM_AMDGPU DRM_AMD_DC DRM_AMDGPU_USERPTR MT7921E WLAN BLK_DEV_NVME I2C_HID_ACPI HID_MULTITOUCH MOUSE_PS2_ELANTECH
	MMC_SDHCI_PCI MMC_BLOCK UCSI_ACPI TYPEC_DP_ALTMODE USB4 HOTPLUG_PCI_PCIE HOTPLUG_PCI_ACPI AMD_HFI SCHED_CACHE SND_HDA_POWER_SAVE_DEFAULT=1 NR_CPUS=64" \
	"BT SPI_INTEL NUMA DRM_AMDGPU_SI DRM_AMDGPU_CIK USB_EHCI_HCD DRM_NOUVEAU CPU_SUP_INTEL COMPILE_TEST"
judge old-laptop "$ALWAYS MITIGATION_IBRS_ENTRY DRM_I915 IWLMVM BRCMFMAC_PCIE E1000E SATA_AHCI X86_INTEL_LPSS USB_EHCI_HCD USB_OHCI_HCD USB_UHCI_HCD HOTPLUG_PCI_ACPI" \
	"MMC TYPEC USB4 BLK_DEV_NVME SCHED_CACHE CPU_SUP_AMD DRM_AMDGPU COMPILE_TEST"
judge workstation "$ALWAYS DRM_AMDGPU_SI IGC NUMA X86_64_ACPI_NUMA SCHED_CACHE NR_CPUS=128 SND_HDA_POWER_SAVE_DEFAULT=0" \
	"SPI_INTEL DRM_AMDGPU_CIK HOTPLUG_PCI WLAN CFG80211 AMD_HFI COMPILE_TEST"
[ $fail = 0 ] && echo "all passed" || echo "FAILED"
exit $fail
