#!/usr/bin/env python3
"""The PC that wrote a report in kernel-vm.sh, as folders like /sys and /proc: python3 -I pc.py REPORT FOLDER -> FOLDER/sys, FOLDER/proc.
Prints its devices without a driver, one a line: BUS NAME CLASS MODALIAS."""
import os, re, shutil, sys

report, to = sys.argv[1:]
shutil.rmtree(to, ignore_errors=True)
os.makedirs(to + "/proc")
bound, seen = set(), {}
with open(report, errors="replace") as f, open(to + "/proc/cpuinfo", "w") as cpu:
    for line in f:
        key, _, text = line.rstrip("\n").partition("\t")
        if key == "cpuinfo":
            cpu.write(text + "\n")
        elif key == "cpu modalias":
            os.makedirs(to + "/sys/devices/system/cpu", exist_ok=True)
            open(to + "/sys/devices/system/cpu/modalias", "w").write(text + "\n")
        elif m := re.fullmatch(r"device (\w+) ([\w:.-]+) (\w+)", key):
            bus, name, what = m.groups()
            d = "%s/sys/bus/%s/devices/%s" % (to, bus, name)
            os.makedirs(d, exist_ok=True)
            seen.setdefault((bus, name), {})[what] = text
            if what == "driver":
                os.makedirs("%s/sys/bus/%s/drivers/%s" % (to, bus, text), exist_ok=True)
                os.symlink("../../drivers/" + text, d + "/driver")
            else:
                open(d + "/" + what, "w").write(text + "\n")
for (bus, name), v in sorted(seen.items()):
    if "driver" not in v:
        print(bus, name, v.get("class", "-"), v.get("modalias", "-"))
