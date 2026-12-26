#!/usr/bin/env python3
"""Installer part A: the options of the kernel on the stick, with every driver an ordinary PC may need as a module.

usage: live-config.py KERNEL-SOURCE BUILD-FOLDER FRAGMENT...
Writes BUILD-FOLDER/.config. The drivers are all options "module or built in" of the folders in TAKE, except the ones SKIP
names. Yes/no options get the kernel's own defaults (`make olddefconfig`), which is what the drivers' authors expect. What a
driver depends on is looked up with install/kconfig.py in the kernel's allmodconfig. Prints the drivers that could not be
turned on; the kernel's tools have the last word.
"""
import os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kconfig

TAKE = """drivers/ata drivers/nvme/host drivers/mmc drivers/ufs drivers/memstick drivers/virtio drivers/block/Kconfig
drivers/net/ethernet/Kconfig drivers/net/ethernet/amd drivers/net/ethernet/aquantia drivers/net/ethernet/atheros
drivers/net/ethernet/broadcom drivers/net/ethernet/dlink drivers/net/ethernet/intel drivers/net/ethernet/marvell
drivers/net/ethernet/micrel drivers/net/ethernet/nvidia drivers/net/ethernet/realtek drivers/net/ethernet/sis
drivers/net/ethernet/via drivers/net/usb drivers/net/phy drivers/net/mdio drivers/net/wireless net/wireless net/mac80211
drivers/gpu/drm/i915 drivers/gpu/drm/xe drivers/gpu/drm/amd drivers/gpu/drm/radeon drivers/gpu/drm/nouveau
drivers/gpu/drm/ast drivers/gpu/drm/mgag200 drivers/gpu/drm/virtio drivers/gpu/drm/qxl drivers/gpu/drm/vmwgfx
drivers/gpu/drm/vboxvideo drivers/gpu/drm/hyperv drivers/gpu/drm/gma500 drivers/gpu/drm/tiny
drivers/hid drivers/input/joystick drivers/input/keyboard drivers/input/mouse drivers/input/touchscreen drivers/input/rmi4
drivers/i2c drivers/platform/x86 drivers/platform/chrome drivers/platform/surface drivers/thunderbolt
drivers/usb/host drivers/usb/storage drivers/usb/typec drivers/usb/roles drivers/usb/misc
drivers/thermal/intel drivers/acpi drivers/char/tpm drivers/char/hw_random drivers/pinctrl/intel drivers/pinctrl/Kconfig
drivers/soundwire drivers/misc/mei drivers/misc/cardreader drivers/power/supply/Kconfig drivers/cpufreq drivers/dma/Kconfig
drivers/dma/dw drivers/crypto/ccp drivers/watchdog/none sound/hda sound/pci sound/usb sound/soc/intel sound/soc/amd
sound/soc/sof sound/soc/sdw_utils sound/x86""".split()
ALSO = """VMD SCSI_VIRTIO HYPERV PCI_HYPERV HYPERV_STORAGE HYPERV_KEYBOARD SENSORS_CORETEMP SENSORS_K10TEMP SPI_AMD
SPI_INTEL_PCI SPI_PXA2XX SPI_DESIGNWARE MFD_INTEL_LPSS_PCI MFD_INTEL_LPSS_ACPI MFD_INTEL_PMC_BXT INTEL_SOC_PMIC
LEDS_CLASS_MULTICOLOR INTEL_IDMA64 GPIO_AMDPT GPIO_AMD_FCH AMD_PMC AMD_PMF AMD_HSMP INTEL_VSEC INTEL_PMT_TELEMETRY
DRM_BOCHS SND_SOC_CS35L41_SPI SND_SOC_CS35L41_I2C SERIAL_MULTI_INSTANTIATE USB_XHCI_PCI_RENESAS USB_ACM""".split()
SKIP = re.compile(r"TEST|DEBUG|SELFTEST|KUNIT|_SIMULATOR|HWSIM|EXAMPLE|^MMC_BLOCK_MINORS|^ATA_OVER|^BLK_DEV_(DRBD|RBD|NBD|FD|NULL)|"
                  r"^XEN|^N_HDLC|^RTL8180_X|^USB_(GADGET|FUNCTIONFS)|^I2C_STUB|^I2C_SLAVE|^WIFI_BT|^ZRAM|^DRM_GUD|^DRM_CIRRUS|"
                  r"^SCSI_UFS_(HISI|MEDIATEK|QCOM|EXYNOS)|^HID_BPF|^USB_YUREX|^USB_SISUSB|^ACPI_APEI|^IPMI|^ACPI_IPMI|^EFI_CUSTOM")
ksrc, out, frags = sys.argv[1], sys.argv[2], sys.argv[3:]
os.makedirs(out, exist_ok=True)


def run(target, config=None, allconfig=None, folder=out):
    os.makedirs(folder, exist_ok=True)
    if config is not None:
        open(os.path.join(folder, ".config"), "w").write(config)
    cmd = ["make", "-C", ksrc, "O=" + folder] + (["KCONFIG_ALLCONFIG=" + allconfig] if allconfig else []) + [target]
    r = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode:
        sys.exit("live-config: make %s failed:\n%s" % (target, r.stdout.decode(errors="replace")[-1500:]))
    return kconfig.read_config(os.path.join(folder, ".config"))


kc = kconfig.Kconfig(ksrc)
text = "\n".join(open(f).read() for f in frags) + "\n"
fixed = set(re.findall(r"^(?:# )?CONFIG_(\w+)(?:=| is not set)", text, re.M))
off = os.path.join(out, "no-compile-test")
open(off, "w").write("# CONFIG_COMPILE_TEST is not set\n# CONFIG_PREEMPT_RT is not set\n# CONFIG_WERROR is not set\n")
ref = run("allmodconfig", allconfig=off, folder=os.path.join(out, "allmod"))


def taken(s):
    if s.type != "tristate" or not s.has_prompt() or s.name in fixed or SKIP.search(s.name) or ref.get(s.name) not in ("m", "y"):
        return False
    return s.name in ALSO or any(n.where.split(":")[0] == t or n.where.startswith(t + "/") for n in s.nodes for t in TAKE)


wish = sorted(n for n, s in kc.syms.items() if taken(s))
extra = {}


def needed(expr, cur, seen):
    if expr is None or kconfig.tri(expr, cur) > 0:
        return
    if expr[0] == "sym":
        name = expr[1]
        if name in seen or name not in kc.syms or name in fixed or ref.get(name, "n") not in ("y", "m"):
            return
        seen.add(name)
        s = kc.syms[name]
        if s.has_prompt():
            extra[name] = ref[name]
        else:
            for sel, cond in sorted(s.selected_by, key=lambda x: x[0]):
                if ref.get(sel, "n") in ("y", "m") and (cond is None or kconfig.tri(cond, ref) > 0):
                    needed(("sym", sel), cur, seen)
                    break
        for n in s.nodes:
            needed(n.dep(), cur, seen)
    elif expr[0] == "and":
        needed(expr[1], cur, seen)
        needed(expr[2], cur, seen)
    elif expr[0] == "or":
        for b in (expr[1], expr[2]):
            if kconfig.tri(b, ref) > 0:
                needed(b, cur, seen)
                return


missing = wish
for _ in range(8):
    cfg = text + "".join("CONFIG_%s=m\n" % n for n in wish) + "".join("CONFIG_%s=%s\n" % kv for kv in sorted(extra.items()))
    cur = run("olddefconfig", config=cfg)
    missing = [n for n in wish if cur.get(n, "n") == "n"]
    before = len(extra)
    for n in missing:
        for node in kc.syms[n].nodes:
            if kconfig.tri(node.dep() or ("const", "y"), ref) > 0:
                needed(node.dep(), cur, set())
    if len(extra) == before:
        break
print("live-config: %d drivers wanted, %d not on, %d options added for them; %d modules, %d built in" % (
    len(wish), len(missing), len(extra), sum(v == "m" for v in cur.values()), sum(v == "y" for v in cur.values())))
print("not on:", " ".join(missing))
