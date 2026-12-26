#!/usr/bin/env python3
"""install/fit.py on made-up PCs: which drivers go into the kernel, and which options fit the PC. No root, no kernel source, a second.
usage: python3 tests/install/fit.py"""
import os, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "install", "fit.py")
bad = 0


def check(name, got, want):
    global bad
    if got != want:
        bad = 1
        print("FAIL %s\n  got  %r\n  want %r" % (name, got, want))
    else:
        print("ok  ", name)


def pc(folder, cpus=4, l3=1, nodes=1, supplies=(), usb=(), acpi=()):
    """A /sys and a /proc with what the rules look at."""
    def put(path, text):
        path = os.path.join(folder, path)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(text + "\n")
    put("proc/cpuinfo", "\n\n".join("processor\t: %d\nmodel name\t: Made-up processor: 8 cores" % i for i in range(cpus)))
    os.makedirs(folder + "/sys/devices/system/cpu/cpufreq")
    for i in range(cpus):
        if l3:
            part = i * l3 // cpus
            put("sys/devices/system/cpu/cpu%d/cache/index3/shared_cpu_list" % i, "%d-%d" % (part * cpus // l3, (part + 1) * cpus // l3 - 1))
    for i in range(nodes):
        put("sys/devices/system/node/node%d/cpulist" % i, "0")
    for i, (kind, scope) in enumerate(supplies):
        put("sys/class/power_supply/PS%d/type" % i, kind)
        if scope:
            put("sys/class/power_supply/PS%d/scope" % i, scope)
    for i, c in enumerate(usb):
        put("sys/bus/pci/devices/0000:00:%02x.0/class" % i, c)
    for name, status in acpi:
        put("sys/bus/acpi/devices/%s:00/status" % name, status)
    return dict(os.environ, SYS=folder + "/sys", PROC=folder + "/proc")


def run(env, what, mods, names=""):
    with tempfile.TemporaryDirectory() as d:
        with open(d + "/modules", "w") as f:
            f.write("Module                  Size  Used by, bound to a device\n" + "".join(m + "\n" for m in mods))
        with open(d + "/names", "w") as f:
            f.write(names)
        r = subprocess.run([sys.executable, "-I", TOOL, what, d + "/modules"] + ([d + "/names"] if what == "options" else []),
                           env=env, capture_output=True, text=True)
        return r.stdout.split("\n")[:-1] if r.returncode == 0 else r.stderr


NO_OLD_AMD = ["# CONFIG_DRM_AMDGPU_SI is not set", "# CONFIG_DRM_AMDGPU_CIK is not set"]
with tempfile.TemporaryDirectory(dir="/var/tmp") as d:
    # A gaming PC: two groups of three cores with a cache each, wired internet, a wireless mouse that reports its battery.
    env = pc(d + "/a", cpus=12, l3=2, supplies=[("Battery", "Device")], usb=["0x0c0330", "0x030000"])
    mods = ["amdgpu 1 1 - bound", "nvme 1 1 - bound", "r8169 1 0 - bound", "snd_hda_intel 1 0 - bound", "ahci 1 0 - bound", "libahci 1 1 ahci -"]
    check("gaming PC: drivers", run(env, "modules", mods),
          ["Module", "amdgpu", "nvme", "r8169", "snd_hda_intel", "ahci", "libahci", "snd_usb_audio"])
    check("gaming PC: options", run(env, "options", mods, "amdgpu/navi10_mec.bin\n"),
          ["CONFIG_NR_CPUS=64", "CONFIG_SCHED_CACHE=y", "CONFIG_SND_DYNAMIC_MINORS=y"] + NO_OLD_AMD)

    # A new laptop: battery, card reader, USB-C, USB4, Bluetooth that nothing uses yet.
    env = pc(d + "/b", cpus=24, l3=1, supplies=[("Mains", ""), ("Battery", ""), ("Battery", "Device")], usb=["0x0c0330"], acpi=[("AMDI0104", "15")])
    mods = ["amdgpu 1 1 - bound", "mt7921e 1 0 - bound", "typec 1 1 typec_ucsi -", "typec_ucsi 1 0 - bound", "mmc_core 1 1 sdhci -",
            "sdhci 1 1 sdhci_pci -", "sdhci_pci 1 0 - bound", "thunderbolt 1 0 - bound", "snd_hda_codec_alc269 1 0 - bound",
            "btusb 1 0 - bound", "btmtk 1 1 btusb -", "btintel 1 1 btusb -", "bluetooth 1 3 btusb,btmtk,btintel -", "ecdh_generic 1 1 bluetooth -",
            "ecc 1 1 ecdh_generic -", "spi_intel_pci 1 0 - bound", "spi_intel 1 1 spi_intel_pci -", "mtd 1 1 spi_intel bound",
            "tpm_tis 1 0 - bound"]
    got = run(env, "modules", mods)
    check("laptop: drivers", got, ["Module", "amdgpu", "mt7921e", "typec", "typec_ucsi", "mmc_core", "sdhci", "sdhci_pci", "thunderbolt",
                                   "snd_hda_codec_alc269", "mtd", "tpm_tis", "mmc_block", "typec_displayport", "snd_usb_audio"])
    check("laptop: options", run(env, "options", mods),
          ["CONFIG_NR_CPUS=64", "CONFIG_HOTPLUG_PCI=y", "CONFIG_HOTPLUG_PCI_PCIE=y", "CONFIG_HOTPLUG_PCI_ACPI=y", "CONFIG_SND_DYNAMIC_MINORS=y",
           "CONFIG_SND_HDA_POWER_SAVE_DEFAULT=1", "CONFIG_AMD_HFI=y"] + NO_OLD_AMD)

    # An old laptop: the older USB controllers, a touchpad on Intel's own bus, one of the first GCN graphics cards.
    env = pc(d + "/c", cpus=4, supplies=[("Battery", "System")], usb=["0x0c0320", "0x0c0310", "0x0c0300", "0x0c0330"],
             acpi=[("INT33C3", "15"), ("INT33C2", "0"), ("AMDI0104", "0")])
    got = run(env, "options", ["i915 1 0 - bound"], "amdgpu/verde_mc.bin\nregulatory.db\n")
    check("old laptop: options", got,
          ["CONFIG_NR_CPUS=64", "CONFIG_USB_EHCI_HCD=y", "CONFIG_USB_EHCI_PCI=y", "CONFIG_USB_EHCI_TT_NEWSCHED=y", "CONFIG_USB_OHCI_HCD=y",
           "CONFIG_USB_OHCI_HCD_PCI=y", "CONFIG_USB_UHCI_HCD=y", "CONFIG_HOTPLUG_PCI=y", "CONFIG_HOTPLUG_PCI_PCIE=y", "CONFIG_HOTPLUG_PCI_ACPI=y",
           "CONFIG_SND_DYNAMIC_MINORS=y", "CONFIG_X86_INTEL_LPSS=y", "# CONFIG_DRM_AMDGPU_CIK is not set"])
    check("an old card with radeon's files, too", run(env, "options", ["radeon 1 0 - bound"], "radeon/bonaire_mc.bin\n")[-1:], NO_OLD_AMD[:1])

    # A big workstation: more threads than 64, memory in two parts.
    env = pc(d + "/d", cpus=96, l3=12, nodes=2)
    check("workstation: options", run(env, "options", ["amdgpu 1 0 - bound"]),
          ["CONFIG_NR_CPUS=128", "CONFIG_SCHED_CACHE=y", "CONFIG_NUMA=y", "CONFIG_X86_64_ACPI_NUMA=y", "CONFIG_SND_DYNAMIC_MINORS=y"] + NO_OLD_AMD)

    # The list of a PC installed up to m106: four columns, an empty last one, Bluetooth left out already.
    env = pc(d + "/e", l3=0)
    check("list of an older installation", run(env, "modules", ["amdgpu 1 1 ", "ccp 1 0 ", "rng_core 1 1 ccp", "snd_usb_audio 1 0 ", "btusb 1 0 "]),
          ["Module", "amdgpu", "ccp", "rng_core", "snd_usb_audio"])
    check("nothing in /sys", run(dict(env, SYS=d + "/none"), "options", []), ["CONFIG_NR_CPUS=64", "CONFIG_SND_DYNAMIC_MINORS=y"] + NO_OLD_AMD)
sys.exit(bad)
