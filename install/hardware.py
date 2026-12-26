#!/usr/bin/env python3
"""The scan on the installer stick: what is in this PC, which drivers it really uses, and the profile its own kernel is
built from.

usage: hardware.py list                    for the Installer app: KIND, NAME, DRIVER, STATE (ok|nodriver), TAB separated
       hardware.py modules [OUT]           the modules this PC uses, in lsmod's format (install/make-config.sh reads it)
       hardware.py firmware                the firmware files the kernel loaded since the start
       hardware.py check                   exits 1 and says why when a graphics card's firmware is not in that list
SYS and PROC (environment) name other folders than /sys and /proc for tests; KMSG a file with the kernel log.

A module is kept when a device is bound to one of its drivers, when it registers no driver at all but was loaded on request
(sound codecs, Wi-Fi modes, ciphers), and when a kept module needs it. Loaded but unused is common: two graphics drivers name
the same chip and only one takes it."""
import glob, os, re, subprocess, sys

SYS, PROC = os.environ.get("SYS", "/sys"), os.environ.get("PROC", "/proc")
IDS = os.environ.get("IDS", "/usr/share/hwdata")
# Only for the stick itself, or a second way to the same thing: never part of an installed kernel.
LIVE_ONLY = {"overlay", "loop"}
# Devices Voidix has no programs for: a driver nobody uses stays out of the installed kernel.
NO_USE = {"btusb", "bluetooth", "btintel", "btrtl", "btbcm", "btmtk", "ath3k", "bfusb", "hci_uart", "bnep", "rfcomm"}


def read(path, default=""):
    try:
        with open(path, errors="replace") as f:
            return f.read().strip()
    except OSError:
        return default


def link(path):
    try:
        return os.path.basename(os.readlink(path))
    except OSError:
        return ""


def modules():
    """name -> (size, [modules that use it])"""
    out = {}
    for line in read(PROC + "/modules").splitlines():
        f = line.split()
        out[f[0]] = (f[1], [u for u in f[3].split(",") if u and u != "-" and not u.startswith("[")])
    return out


def used_modules():
    mods = modules()
    bound, registers = set(), set()
    for d in glob.glob(SYS + "/bus/*/drivers/*"):
        m = link(d + "/module").replace("-", "_")
        if not m:
            continue
        registers.add(m)
        for e in os.scandir(d):
            if e.is_symlink() and e.name != "module":
                bound.add(m)
                break
    # Some drivers are "bound" only through what they registered with another subsystem (a Wi-Fi card's operation mode).
    keep = {m for m in mods if m in bound or m not in registers}
    keep -= LIVE_ONLY | NO_USE
    change = True
    while change:                               # what a kept module needs is kept: "used by" read backwards
        change = False
        for m, (_, users) in mods.items():
            if m not in keep and m not in NO_USE and any(u in keep for u in users):
                keep.add(m)
                change = True
    # A module without a driver of its own that only an unused driver needed goes with it.
    change = True
    while change:
        change = False
        for m in list(keep):
            users = mods[m][1]
            if m not in bound and users and not any(u in keep for u in users):
                keep.discard(m)
                change = True
    return mods, keep


def write_modules(out):
    mods, keep = used_modules()
    print("Module                  Size  Used by", file=out)
    for m in sorted(keep):
        users = [u for u in mods[m][1] if u in keep]
        print("%-22s %8s  %d %s" % (m, mods[m][0], len(users), ",".join(users)), file=out)
    return sorted(keep), sorted(set(mods) - keep)


# What the kernel says (drivers/base/firmware_loader/main.c): "amdgpu 0000:03:00.0: Loading firmware from /lib/firmware/amdgpu/x.bin".
# Until 2026-12-26 this looked for /usr/lib/firmware, found nothing, and the first real PC was installed without its graphics
# firmware. tests/install/firmware-vm.sh asks the stick's real kernel.
LOADED = re.compile(r"(\S+) (\S+): Loading firmware from (?:/usr)?/lib/firmware/(?:updates/)?(\S+)")
ABSENT = re.compile(r"loading (?:/usr)?/lib/firmware/(?!updates/)(\S+) failed for no such file")
# Graphics drivers that never work without firmware. (nouveau does on old cards, i915 on all.)
GRAPHICS = {"amdgpu", "radeon", "xe"}


def firmware():
    """(files loaded, files asked for that are not there, the devices that loaded some)"""
    log = open(os.environ["KMSG"], errors="replace").read() if "KMSG" in os.environ else \
        subprocess.run(["dmesg"], stdout=subprocess.PIPE).stdout.decode(errors="replace")
    lines = LOADED.findall(log)
    got = {f for _, _, f in lines}
    missing = {f for f in ABSENT.findall(log) if not re.match(r"7\.\d+\.\d+", f)} - got
    return got, sorted(missing), {d for _, d, _ in lines}


def bound(kinds):
    """[(device, driver, module)] of the PCI devices whose class starts with one of these"""
    out = []
    for d in glob.glob(SYS + "/bus/pci/devices/*"):
        if read(d + "/class")[2:6].startswith(kinds) and link(d + "/driver"):
            out.append((os.path.basename(d), link(d + "/driver"), link(d + "/driver/module")))
    return out


def declared(loaders):
    """Some Wi-Fi drivers load their firmware only when Wi-Fi is switched on. If a card loaded none yet: every file its driver names."""
    out = set()
    cards = bound(("0280",))
    for n in glob.glob(SYS + "/class/net/*/phy80211"):              # USB ones too
        d = os.path.dirname(n) + "/device"
        cards.append((os.path.basename(os.path.realpath(d)), link(d + "/driver"), link(d + "/driver/module")))
    for dev, _, mod in cards:
        if mod and not any(dev == l or dev.startswith(l + ":") for l in loaders):
            r = subprocess.run(["modinfo", "-F", "firmware", mod], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            out |= set(r.stdout.decode().split())
    return out


def lost(loaders):
    return [(dev, drv) for dev, drv, _ in bound(("03",)) if drv in GRAPHICS and dev not in loaders]


def ids(name):
    """pci.ids / usb.ids: {vendor: name}, {vendor device: name}"""
    vendors, devices, v = {}, {}, None
    try:
        f = open(os.path.join(IDS, name), errors="replace")
    except OSError:
        return vendors, devices
    for line in f:
        if line.startswith("C "):
            break
        m = re.match(r"^([0-9a-f]{4})\s+(.*)", line)
        if m:
            v = m.group(1)
            vendors[v] = m.group(2).strip()
            continue
        m = re.match(r"^\t([0-9a-f]{4})\s+(.*)", line)
        if m and v:
            devices[v + m.group(1)] = m.group(2).strip()
    return vendors, devices


def nice(vendor, device):
    vendor = re.sub(r",? (Inc\.?|Corporation|Co\.,? ?Ltd\.?|Ltd\.?|Semiconductor|Technology Group).*", "", vendor)
    vendor = {"Advanced Micro Devices": "AMD", "Realtek": "Realtek"}.get(vendor, vendor)
    m = re.search(r"\[([^\]]+)\]$", device)
    return ("%s %s" % (vendor, m.group(1) if m else device)).strip()


PCI_KIND = [("0300", "graphics"), ("0302", "graphics"), ("0380", "graphics"), ("0280", "network"), ("0200", "network"),
            ("0401", "sound"), ("0403", "sound"), ("0106", "storage"), ("0108", "storage"), ("0104", "storage"),
            ("0101", "storage"), ("0805", "storage")]


def hardware():
    rows = []
    cpu = read(PROC + "/cpuinfo")
    m = re.search(r"model name\s*:\s*(.*)", cpu)
    n = len(re.findall(r"^processor\s*:", cpu, re.M))
    rows.append(("cpu", "%s, %d threads" % (re.sub(r"\((R|TM)\)|CPU | Processor|\s+@.*", "", m.group(1)).strip() if m else "Processor", n), "", "ok"))
    m = re.search(r"MemTotal:\s*(\d+)", read(PROC + "/meminfo"))
    if m:
        rows.append(("memory", "%d GB" % round(int(m.group(1)) / 1048576 + 0.4), "", "ok"))
    vend, dev = ids("pci.ids")
    for d in sorted(glob.glob(SYS + "/bus/pci/devices/*")):
        cls = read(d + "/class")[2:6]
        kind = next((k for c, k in PCI_KIND if cls == c), None)
        if not kind:
            continue
        v, i = read(d + "/vendor")[2:], read(d + "/device")[2:]
        name = nice(vend.get(v, "Vendor " + v), dev.get(v + i, "device " + i))
        drv = link(d + "/driver")
        rows.append((kind, name, drv, "ok" if drv else "nodriver"))
    vend, dev = ids("usb.ids")
    for d in sorted(glob.glob(SYS + "/bus/usb/devices/*")):
        if ":" in os.path.basename(d) or read(d + "/bDeviceClass") == "09" or not os.path.exists(d + "/idVendor"):
            continue
        parts = [p for p in glob.glob(d + "/*:*") if os.path.isdir(p)]
        drv = sorted({link(p + "/driver") for p in parts} - {""})
        classes = {read(p + "/bInterfaceClass") for p in parts}
        v, i = read(d + "/idVendor"), read(d + "/idProduct")
        name = read(d + "/product") or dev.get(v + i, "USB device %s:%s" % (v, i))
        maker = read(d + "/manufacturer") or vend.get(v, "")
        if maker and not name.lower().startswith(maker.lower().split()[0]):
            name = maker + " " + name
        kind = "input" if "03" in classes else "sound" if "01" in classes else "storage" if "08" in classes else \
            "network" if classes & {"02", "0a"} or (classes == {"ff"} and re.search(r"wi-?fi|wlan|802\.11|network|ethernet", name, re.I)) else "other"
        rows.append((kind, name, ",".join(drv), "ok" if drv else "nodriver"))
    for d in sorted(glob.glob(SYS + "/bus/i2c/devices/*") + glob.glob(SYS + "/bus/serio/devices/*")):
        drv, name = link(d + "/driver"), read(d + "/description") or read(d + "/name")
        if drv in ("i2c_hid_acpi", "atkbd", "psmouse"):
            rows.append(("input", {"atkbd": "Keyboard", "psmouse": "Mouse or touchpad"}.get(drv, "Touchpad or touch screen"), drv, "ok"))
    order = ["cpu", "memory", "graphics", "network", "storage", "sound", "input", "other"]
    return sorted(dict.fromkeys(rows), key=lambda r: order.index(r[0]))


if __name__ == "__main__":
    what = sys.argv[1] if len(sys.argv) > 1 else ""
    if what == "list":
        for r in hardware():
            print("\t".join(re.sub(r"[\t\n]", " ", x) for x in r))
    elif what == "modules":
        with (open(sys.argv[2], "w") if len(sys.argv) > 2 else sys.stdout) as out:
            kept, dropped = write_modules(out)
        print("%d modules used, %d loaded but unused: %s" % (len(kept), len(dropped), " ".join(dropped)), file=sys.stderr)
    elif what == "firmware":
        got, missing, loaders = firmware()
        print("\n".join(sorted(got | declared(loaders))))
        print("missing: " + " ".join(missing), file=sys.stderr)
    elif what == "check":
        for dev, drv in lost(firmware()[2]):
            print("The firmware that the graphics card (%s) needs was not found." % drv)
            sys.exit(1)
    else:
        sys.exit(__doc__)
