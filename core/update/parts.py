#!/usr/bin/env python3
"""Parts that were put into this PC after its Voidix was made: finds them, and what the kernel needs for them. vupdate runs this when it
looks for updates. An installed Voidix has only the drivers of its own parts, and its record (/var/lib/voidix/pc) says which.

usage: parts.py now CPU                              this PC's parts as they are now: the lines of the record's `parts` file
       parts.py look TABLE RECORD FIRMWARE CPU       what is new and what it needs, lines with tabs:
                                                       new TEXT             a part that Voidix is not fitted to yet, for the person to read
                                                       kernel yes|no        it needs another kernel
                                                       graphics N           graphics cards that have a driver with that kernel
                                                       parts CHECKSUM       this set of parts (one that failed is not tried again)
                                                       package SIZE SHA256 URL    to download for its firmware
       parts.py fit TABLE RECORD FIRMWARE CPU NEW PACKAGE...    writes the record for the PC as it is now into the folder NEW, with the
                                                     firmware of the new parts out of the packages in NEW/firmware
       parts.py start RECORD CPU                     for a PC that just started: writes the record's first `parts` file if there is none,
                                                     otherwise says what is new since then: a line of text for each part
TABLE: install/driver-table.py. RECORD: /var/lib/voidix/pc. FIRMWARE: the system's lib/firmware. CPU: gcc's name for the processor.
SYS and PROC (environment) name other folders than /sys and /proc for the tests.

What counts as missing: a graphics, network, sound or storage part without a driver that the table has one for, or whose driver lacks
its firmware; a sound chip that got only the general driver; another processor. Small helpers (temperatures, buses) are no reason for a
new kernel, but get their drivers with it. What went out of the PC goes out of the kernel with the next one."""
import fnmatch, glob, hashlib, mmap, os, re, shutil, struct, subprocess, sys, tempfile

SYS, PROC = os.environ.get("SYS", "/sys"), os.environ.get("PROC", "/proc")
MAKERS = {"1002": "AMD", "1022": "AMD", "8086": "Intel", "10de": "NVIDIA", "10ec": "Realtek", "14c3": "MediaTek", "168c": "Qualcomm",
          "17cb": "Qualcomm", "14e4": "Broadcom", "1106": "VIA", "14f1": "Conexant", "1013": "Cirrus"}
WHAT = [("03", "graphics card"), ("0280", "Wi-Fi card"), ("04", "sound card"), ("0108", "SSD"), ("01", "disk controller")]


def read(path):
    try:
        with open(path, errors="replace") as f:
            return f.read().strip()
    except OSError:
        return ""


def lines(path):
    return [l.split("\t") for l in read(path).splitlines()]


class Part:
    def __init__(self, folder, bus):
        self.folder, self.bus, self.alias = folder, bus, read(folder + "/modalias")
        self.bound = os.path.islink(folder + "/driver")
        self.klass = read(folder + "/class")[2:] if bus == "pci" else ""
        self.vendor, self.device = read(folder + "/vendor")[2:], read(folder + "/device")[2:]
        if bus == "hdaudio":
            self.vendor = read(folder + "/vendor_id")[2:6]

    def text(self):
        what = {"usb": "Wi-Fi adapter", "hdaudio": "sound chip"}.get(self.bus) or next((t for c, t in WHAT if self.klass.startswith(c)), "")
        return (MAKERS.get(self.vendor, "") + " " + what).strip() if what else ""


def parts():
    out = [Part(d, "pci") for d in sorted(glob.glob(SYS + "/bus/pci/devices/*"))]
    out += [Part(d, "hdaudio") for d in sorted(glob.glob(SYS + "/bus/hdaudio/devices/*"))]
    # Of what is plugged into USB, only Wi-Fi adapters without a driver matter: the table has only those.
    out += [p for p in (Part(d, "usb") for d in sorted(glob.glob(SYS + "/bus/usb/devices/*:*"))) if not p.bound]
    return [p for p in out if p.alias]


def cpu_line(march):
    """gcc's name, the chip's numbers, its name (as hardware.py writes it)"""
    text = read(PROC + "/cpuinfo").split("\n\n")[0]
    get = lambda k: (re.search(r"^%s\s*: *(.*)" % k, text, re.M) or ["", ""])[1]
    name = re.sub(r"\((R|TM)\)|CPU | Processor|\s+@.*", "", get("model name")).strip()
    return [march, "-".join(get(k) for k in ("vendor_id", "cpu family", "model", "stepping")), name]


def now(march):
    return ["cpu\t" + "\t".join(cpu_line(march))] + sorted({"%s\t%s" % (p.bus, p.alias) for p in parts() if p.bus != "usb"})


def new_cpu(record, march):
    """The processor's name, if it is another one than the record's."""
    cpu, was = cpu_line(march), next((f[1:] for f in lines(record + "/parts") if f[0] == "cpu"), None)
    if was is None:                                  # a record from before 2026-12-27: only the name, and how many threads
        old = re.sub(r", \d+ threads$", "", next((f[1] for f in lines(record + "/hardware.txt") if f[0] == "cpu"), ""))
        changed = bool(old) and old != "Processor" and old != cpu[2]
    else:
        changed = was[:2] != cpu[:2]                 # another name alone (more cores of the same kind) changes nothing in the kernel
    return (cpu[2] or "processor") if changed else ""


def start(record, march):
    if not os.path.exists(record + "/parts"):        # a card without a driver may have been changed before this: `look` takes it as new
        if not new_cpu(record, march):
            idle = {p.alias for p in parts() if p.text() and not p.bound}
            with open(record + "/parts.new", "w") as f:
                f.write("\n".join(re.sub("^\\w+", "idle", l) if l.split("\t")[1] in idle else l for l in now(march)) + "\n")
            os.rename(record + "/parts.new", record + "/parts")
        return []
    known = {f[1] for f in lines(record + "/parts") if len(f) == 2}
    new = [new_cpu(record, march)] + [p.text() for p in parts() if p.alias not in known and p.text() and not p.bound]
    return list(dict.fromkeys(filter(None, new)))


class Table:
    def __init__(self, path):
        self.kind, self.also, self.firmware, self.chips, self.packages, self.aliases = {}, {}, {}, {}, [], {}
        for f in lines(path):
            if f[0] == "module":
                self.kind[f[1]], self.also[f[1]] = f[2], [] if f[3] == "-" else f[3].split(",")
            elif f[0] == "alias":                    # by bus, maker and device, so that few patterns are compared for each part
                self.aliases.setdefault(self.key(f[2]), []).append((f[2], f[1]))
            elif f[0] == "firmware":
                self.firmware[f[1]] = f[2:]
            elif f[0] == "chip":
                self.chips.setdefault(f[1], {})[f[2]] = f[3:]
            elif f[0] == "package":
                self.packages.append(f[1:])

    @staticmethod
    def key(alias):
        m = re.match(r"pci:v([0-9A-F]{8}|\*)d([0-9A-F]{8}|\*)|hdaudio:v([0-9A-F]{8})", alias)
        return (alias.partition(":")[0], *(x or "" for x in m.groups())) if m else (alias.partition(":")[0],)

    def drivers(self, alias):
        if alias.startswith("hdaudio:"):             # a01 or a02 at the end: how the chip is reached, not which one it is
            alias = re.sub(r"a0\w$", "a01", alias)
        k = self.key(alias)
        keys = {k, (k[0], k[1], "*", ""), (k[0], "*", "*", "")} if k[0] == "pci" and len(k) > 1 else {k}
        fits = {(q[2:3] != ("*",), n) for q in keys for p, n in self.aliases.get(q, []) if fnmatch.fnmatchcase(alias, p)}
        if "bc03" in alias and any(own for own, _ in fits):
            fits = {f for f in fits if f[0]}         # amdgpu asks for every AMD card, but leaves those that radeon names to radeon
        return sorted({n for _, n in fits})

    def files(self, part, module):
        """The firmware that this driver may ask for with this part: where the chip is known, only its own."""
        names = self.firmware.get(module, [])
        chips = self.chips.get(module)
        if not chips:
            return names
        mine = chips.get(self.chip(part, module))
        if mine:
            return [n for n in names if n.startswith(tuple(mine))]
        if module == "amdgpu":                       # newer than the last one with a name: those have version numbers
            named = tuple(p for c in chips.values() for p in c)
            return [n for n in names if not n.startswith(named)]
        return names

    @staticmethod
    def chip(part, module):
        if module != "nouveau":
            return part.device
        try:                                         # NVIDIA's chips say what they are in their first register
            with open(part.folder + "/resource0", "rb") as f, mmap.mmap(f.fileno(), 4096, prot=mmap.PROT_READ) as m:
                boot = struct.unpack("<I", m[:4])[0]
            return "%x" % ((boot & 0x1ff00000) >> 20) if boot not in (0, 0xffffffff) else ""
        except (OSError, ValueError):
            return ""


class Fit:
    def __init__(self, table, record, firmware, march):
        self.record, self.have_fw = record, firmware
        self.t = t = Table(table)
        self.old = [l.split() for l in read(record + "/modules").splitlines()[1:] if l.strip()]
        if not self.old:
            sys.exit("no record of this PC's drivers in " + record)
        have = {f[0] for f in self.old}
        before = lines(record + "/parts")
        known = {f[1] for f in before if len(f) == 2 and f[0] != "idle"}
        # Loaded once by the Installer's system, but no part used them: no reason to try them again for the same part.
        unused = set(read(record + "/unused.txt").partition("unused:")[2].split())
        self.parts, self.new, self.why, self.files, self.graphics = parts(), {}, [], {}, 0
        helpers = []

        for p in self.parts:
            drivers = t.drivers(p.alias)
            if p.alias in known or not known:
                drivers = [d for d in drivers if d not in unused]
            missing = [d for d in drivers if d not in have]
            fresh = p.alias not in known
            fw = {f for d in drivers for f in t.files(p, d)} if fresh else set()
            lacks = {f for f in fw if not self.there(f)}
            if p.bus == "hdaudio":
                need = bool(missing) and bool(known) and fresh
            elif p.bound:
                need = p.klass.startswith("0280") and bool(lacks) and not glob.glob(p.folder + "/net/*") and not glob.glob(p.folder + "/ieee80211/*")
            else:
                need = bool(missing or lacks)
            if p.klass.startswith("03") and (p.bound or need):
                self.graphics += 1
            if not need:
                continue
            if not p.text():
                helpers += missing
                continue
            for d in missing + [a for d in missing for a in t.also.get(d, [])]:
                if d not in have:
                    self.new[d] = True
            for f in lacks:
                self.files[f] = True
            # A sound controller hides its chip until its driver runs: the drivers for all chips come along.
            if "snd_hda_intel" in missing:
                for n in t.kind:
                    if n.startswith("snd_hda_codec_") and n not in have:
                        self.new[n] = True
            if p.text() not in self.why:
                self.why.append(p.text())

        name = new_cpu(record, march)
        if name:
            self.why.insert(0, name)
            # (not from /sys: a kernel for the other maker's processors does not know this one)
            if re.search(r"^vendor_id\s*: GenuineIntel", read(PROC + "/cpuinfo"), re.M) and "coretemp" in t.kind and "coretemp" not in have:
                self.new["coretemp"] = True
        self.kernel = bool(self.why)
        self.new.update(dict.fromkeys(helpers, True))

        # Drivers of parts that are gone. A part that only is not plugged in now (Thunderbolt) was in the record, so it goes, too, and
        # comes back when it is there while somebody looks for updates. Without a list of the old parts only graphics drivers go.
        there = {d for p in self.parts for d in t.drivers(p.alias)} | set(self.new)
        were = {d for f in before if len(f) == 2 for d in t.drivers(f[1])}
        self.gone = {m for m in have if m in t.kind and m not in there and
                     (m in were and t.kind[m] in ("graphics", "network", "sound", "storage") or t.kind[m] == "graphics")}
        self.gone |= {a for m in self.gone for a in t.also.get(m, []) if a in have and a not in there}
        more = True
        while more:                                  # and the helpers that only those needed (fit.py reads the list the same way)
            more = {f[0] for f in self.old if len(f) == 5 and f[4] == "-" and f[3] != "-" and f[0] not in self.gone
                    and self.gone.issuperset(f[3].split(","))}
            self.gone |= more

    def there(self, name):
        return any(glob.glob(os.path.join(glob.escape(d), name)) for d in (self.have_fw, self.record + "/firmware"))

    def packages(self):
        """The packages for the missing files, by the longest beginning of their names that fits."""
        out = []
        for f in self.files:
            best = max(((len(pre), p) for p in self.t.packages for pre in p[3:] if f.startswith(pre)), default=None)
            if best and best[1] not in out:
                out.append(best[1])
        return [p[:3] for p in out]


def pick(names, folder):
    """{name the driver asks for: the file out of the unpacked packages}. Intel's Wi-Fi drivers name only the newest version that they
    know and take an older one; NVIDIA's comes in two versions, of which the newer one is used."""
    have = {}
    for root, _, found in os.walk(folder, followlinks=True):
        for f in found:
            name = os.path.relpath(os.path.join(root, f), folder)
            have[re.sub(r"\.(zst|xz)$", "", name)] = os.path.join(root, f)
    for n in list(have):
        if n.startswith("intel/iwlwifi/"):
            have.setdefault(n[14:], have[n])
    out = {}
    for n in names:
        m = re.fullmatch(r"(iwlwifi-.*-)c?(\d+)\.ucode", n)
        if n in have:
            out[n] = have[n]
        elif "*" in n:
            out.update({h: have[h] for h in fnmatch.filter(have, n)})
        elif m:
            older = [(int(v[1]), h) for h in have for v in [re.fullmatch(re.escape(m[1]) + r"c?(\d+)\.ucode", h)] if v and int(v[1]) <= int(m[2])]
            if older:
                out[max(older)[1]] = have[max(older)[1]]
    version = lambda n: re.fullmatch(r"(nvidia/\w+/gsp/)\w+-([\d.]+)\.bin", n)
    number = lambda v: [int(x) for x in v.split(".")]
    newest = {}
    for m in filter(None, map(version, out)):
        newest[m[1]] = max(newest.get(m[1], [0]), number(m[2]))
    return {n: p for n, p in out.items() if not version(n) or number(version(n)[2]) == newest[version(n)[1]]}


def unpack(names, packages, firmware):
    os.makedirs(firmware, exist_ok=True)
    work = tempfile.mkdtemp(prefix=".new-", dir=firmware)
    try:
        for p in packages:
            subprocess.run(["tar", "--zstd", "-xf", p, "-C", work, "--no-same-owner", "usr/lib/firmware"], check=True)
        got = pick(names, work + "/usr/lib/firmware")
        for name, path in sorted(got.items()):
            real, to = os.path.realpath(path), os.path.join(firmware, name)
            if not real.startswith(os.path.realpath(work) + "/"):
                continue
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with open(to + ".new", "wb") as out:
                if real.endswith((".zst", ".xz")):
                    subprocess.run(["zstd" if real.endswith(".zst") else "xz", "-dc", real], stdout=out, check=True)
                else:
                    with open(real, "rb") as f:
                        shutil.copyfileobj(f, out)
            os.rename(to + ".new", to)
        print("firmware that comes: %d files, %.1f MB" % (len(got), sum(os.path.getsize(os.path.join(firmware, n)) for n in got) / 1e6))
    finally:
        shutil.rmtree(work, ignore_errors=True)


def write_record(fit, march, new, packages):
    shutil.rmtree(new, ignore_errors=True)
    shutil.copytree(fit.record, new, copy_function=lambda a, b: os.link(a, b) if "/firmware/" in a else shutil.copy2(a, b))
    unpack(fit.files, packages, new + "/firmware")
    head = read(fit.record + "/modules").splitlines()[0]
    keep = [" ".join(f) for f in fit.old if f[0] not in fit.gone]
    with open(new + "/modules", "w") as f:
        f.write("\n".join([head] + keep + ["%s 0 0 - bound" % n for n in fit.new]) + "\n")
    with open(new + "/parts", "w") as f:
        f.write("\n".join(now(march)) + "\n")
    print("drivers that come: %s" % (" ".join(fit.new) or "none"))
    print("drivers that go: %s" % (" ".join(sorted(fit.gone)) or "none"))


if __name__ == "__main__":
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == "now":
        print("\n".join(now(a[1])))
    elif len(a) == 5 and a[0] == "look":
        fit = Fit(*a[1:])
        for w in fit.why:
            print("new\t" + w)
        print("kernel\t" + ("yes" if fit.kernel else "no"))
        print("graphics\t%d" % fit.graphics)
        print("parts\t" + hashlib.sha256("\n".join(now(a[4])).encode()).hexdigest()[:16])
        for p in fit.packages():
            print("package\t" + "\t".join(p))
    elif len(a) >= 6 and a[0] == "fit":
        write_record(Fit(*a[1:5]), a[4], a[5], a[6:])
    elif len(a) == 3 and a[0] == "start":
        for w in start(*a[1:]):
            print(w)
    else:
        sys.exit(__doc__)
