#!/usr/bin/env python3
"""Add Voidix to the PC's own boot menu (its UEFI variables), as the first system to start.

usage: bootentry.py --guid PARTUUID --part N --start LBA --size LBA [--label Voidix] [--loader '\\EFI\\BOOT\\BOOTX64.EFI']
                    [--replaces PARTUUID]... [--efivars DIR] [--once | --last | --remove]
  --guid, --part, --start, --size   the boot partition as the partition table has it (LBA: in the disk's own sectors)
  --replaces   boot partitions that were on this disk before: a "Voidix" entry for one of them is removed too
  --once       not in the order: the PC starts it one time, at the next start, and then goes on as before (BootNext)
  --last       at the end of the order: for choosing it by hand
  --remove     takes the entry away
  --efivars    the folder with the variables (tests); by default the kernel's efivarfs, which is mounted if it is not yet

Every other entry stays, after ours in the order. Without an entry most PCs still find the disk, because the boot file has
the standard name; so the installer treats a failure here as a warning. Exits 0, or 1 with a sentence on standard error.
"""
import argparse, fcntl, os, re, struct, subprocess, sys, uuid

EFIVARS = "/sys/firmware/efi/efivars"
GLOBAL = "8be4df61-93ca-11d2-aa0d-00e098032b8c"
ATTRS = struct.pack("<I", 7)                     # kept without power, readable by firmware and by the running system
END = b"\x7f\xff\x04\x00"
FS_IOC_GETFLAGS, FS_IOC_SETFLAGS, FS_IMMUTABLE_FL = 0x80086601, 0x40086602, 0x10


def device_path(part, start, size, guid, loader):
    """HardDrive (a GPT partition) followed by the file on it, as the UEFI specification lays them out."""
    disk = struct.pack("<BBHIQQ", 4, 1, 42, part, start, size) + uuid.UUID(guid).bytes_le + b"\x02\x02"
    name = loader.encode("utf-16-le") + b"\0\0"
    return disk + struct.pack("<BBH", 4, 4, 4 + len(name)) + name + END


def load_option(label, path):
    return struct.pack("<IH", 1, len(path)) + label.encode("utf-16-le") + b"\0\0" + path


def parse(data):
    """The name and the partition GUID (None if it does not start on a GPT partition) of a load option."""
    if len(data) < 8:
        return None, None
    end = 6
    while data[end:end + 2] not in (b"\0\0", b"", data[end:end + 1]):
        end += 2
    label, path = data[6:end].decode("utf-16-le", "replace"), data[end + 2:]
    guid = None
    if len(path) >= 42 and path[0] == 4 and path[1] == 1 and path[41] == 2:
        guid = str(uuid.UUID(bytes_le=path[24:40]))
    return label, guid


class Vars:
    def __init__(self, folder):
        self.folder = folder

    def path(self, name):
        return os.path.join(self.folder, "%s-%s" % (name, GLOBAL))

    def read(self, name):
        try:
            with open(self.path(name), "rb") as f:
                return f.read()[4:]
        except FileNotFoundError:
            return None

    def unlock(self, name):
        """The kernel protects some variables against deletion by accident with the immutable flag."""
        try:
            fd = os.open(self.path(name), os.O_RDONLY)
        except FileNotFoundError:
            return
        try:
            flags = struct.unpack("i", fcntl.ioctl(fd, FS_IOC_GETFLAGS, struct.pack("i", 0)))[0]
            if flags & FS_IMMUTABLE_FL:
                fcntl.ioctl(fd, FS_IOC_SETFLAGS, struct.pack("i", flags & ~FS_IMMUTABLE_FL))
        except OSError:
            pass                                 # a folder that has no such flags
        finally:
            os.close(fd)

    def write(self, name, data):
        self.unlock(name)
        # One write() call: the firmware takes a variable as a whole.
        fd = os.open(self.path(name), os.O_WRONLY | os.O_CREAT, 0o644)
        try:
            if os.write(fd, ATTRS + data) != len(data) + 4:
                raise OSError("short write")
        finally:
            os.close(fd)
        if self.read(name) != data:
            raise OSError("%s did not keep its value" % name)

    def remove(self, name):
        self.unlock(name)
        os.unlink(self.path(name))

    def entries(self):
        out = {}
        for f in os.listdir(self.folder):
            m = re.match(r"^Boot([0-9A-Fa-f]{4})-%s$" % GLOBAL, f)
            if m:
                out[int(m.group(1), 16)] = self.read("Boot" + m.group(1))
        return out


def add(v, label, guid, part, start, size, loader, replaces, place="first"):
    option = load_option(label, device_path(part, start, size, guid, loader))
    raw = v.read("BootOrder") or b""
    order = list(struct.unpack("<%dH" % (len(raw) // 2), raw[:len(raw) // 2 * 2]))
    entries = v.entries()
    gone = {g.lower() for g in [guid] + replaces}
    old = [n for n, data in entries.items() if parse(data)[0] == label and parse(data)[1] in gone]
    free = [n for n in range(0x10000) if n not in entries]
    number = old[0] if old else free[0]
    v.write("Boot%04X" % number, option)
    rest = [n for n in order if n != number and n not in old]
    new = {"first": [number] + rest, "last": rest + [number], "once": rest}[place]
    if new != order:
        v.write("BootOrder", struct.pack("<%dH" % len(new), *new))
    if place == "once":
        v.write("BootNext", struct.pack("<H", number))
    for n in old:
        if n != number:
            v.remove("Boot%04X" % n)
    return number


def remove(v, label, guid):
    gone = [n for n, data in v.entries().items() if parse(data) == (label, guid.lower())]
    raw = v.read("BootOrder") or b""
    order = struct.unpack("<%dH" % (len(raw) // 2), raw[:len(raw) // 2 * 2])
    if set(order) & set(gone):
        new = [n for n in order if n not in gone]
        v.write("BootOrder", struct.pack("<%dH" % len(new), *new))
    follows = v.read("BootNext")
    if follows and struct.unpack("<H", follows[:2])[0] in gone:
        v.remove("BootNext")
    for n in gone:
        v.remove("Boot%04X" % n)
    return gone


def main():
    p = argparse.ArgumentParser(usage=__doc__)
    p.add_argument("--guid", required=True, type=lambda s: str(uuid.UUID(s)))
    p.add_argument("--part", required=True, type=int)
    p.add_argument("--start", required=True, type=int)
    p.add_argument("--size", required=True, type=int)
    p.add_argument("--label", default="Voidix")
    p.add_argument("--loader", default="\\EFI\\BOOT\\BOOTX64.EFI")
    p.add_argument("--replaces", action="append", default=[], type=lambda s: str(uuid.UUID(s)))
    p.add_argument("--efivars", default=EFIVARS)
    for name in ("once", "last", "remove"):
        p.add_argument("--" + name, action="store_const", const=name, dest="place", default="first")
    a = p.parse_args()
    if a.efivars == EFIVARS:
        if not os.path.isdir(EFIVARS):
            sys.exit("This PC was not started in UEFI mode, so its boot menu cannot be changed.")
        if not any(f.startswith("Boot") for f in os.listdir(EFIVARS)):
            subprocess.run(["mount", "-t", "efivarfs", "efivarfs", EFIVARS], stderr=subprocess.DEVNULL)
    try:
        if a.place == "remove":
            print("removed " + (" ".join("Boot%04X" % n for n in remove(Vars(a.efivars), a.label, a.guid)) or "nothing"))
            return
        n = add(Vars(a.efivars), a.label, a.guid, a.part, a.start, a.size, a.loader, a.replaces, a.place)
    except OSError as e:
        sys.exit("The PC's boot menu could not be changed (%s)." % (e.strerror or e))
    print("Boot%04X" % n)


if __name__ == "__main__":
    main()
