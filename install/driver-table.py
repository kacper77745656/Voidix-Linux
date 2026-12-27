#!/usr/bin/env python3
"""The table from which an installed PC finds out what a new part needs (core/update/parts.py): which driver belongs to which device,
which firmware that driver loads, and where the firmware is. An installed Voidix has only the drivers of its own parts, so it cannot
know this by itself. kit/make-drivers.sh makes the table with every kernel kit, from the stick's kernel, which has every driver.

usage: driver-table.py MODULES-FOLDER KERNEL-SOURCE FIRMWARE-PACKAGES > drivers.tab
MODULES-FOLDER     lib/modules/VERSION of the stick; KERNEL-SOURCE linux-VERSION, for the names of the graphics chips
FIRMWARE-PACKAGES  install/firmware-packages

Lines, with tabs:  kernel VERSION
                   module NAME KIND ALSO,...           KIND: graphics network sound storage other; ALSO: drivers that come with it
                   alias NAME PATTERN                  a device's modalias (pci, hdaudio, usb: only network, cpu: only its thermometer)
                   firmware NAME FILE...               what the driver and its helpers may load; * in it is any text
                   chip DRIVER KEY PREFIX...           amdgpu: the card's device number; nouveau: the chip's own number. Only files that
                                                       start with one of these are for it
                   package SIZE SHA256 URL PREFIX...   where the firmware files that start with PREFIX come from"""
import functools, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fit import NO_USE

KINDS = [("drivers/gpu/drm/", "graphics"), ("drivers/net/", "network"), ("sound/", "sound"), ("drivers/ata/", "storage"),
         ("drivers/nvme/", "storage"), ("drivers/scsi/", "storage"), ("drivers/mmc/", "storage"), ("drivers/message/", "storage")]
# Drivers that the kernel asks for by name only when the first one runs, so nothing lists them. (hardware.py sees them at work.)
ALSO = {"iwlwifi": ["iwlmld", "iwlmvm", "iwldvm"]}
# The names of AMD's chips in the driver's list and in its firmware, where they differ. (Newer cards have version numbers.)
AMD = {"RAVEN": ["raven", "picasso", "raven2"], "RENOIR": ["renoir", "green_sardine"], "TAHITI": ["tahiti", "si58"],
       "PITCAIRN": ["pitcairn", "si58"], "VERDE": ["verde", "si58"], "OLAND": ["oland", "si58", "banks"], "HAINAN": ["hainan", "si58", "banks"]}


def read(path):
    with open(path, errors="replace") as f:
        return f.read()


@functools.lru_cache(None)
def firmware(path):
    """What a driver says it may load: the texts "firmware=FILE", which end with a zero byte."""
    with open(path, "rb") as f:
        data = f.read()
    return [p[9:].decode() for p in data.split(b"\0") if p.startswith(b"firmware=")]


def main(folder, source, packages):
    files, needs, also = {}, {}, {}
    for line in read(folder + "/modules.dep").splitlines():
        path, _, rest = line.partition(":")
        name = lambda p: re.sub(r"\.ko(\.\w+)?$", "", os.path.basename(p)).replace("-", "_")
        files[name(path)] = path
        needs[name(path)] = [name(p) for p in rest.split()]
    for line in read(folder + "/modules.softdep").splitlines():
        m = re.match(r"softdep (\S+) (.*)", line)
        if m:
            also[m[1].replace("-", "_")] = [w.replace("-", "_") for w in m[2].split() if not w.endswith(":")]
    for k, v in ALSO.items():
        also[k] = also.get(k, []) + v

    kind = lambda n: next((k for p, k in KINDS if files[n].startswith("kernel/" + p)), "other")
    aliases = []
    for line in read(folder + "/modules.alias").splitlines():
        f = line.split()
        if len(f) != 3 or f[0] != "alias":
            continue
        pattern, n = f[1], f[2].replace("-", "_")
        if n not in files or n in NO_USE:
            continue
        bus = pattern.split(":")[0]
        if bus in ("pci", "hdaudio") or bus == "usb" and kind(n) == "network" or bus == "cpu" and n == "coretemp":
            aliases.append((n, pattern))
    wanted = {n for n, _ in aliases}
    for n in list(wanted):
        wanted |= {a for a in also.get(n, []) if a in files}

    print("kernel\t" + os.path.basename(source).removeprefix("linux-"))
    for n in sorted(wanted):
        print("module\t%s\t%s\t%s" % (n, kind(n), ",".join(a for a in also.get(n, []) if a in files and a not in NO_USE) or "-"))
    for n, p in sorted(aliases):
        print("alias\t%s\t%s" % (n, p))
    for n in sorted(wanted):
        fw = set()
        for m in [n] + needs[n] + [a for a in also.get(n, []) if a in files]:
            fw.update(firmware(os.path.join(folder, files[m])))
        fw -= {"regulatory.db", "regulatory.db.p7s"}                    # every PC has these
        if fw:
            print("firmware\t%s\t%s" % (n, "\t".join(sorted(fw))))

    count = [0, 0]
    for dev, chip in re.findall(r"\{\s*(?:PCI_DEVICE\()?0x1002,\s*0x([0-9A-Fa-f]{4})\b[^}]*?CHIP_(\w+)", read(source + "/drivers/gpu/drm/amd/amdgpu/amdgpu_drv.c")):
        if chip != "IP_DISCOVERY":
            print("chip\tamdgpu\t%s\t%s" % (dev.lower(), "\t".join("amdgpu/%s_" % c for c in AMD.get(chip, [chip.lower()]))))
            count[0] += 1
    base = read(source + "/drivers/gpu/drm/nouveau/nvkm/engine/device/base.c")
    names = dict(re.findall(r"^(nv\w+_chipset) = \{\s*\.name = \"([^\"/]+)", base, re.M))
    for num, var in re.findall(r"case 0x([0-9a-f]+): device->chip = &(nv\w+_chipset);", base):
        print("chip\tnouveau\t%s\tnvidia/%s/" % (num, names[var].lower()))
        count[1] += 1
    if count[0] < 100 or count[1] < 50:
        sys.exit("the names of the graphics chips were not found in %s: %d AMD, %d NVIDIA" % (source, *count))
    for line in read(packages).splitlines():
        if line and not line.startswith("#"):
            print("package\t" + "\t".join(line.split()))


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
