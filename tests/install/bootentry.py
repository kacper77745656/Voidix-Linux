#!/usr/bin/env python3
"""core/update/bootentry.py on a made-up folder of UEFI variables. Never touches the PC's own.
usage: bootentry.py [FOLDER]   FOLDER: a copy of real variables; every GPT entry in it that has no extra data is built again
from its own values and must come out the same, byte for byte."""
import os, re, struct, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "core", "update", "bootentry.py")
sys.path.insert(0, os.path.dirname(TOOL))
import bootentry as b
bad = 0


def check(name, got, want):
    global bad
    if got != want:
        bad = 1
        print("FAIL %s\n  got  %r\n  want %r" % (name, got, want))
    else:
        print("ok  ", name)


A, B, C = "11111111-2222-3333-4444-555555555555", "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee", "99999999-8888-7777-6666-555555555555"
# The layout written out by hand from the UEFI specification (load option, hard drive node, file node, end node).
check("load option layout", b.load_option("OS", b.device_path(1, 2048, 2097152, A, "\\")).hex(),
      "01000000" + "3600" + "4f0053000000" + "04012a00" + "01000000" + "0008000000000000" + "0000200000000000" +
      "11111111222233334444555555555555" + "0202" + "04040800" + "5c000000" + "7fff0400")

with tempfile.TemporaryDirectory(dir="/var/tmp") as d:
    v = b.Vars(d)

    def run(*args):
        r = subprocess.run([sys.executable, "-I", TOOL, "--efivars", d, "--part", "1", "--start", "2048", "--size", "2097152",
                            *args], capture_output=True, text=True)
        return r.returncode, r.stdout.strip()

    def order():
        raw = v.read("BootOrder")
        return list(struct.unpack("<%dH" % (len(raw) // 2), raw))

    check("first entry on an empty PC", run("--guid", A), (0, "Boot0000"))
    check("it is in the order", order(), [0])
    os.unlink(v.path("Boot0000"))
    windows = b.load_option("Windows Boot Manager", b.device_path(1, 2048, 204800, B, "\\EFI\\Microsoft\\Boot\\bootmgfw.efi")) + b"extra data"
    v.write("Boot0000", windows)
    v.write("Boot0003", b.load_option("PXE", b"\x03\x0b\x04\x00" + b.END))
    v.write("BootOrder", struct.pack("<2H", 3, 0))
    check("a new entry gets a free number", run("--guid", A), (0, "Boot0001"))
    check("Voidix is first, the others keep their order", order(), [1, 3, 0])
    check("the entry reads back", b.parse(v.read("Boot0001")), ("Voidix", A))
    check("Windows is untouched", v.read("Boot0000"), windows)
    check("again for the same partition: the same entry", run("--guid", A), (0, "Boot0001"))
    check("no second one in the order", order(), [1, 3, 0])
    check("a new install on that disk replaces it", run("--guid", C, "--replaces", A, "--replaces", B), (0, "Boot0001"))
    check("it names the new partition", b.parse(v.read("Boot0001")), ("Voidix", C))
    check("Windows is untouched although its disk was named", v.read("Boot0000"), windows)
    check("Voidix on another disk stays", run("--guid", A), (0, "Boot0002"))
    check("both are in the order", order(), [2, 1, 3, 0])
    nxt = "\\EFI\\voidix\\next.efi"
    before = order()
    code, name = run("--guid", A, "--label", "Voidix (new kernel)", "--loader", nxt, "--once")
    num = int(name[4:], 16)
    check("a trial is not in the order", (code, order()), (0, before))
    check("it starts once", v.read("BootNext"), struct.pack("<H", num))
    check("it has its own file", b.load_option("Voidix (new kernel)", b.device_path(1, 2048, 2097152, A, nxt)), v.read("Boot%04X" % num))
    check("a second trial takes the same entry", run("--guid", A, "--label", "Voidix (new kernel)", "--loader", nxt, "--once"), (0, name))
    check("the previous kernel goes last", (run("--guid", A, "--label", "Voidix (previous kernel)", "--loader", "\\EFI\\voidix\\previous.efi", "--last")[0], order()[:-1]), (0, before))
    check("the trial goes", run("--guid", A, "--label", "Voidix (new kernel)", "--loader", nxt, "--remove")[0], 0)
    check("with its one start", (v.read("BootNext"), v.read("Boot%04X" % num)), (None, None))
    check("the installer's entry is the same again", (run("--guid", A), order()[:len(before)]), ((0, "Boot0002"), before))
    check("the variables are kept without power", open(v.path("Boot0002"), "rb").read()[:4], b"\x07\0\0\0")

if len(sys.argv) > 1:
    n = 0
    real = b.Vars(sys.argv[1])
    for num, data in sorted(real.entries().items()):
        label, guid = b.parse(data)
        if not guid:
            continue
        end = 6 + len(label.encode("utf-16-le")) + 2
        part, start, size = struct.unpack("<IQQ", data[end + 4:end + 24])
        flen = struct.unpack("<H", data[end + 44:end + 46])[0]
        loader = data[end + 46:end + 42 + flen - 2].decode("utf-16-le")
        mine = b.load_option(label, b.device_path(part, start, size, guid, loader))
        check("real entry Boot%04X (%s) comes out the same" % (num, label), data[:len(mine)], mine)
        n += 1
    check("real entries compared", n > 0, True)
print("bootentry: FAILED" if bad else "bootentry: all passed")
sys.exit(bad)
