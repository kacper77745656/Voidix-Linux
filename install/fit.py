#!/usr/bin/env python3
"""What the kernel of this PC needs beyond the drivers that the scan saw at work. A driver is loaded only for what is plugged in
while the PC is looked at, and some of the choices for a PC are no drivers at all.

usage: fit.py modules LIST              prints the names of the drivers to build in. LIST: install/hardware.py modules
       fit.py options LIST FIRMWARE     prints the options that fit this PC, as wishes: install/parents.py leaves out what the kernel
                                        does not take. FIRMWARE: a file with the names of the firmware files that this PC loaded
SYS and PROC (environment) name other folders than /sys and /proc for the tests.

Runs on the stick and again on the installed PC for every new kernel (install/options.sh), so a rule that is added here reaches the
PCs that have Voidix already."""
import glob, os, re, sys

SYS, PROC = os.environ.get("SYS", "/sys"), os.environ.get("PROC", "/proc")
# Devices that nothing in Voidix uses: Bluetooth, and the chip that holds the PC's own firmware. LIST names them all the same, so that
# their drivers come with the first kernel after Voidix learned to use them. The TPM's driver stays, although nothing asks the TPM
# anything: it has to be told before the PC sleeps, or some PCs start anew instead of waking up.
NO_USE = {"btusb", "bluetooth", "btintel", "btrtl", "btbcm", "btmtk", "ath3k", "bfusb", "hci_uart", "bnep", "rfcomm",
          "spi_intel", "spi_intel_pci"}
# What may be plugged in later: the driver that shows that the PC has such a port (None: every PC), and the one for what goes in there.
PORTS = [("mmc_core", "mmc_block"),              # a memory card
         ("typec", "typec_displayport"),         # a screen on a USB-C port
         (None, "snd_usb_audio")]                # a USB headset or sound card


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read().strip()
    except OSError:
        return ""


def modules(path):
    """LIST has a line for each driver: NAME SIZE COUNT USED-BY BOUND, with - for none. (Up to m106 without BOUND: then nobody knows
    whether a helper is there for a device of its own, so it stays.)"""
    users, alone = {}, set()
    for line in read(path).splitlines()[1:]:
        f = line.split()
        users[f[0]] = [u for u in f[3].split(",") if u and u != "-"] if len(f) > 3 else []
        if len(f) == 5 and f[4] == "-":
            alone.add(f[0])
    gone = {m for m in users if m in NO_USE}
    more = True
    while more:                                  # and the helpers that only those needed
        more = {m for m in alone - gone if users[m] and gone.issuperset(users[m])}
        gone |= more
    out = [m for m in users if m not in gone]
    for sign, driver in PORTS:
        if (sign is None or sign in out) and driver not in out:
            out.append(driver)
    return out


def acpi(*names):
    """Does the PC's firmware list one of these devices as present?"""
    return any(read(d + "/status") != "0" for n in names for d in glob.glob("%s/bus/acpi/devices/%s:*" % (SYS, n)))


def options(mods, firmware):
    out = []

    def on(*names):
        out.extend("CONFIG_%s=y" % n for n in names)

    battery = any(read(s + "/type") == "Battery" and read(s + "/scope") != "Device" for s in glob.glob(SYS + "/class/power_supply/*"))
    # Room for the processor that may be put in later, or for cores that are switched off in the PC's setup now. Up to 64 cost nothing.
    cpus = len(re.findall(r"^processor\s*:", read(PROC + "/cpuinfo"), re.M))
    out.append("CONFIG_NR_CPUS=%d" % (max(cpus + 63, 64) // 64 * 64))
    # Several level 3 caches (Ryzens of the first three generations with more than 4 cores, later ones with more than 8): the threads of
    # a program stay together on one of them.
    if len({read(c + "/cache/index3/shared_cpu_list") for c in glob.glob(SYS + "/devices/system/cpu/cpu[0-9]*")} - {""}) > 1:
        on("SCHED_CACHE")
    if len(glob.glob(SYS + "/devices/system/node/node[0-9]*")) > 1:          # each part of the processor has memory of its own
        on("NUMA", "X86_64_ACPI_NUMA")
    # The older USB controllers. They are built into the stick's kernel, so no driver of theirs is in the list.
    usb = {read(d + "/class") for d in glob.glob(SYS + "/bus/pci/devices/*")}
    if "0x0c0320" in usb:
        on("USB_EHCI_HCD", "USB_EHCI_PCI", "USB_EHCI_TT_NEWSCHED")
    if "0x0c0310" in usb:
        on("USB_OHCI_HCD", "USB_OHCI_HCD_PCI")
    if "0x0c0300" in usb:
        on("USB_UHCI_HCD")
    # Thunderbolt and USB4: what is plugged in there appears as a PCI device. The ports can sleep only with these. In laptops from
    # before 2019 the controller itself appears only with the first plug, so every laptop gets them.
    if battery or "thunderbolt" in mods:
        on("HOTPLUG_PCI", "HOTPLUG_PCI_PCIE", "HOTPLUG_PCI_ACPI")
    # A graphics card with several screens has more sound outputs than the 32 fixed numbers allow.
    on("SND_DYNAMIC_MINORS")
    if battery and any(m.startswith("snd_hda") for m in mods):
        out.append("CONFIG_SND_HDA_POWER_SAVE_DEFAULT=1")                    # the sound chip sleeps after a second of silence
    if acpi("INT33C[0-6]", "INT343[0-6]", "INTL9C60"):                       # the touchpad's bus in laptops of Intel's 4th and 5th generation
        on("X86_INTEL_LPSS")
    if acpi("AMDI0104"):                                                     # Ryzens with two kinds of cores say which is best for what
        on("AMD_HFI")
    # amdgpu's part for the first GCN cards only where such a card loaded its firmware.
    names = read(firmware)
    for part, chips in (("SI", "tahiti|pitcairn|verde|oland|hainan"), ("CIK", "bonaire|hawaii|kaveri|kabini|mullins")):
        if not re.search(r"^(amdgpu|radeon)/(%s)_" % chips, names, re.M):
            out.append("# CONFIG_DRM_AMDGPU_%s is not set" % part)
    return out


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "modules":
        print("\n".join(["Module"] + modules(sys.argv[2])))
    elif len(sys.argv) == 4 and sys.argv[1] == "options":
        print("\n".join(options(modules(sys.argv[2]), sys.argv[3])))
    else:
        sys.exit(__doc__)
