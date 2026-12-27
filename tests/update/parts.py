#!/usr/bin/env python3
"""core/update/parts.py on made-up PCs whose parts were changed: what counts as new, which drivers and which firmware come, what goes.
usage: tests/update/parts.py drivers.tab [FOLDER with the packages of install/firmware-packages]      about 10 seconds with the packages
drivers.tab: python3 install/driver-table.py ... (kit/make-drivers.sh makes it, too)"""
import os, shutil, struct, subprocess, sys, tempfile
R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TABLE, PACKAGES = os.path.abspath(sys.argv[1]), sys.argv[2] if len(sys.argv) > 2 else None
T = tempfile.mkdtemp(prefix="parts-", dir="/var/tmp")
bad = 0

R3600 = ("AuthenticAMD", 23, 113, 0, "AMD Ryzen 5 3600 6-Core Processor")
# DEVICE CLASS DRIVER (- none): a board with a B450 chipset, as parts.py sees it
BOARD = ["1022:1480 060000 -", "1022:43d5 0c0330 xhci_hcd", "1022:43c8 010601 ahci", "144d:a808 010802 nvme", "8086:2723 028000 iwlwifi",
         "10ec:8168 020000 r8169", "1022:1487 040300 snd_hda_intel", "1022:790b 0c0500 piix4_smbus"]
NAVI, NAVI_HDMI = "1002:731f 030000 amdgpu", "1002:ab38 040300 snd_hda_intel"
CODECS = ["10EC0892 snd_hda_codec_alc662", "1002AA01 snd_hda_codec_atihdmi"]
MODULES = """Module                  Size  Used by, bound to a device
ahci 1 0 - bound
amdgpu 1 0 - bound
i2c_piix4 1 0 - bound
iwlwifi 1 1 iwlmvm bound
iwlmvm 1 0 - -
k10temp 1 0 - bound
libahci 1 1 ahci -
nvme 1 0 - bound
r8169 1 0 - bound
realtek 1 0 - bound
snd_hda_codec_alc662 1 0 - bound
snd_hda_codec_atihdmi 1 0 - bound
snd_hda_intel 1 0 - bound
drm_suballoc_helper 1 1 amdgpu -
drm_ttm_helper 1 1 amdgpu -
"""


def pc(name, pci, codecs=CODECS, cpu=R3600, usb=(), boot0=None, wifi_works=True):
    s = "%s/%s" % (T, name)
    shutil.rmtree(s, ignore_errors=True)
    for i, line in enumerate(pci):
        dev, cls, drv = line.split()
        v, d = dev.split(":")
        f = "%s/sys/bus/pci/devices/0000:%02x:00.0" % (s, i)
        os.makedirs(f)
        for k, t in (("vendor", "0x" + v), ("device", "0x" + d), ("class", "0x" + cls),
                     ("modalias", "pci:v0000%sd0000%ssv00001043sd00008888bc%ssc%si%s" % (v.upper(), d.upper(), cls[:2], cls[2:4], cls[4:]))):
            open(f + "/" + k, "w").write(t + "\n")
        if drv != "-":
            os.symlink("/x/" + drv, f + "/driver")
            if cls == "028000" and wifi_works:
                os.makedirs(f + "/net/wlan0")
        if boot0 and v == "10de" and cls[:2] == "03":
            open(f + "/resource0", "wb").write(struct.pack("<I", boot0) + bytes(8188))
    for i, line in enumerate(codecs):
        ven, drv = line.split()
        f = "%s/sys/bus/hdaudio/devices/hdaudioC%dD0" % (s, i)
        os.makedirs(f)
        open(f + "/modalias", "w").write("hdaudio:v%sr00100302a02\n" % ven)
        open(f + "/vendor_id", "w").write("0x%s\n" % ven.lower())
        os.symlink("/x/" + drv, f + "/driver")
    for i, (v, d) in enumerate(usb):
        f = "%s/sys/bus/usb/devices/1-%d:1.0" % (s, i)
        os.makedirs(f)
        open(f + "/modalias", "w").write("usb:v%sp%sd0000dc00dsc00dp00icFFiscFFipFFin00\n" % (v, d))
    os.makedirs(s + "/sys/devices/system/cpu"), os.makedirs(s + "/proc")
    intel = cpu[0] == "GenuineIntel"
    open(s + "/sys/devices/system/cpu/modalias", "w").write("cpu:type:x86,ven000%dfam%04Xmod%04X:feature:,0000,0001,00E7,01C0,\n" % (0 if intel else 2, cpu[1], cpu[2]))
    open(s + "/proc/cpuinfo", "w").write("processor\t: 0\nvendor_id\t: %s\ncpu family\t: %d\nmodel\t\t: %d\nmodel name\t: %s\nstepping\t: %d\n\n" % (cpu[0], cpu[1], cpu[2], cpu[4], cpu[3]))
    return s


def parts(s, *args):
    p = subprocess.run([sys.executable, "-I", R + "/core/update/parts.py", *args], env={**os.environ, "SYS": s + "/sys", "PROC": s + "/proc"},
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    return p.returncode, p.stdout, p.stderr


def record(name, s=None, march="znver2", modules=MODULES, unused="", hardware="cpu\tAMD Ryzen 5 3600 6-Core, 12 threads\t\tok\n"):
    r = "%s/%s.pc" % (T, name)
    shutil.rmtree(r, ignore_errors=True)
    os.makedirs(r), os.makedirs(r + ".fw/amdgpu", exist_ok=True)
    open(r + ".fw/amdgpu/navi10_ce.bin", "w").close(), open(r + ".fw/iwlwifi-cc-a0-77.ucode", "w").close()
    open(r + "/modules", "w").write(modules), open(r + "/hardware.txt", "w").write(hardware)
    open(r + "/unused.txt", "w").write("9 modules used, 2 loaded but unused: " + unused)
    if s:
        open(r + "/parts", "w").write(parts(s, "now", march)[1])
    return r


def look(s, r, march="znver2"):
    code, out, err = parts(s, "look", TABLE, r, r + ".fw", march)
    if code:
        return {"error": err.strip()}
    got = {"new": [], "package": []}
    for line in out.splitlines():
        k, _, v = line.partition("\t")
        if k in got:
            got[k].append(v if k == "new" else v.rsplit("/linux-firmware-")[-1].split("-2")[0])
        else:
            got[k] = v
    return got


def fit(s, r, march="znver2", packages=()):
    code, out, err = parts(s, "fit", TABLE, r, r + ".fw", march, r + ".new", *packages)
    if code:
        return None, out + err
    return [l.split()[0] for l in open(r + ".new/modules").read().splitlines()[1:]], out


def ok(what, good, *seen):
    global bad
    print(("ok   " if good else "FAIL ") + what, *([] if good else seen))
    bad += not good


def package(name):
    return [os.path.join(PACKAGES, f) for f in os.listdir(PACKAGES) if f.startswith("linux-firmware-%s-" % name)]


def fw(r):
    return sorted(os.path.relpath(os.path.join(d, f), r + ".new/firmware") for d, _, fs in os.walk(r + ".new/firmware") for f in fs)


try:
    old = pc("old", BOARD + [NAVI, NAVI_HDMI])
    r = record("same", old)
    g = look(old, r)
    ok("the same parts: nothing to do", g["kernel"] == "no" and not g["new"] and not g["package"] and g["graphics"] == "1", g)
    g = look(old, record("m104"))
    ok("a record from before 2026-12-27, the same parts: nothing to do", g["kernel"] == "no" and not g["new"], g)
    ok("a computer without a record is left alone", "error" in look(old, T + "/nothing"))

    # another card of the same maker: the driver is there, its firmware is not
    s = pc("rx6700", BOARD + ["1002:73df 030000 -", NAVI_HDMI])
    for r, name in ((record("rx6700", old), "a newer AMD card needs its firmware"), (record("rx6700b"), "the same with an old record")):
        g = look(s, r)
        ok(name, g["kernel"] == "yes" and g["new"] == ["AMD graphics card"] and g["package"] == ["amdgpu"] and g["graphics"] == "1", g)
    if PACKAGES:
        m, out = fit(s, r, packages=package("amdgpu"))
        new = [f for f in fw(r) if f.startswith("amdgpu/") and "navi10" not in f]
        ok("   only the files of its chip come", len(new) >= 8 and all(f.startswith("amdgpu/navy_flounder_") for f in new) and "amdgpu" in m, new, out)
        ok("   they are unpacked, and nothing else is left there", open(r + ".new/firmware/" + new[0], "rb").read(4) != b"\x28\xb5\x2f\xfd" and all(not f.startswith(".") for f in os.listdir(r + ".new/firmware")))
        s2 = pc("rx6700", BOARD + ["1002:73df 030000 amdgpu", NAVI_HDMI])
        shutil.copytree(r + ".fw", r + ".new.fw")
        g = look(s2, r + ".new")
        ok("   afterwards there is nothing to do", g["kernel"] == "no" and not g["new"], g)
    s = pc("rx7800", BOARD + ["1002:747e 030000 -", NAVI_HDMI])
    r = record("rx7800", old)
    g = look(s, r)
    ok("a card that has version numbers instead of a name", g["new"] == ["AMD graphics card"] and g["package"] == ["amdgpu"], g)
    if PACKAGES:
        fit(s, r, packages=package("amdgpu"))
        new = [f for f in fw(r) if f.startswith("amdgpu/") and "navi10" not in f]
        ok("   the files with version numbers come", "amdgpu/gc_11_0_3_pfp.bin" in new and not any("polaris" in f or "vega" in f for f in new), len(new))

        s3 = pc("rx6700c", BOARD + ["10de:2484 030000 -", NAVI_HDMI], boot0=0x174000a1)
        shutil.rmtree(r + ".new.new", ignore_errors=True)
        g = fit(s3, r + ".new", packages=package("nvidia"))
        ok("   what came earlier is still there after the next change", any("gc_11_0_3" in f for f in fw(r + ".new")) and any("ga104" in f for f in fw(r + ".new")))

    # right after a start
    r = record("start")
    say = lambda s, march="znver2": parts(s, "start", r, march)
    ok("the first start writes down the parts", say(old)[1] == "" and open(r + "/parts").read() == parts(old, "now", "znver2")[1], say(old))
    s = pc("start2", BOARD + ["10de:2484 030000 -", NAVI_HDMI, "8086:7aa3 0c0500 -"], cpu=("AuthenticAMD", 25, 33, 0, "AMD Ryzen 7 5800X 8-Core Processor"))
    ok("a later one says what is new", say(s, "znver3")[1] == "AMD Ryzen 7 5800X 8-Core\nNVIDIA graphics card\n", say(s, "znver3"))
    r = record("start3")
    ok("a card that was changed before the first one stays new", say(pc("start3", BOARD + ["1002:73df 030000 -", NAVI_HDMI]))[1] == "" and "idle\tpci:v00001002d000073DF" in open(r + "/parts").read() and
       look(T + "/start3", r)["new"] == ["AMD graphics card"], look(T + "/start3", r))

    ok("   but nobody is told at every start", parts(T + "/start3", "start", r, "znver2")[1] == "")

    # AMD's older cards: the new driver asks for every AMD card, but only the ones that the old one does not name are its own
    for dev, name, want in (("68b8", "a Radeon HD 5000 gets the old driver only", {"radeon"}), ("67b1", "a Radeon R9 290 has both", {"radeon", "amdgpu"})):
        s, r = pc("old" + dev, BOARD + ["1002:%s 030000 -" % dev, NAVI_HDMI]), record("old" + dev, old)
        g = look(s, r)
        ok(name, g["new"] == ["AMD graphics card"] and g["package"] == (["radeon"] if len(want) == 1 else g["package"]), g)
        if PACKAGES:
            m, out = fit(s, r, packages=package("amdgpu") + package("radeon"))
            ok("   and its firmware: %.0f MB" % (sum(os.path.getsize(r + ".new/firmware/" + f) for f in fw(r)) / 1e6), {"radeon", "amdgpu"} & set(m) == want and any(f.startswith("radeon/") for f in fw(r)), m, fw(r)[:5], out)

    # a card of another maker
    s = pc("rtx3070", BOARD + ["10de:2484 030000 -", "10de:228b 040300 snd_hda_intel"], ["10EC0892 snd_hda_codec_alc662", "10DE009A snd_hda_codec_generic"], boot0=0x174000a1)
    r = record("rtx3070", old)
    g = look(s, r)
    ok("a card by NVIDIA instead of AMD's", g["new"][0] == "NVIDIA graphics card" and g["package"] == ["nvidia"] and g["graphics"] == "1", g)
    m, out = fit(s, r, packages=package("nvidia") if PACKAGES else ())
    ok("   its driver and that of its sound come, AMD's go", m and {"nouveau", "snd_hda_codec_nvhdmi"} <= set(m) and not {"amdgpu", "snd_hda_codec_atihdmi", "drm_suballoc_helper"} & set(m), m, out)
    ok("   the others stay", {"ahci", "nvme", "iwlwifi", "iwlmvm", "snd_hda_intel", "snd_hda_codec_alc662", "k10temp", "i2c_piix4"} <= set(m), m)
    if PACKAGES:
        new = [f for f in fw(r) if f.startswith("nvidia/")]
        gsp = [f for f in new if "/gsp/gsp-" in f]
        ok("   only its chip's firmware, in the newer version", new and all(f.startswith("nvidia/ga104/") for f in new) and len(gsp) == 1 and "570" in gsp[0], new)
    r = record("rtx3070b")
    g, m = look(s, r), fit(s, r)[0]
    ok("   the same with an old record", "NVIDIA graphics card" in g["new"] and "nouveau" in m and "amdgpu" not in m, g, m)

    # processors
    s = pc("r5800", BOARD + [NAVI, NAVI_HDMI], cpu=("AuthenticAMD", 25, 33, 0, "AMD Ryzen 7 5800X 8-Core Processor"))
    for r, name in ((record("r5800", old), "another processor"), (record("r5800b"), "the same with an old record")):
        g = look(s, r, "znver3")
        ok(name, g["kernel"] == "yes" and g["new"] == ["AMD Ryzen 7 5800X 8-Core"] and not g["package"], g)
    m, _ = fit(s, r, "znver3")
    ok("   no driver comes or goes", m == [l.split()[0] for l in MODULES.splitlines()[1:]], m)
    ok("   the record has the new processor", open(r + ".new/parts").read().startswith("cpu\tznver3\tAuthenticAMD-25-33-0\tAMD Ryzen 7 5800X 8-Core\n"))
    s = pc("r3900", BOARD + [NAVI, NAVI_HDMI], cpu=R3600[:4] + ("AMD Ryzen 9 3900X 12-Core Processor",))
    g = look(s, record("r3900", old))
    ok("one of the same kind with more cores needs no other kernel", g["kernel"] == "no" and not g["new"], g)

    # another board with a processor by Intel: everything changes but the SSD
    s = pc("intel", ["8086:4640 060000 -", "8086:7ae0 0c0330 xhci_hcd", "144d:a808 010802 nvme", "8086:7af0 028000 -", "8086:15f3 020000 -",
                     "8086:7ad0 040300 -", "8086:7aa3 0c0500 -", "8086:4680 030000 -"], [], cpu=("GenuineIntel", 6, 151, 2, "12th Gen Intel(R) Core(TM) i5-12600K"))
    r = record("intel", old)
    g, (m, out) = look(s, r, "alderlake"), fit(s, r, "alderlake")
    ok("a new board, processor and all", g["new"] == ["12th Gen Intel Core i5-12600K", "Intel Wi-Fi card", "Intel sound card", "Intel graphics card"] or
       {"12th Gen Intel Core i5-12600K", "Intel graphics card", "Intel Wi-Fi card"} <= set(g["new"]), g)
    ok("   its drivers come, helpers too", {"i915", "iwlwifi", "igc", "coretemp", "i2c_i801", "snd_hda_intel", "nvme"} <= set(m), m, out)
    ok("   AMD's go", not {"amdgpu", "ahci", "r8169", "snd_hda_codec_atihdmi"} & set(m), m)

    # small things
    s = pc("small", BOARD + [NAVI, NAVI_HDMI, "1022:148a 130000 -", "8086:7aa3 0c0500 -", "8086:15f3 020000 -"])
    g = look(s, record("small", old))
    ok("a bus or a wired network card alone is no reason for a kernel", g["kernel"] == "no" and not g["new"], g)
    s = pc("dongle", BOARD + [NAVI, NAVI_HDMI], usb=[("0BDA", "B812"), ("1234", "5678")])
    r = record("dongle", old)
    g, (m, _) = look(s, r), fit(s, r)
    ok("a Wi-Fi adapter for USB", g["new"] == ["Wi-Fi adapter"] and "rtw88_8822bu" in m and g["package"] == ["realtek"], g, m)
    s = pc("ssd", [l for l in BOARD if "010802" not in l] + ["1987:5012 010802 -", NAVI, NAVI_HDMI])
    r = record("ssd", old, modules=MODULES.replace("nvme 1 0 - bound\n", ""))
    ok("the first fast SSD", look(s, r)["new"] == ["SSD"] and "nvme" in fit(s, r)[0], look(s, r))
    s = pc("unused", BOARD + [NAVI, NAVI_HDMI, "1022:15e2 048000 -"])
    drivers = {l.split("\t")[1] for l in open(TABLE) if l.startswith("alias\t") and "v00001022d000015E2" in l}
    g = look(s, record("unused", unused=" ".join(drivers)))
    ok("a part whose driver did not want it when Voidix was installed", drivers and g["kernel"] == "no", drivers, g)
    s = pc("wifi", [l.replace("8086:2723", "8086:2725") for l in BOARD] + [NAVI, NAVI_HDMI], wifi_works=False)
    r = record("wifi", old)
    g = look(s, r)
    ok("a newer Wi-Fi card with the same driver, without firmware", g["new"] == ["Intel Wi-Fi card"] and g["package"] == ["intel"], g)
    if PACKAGES:
        fit(s, r, packages=package("intel"))
        new = [f for f in fw(r) if "iwlwifi-ty-a0-gf-a0" in f]
        ok("   its firmware is found, also when it is older than the driver's newest", any(f.endswith(".ucode") for f in new) and any(f.endswith(".pnvm") for f in new), fw(r)[:5])
finally:
    shutil.rmtree(T)
print("parts: FAILED %d" % bad if bad else "parts: all passed")
sys.exit(bool(bad))
