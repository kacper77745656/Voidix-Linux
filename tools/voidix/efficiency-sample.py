#!/usr/bin/env python3
"""Read-only CPU, PSS and graphics snapshot for a single Voidix workload."""

import argparse
from pathlib import Path
import re
from statistics import mean
import time


PROC = Path("/proc")
SYS = Path("/sys")
CGROUP = SYS / "fs/cgroup/apps"
BAT = SYS / "class/power_supply/BAT1"
LPIT = SYS / "devices/system/cpu/cpuidle/low_power_idle_cpu_residency_us"
MEM_FIELDS = (
    "MemTotal", "MemFree", "MemAvailable", "Cached", "SReclaimable", "Shmem",
    "AnonPages", "SUnreclaim", "KernelStack", "PageTables", "SecPageTables",
    "Percpu", "GPUActive", "GPUReclaim", "SwapTotal", "SwapFree",
)


def read(path):
    try:
        return path.read_text(errors="replace").strip()
    except OSError:
        return ""


def entries(path):
    try:
        return list(path.iterdir())
    except OSError:
        return []


def number(path):
    value = read(path)
    return int(value) if value.isdecimal() else None


def fields(path):
    result = {}
    for line in read(path).splitlines():
        key, sep, value = line.partition(":")
        if sep:
            result[key] = value.strip()
    return result


def clean(value):
    return "".join(c if c.isprintable() else "?" for c in value)


def processes():
    result = {}
    for path in entries(PROC):
        if not path.name.isdecimal():
            continue
        name, sep, stat = read(path / "stat").rpartition(")")
        stat = stat.split()
        if sep and len(stat) >= 20 and all(stat[i].isdecimal() for i in (11, 12, 19)):
            pid = int(path.name)
            result[(pid, int(stat[19]))] = (clean(name.partition("(")[2]), int(stat[11]) + int(stat[12]))
    return result


def groups():
    result = {}
    for group in entries(CGROUP):
        for line in read(group / "cpu.stat").splitlines():
            key, _, value = line.partition(" ")
            if key == "usage_usec" and value.isdecimal():
                try:
                    result[(clean(group.name), group.stat().st_ino)] = int(value)
                except OSError:
                    pass
    return result


def counters():
    cpu = read(PROC / "stat").splitlines()
    totals = [int(x) for x in cpu[0].split()[1:9]] if cpu else []
    gt = {}
    for path in (SYS / "class/drm").glob("card[0-9]*/device/tile*/gt*/gtidle/idle_residency_ms"):
        gt[str(path.relative_to(SYS / "class/drm"))] = number(path)
    return totals, number(LPIT), gt


def battery_watts():
    if read(BAT / "status") != "Discharging":
        return None
    power = number(BAT / "power_now")
    if power is not None:
        return power / 1e6
    current, voltage = number(BAT / "current_now"), number(BAT / "voltage_now")
    if current is not None and voltage is not None:
        return current * voltage / 1e12
    return None


def memory():
    return {key: int(value.split()[0]) for key, value in fields(PROC / "meminfo").items()
            if key in MEM_FIELDS and value.split() and value.split()[0].isdigit()}


def memory_by_process(procs):
    rows, clients = [], {}
    for (pid, _), (name, _) in procs.items():
        path = PROC / str(pid)
        pss = fields(path / "smaps_rollup").get("Pss", "").split()
        if pss and pss[0].isdecimal():
            rows.append((int(pss[0]), pid, name))
        for fd in entries(path / "fd"):
            try:
                target = fd.readlink()
            except OSError:
                continue
            if target.parent != Path("/dev/dri"):
                continue
            info = fields(path / "fdinfo" / fd.name)
            if "drm-client-id" not in info:
                continue
            key = (info.get("drm-pdev", str(target)), info["drm-client-id"])
            mem = {k: v for k, v in info.items() if k.startswith(("drm-resident-", "drm-shared-", "drm-purgeable-"))}
            if key not in clients:
                clients[key] = (set(), mem)
            clients[key][0].add(f"{pid}:{name}")
    return rows, clients


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("seconds", type=int, nargs="?", default=60)
    parser.add_argument("--label", default="working session")
    args = parser.parse_args()
    if args.seconds < 1:
        parser.error("seconds must be positive")
    print(f"{clean(args.label)} | {time.strftime('%Y-%m-%d %H:%M:%S %z')} | {clean(read(PROC / '1/comm'))} is PID 1",
          flush=True)
    if read(PROC / "1/comm") != "vinit":
        print("Process and DRM client lists may be restricted to a sandbox. System counters have broader scope.", flush=True)
    mem0, p0, g0 = memory(), processes(), groups()
    cpu0, lpit0, gt0 = counters()
    start = time.monotonic()
    watts = []
    for sample in range(args.seconds):
        time.sleep(max(0, start + sample + 1 - time.monotonic()))
        value = battery_watts()
        if value is not None:
            watts.append(value)
    elapsed = time.monotonic() - start
    cpu1, lpit1, gt1 = counters()
    p1, g1, mem1 = processes(), groups(), memory()
    if len(cpu0) >= 5 and len(cpu1) == len(cpu0):
        total = sum(cpu1) - sum(cpu0)
        idle = cpu1[3] - cpu0[3] + cpu1[4] - cpu0[4]
        if total > 0:
            print(f"System CPU busy: {100 * (total - idle) / total:.2f}% of all cores over {elapsed:.1f}s")
    if watts:
        print(f"Battery: {mean(watts):.2f} W over {len(watts)} discharging readings")
    if lpit0 is not None and lpit1 is not None and lpit1 >= lpit0:
        print(f"CPU package LPIT residency: {(lpit1 - lpit0) / (elapsed * 1e4):.2f}%")
    for key, end in sorted(gt1.items()):
        begin = gt0.get(key)
        if begin is not None and end is not None and end >= begin:
            print(f"{key}: {(end - begin) / (elapsed * 10):.2f}% idle")
    print("System memory (MiB), start -> end")
    for key in MEM_FIELDS:
        if key in mem0 and key in mem1:
            print(f"  {key:16} {mem0[key] / 1024:8.1f} -> {mem1[key] / 1024:8.1f}")
    print("App cgroups, CPU as % of one core")
    for (name, inode), value in sorted(g1.items()):
        old = g0.get((name, inode))
        if old is not None and value >= old:
            print(f"  {(value - old) / (elapsed * 1e4):6.2f}% {name}")
    print("Top visible processes, CPU ticks during sample")
    cpu_rows = [(ticks - p0[key][1], key[0], name) for key, (name, ticks) in p1.items()
                if key in p0 and ticks > p0[key][1]]
    for ticks, pid, name in sorted(cpu_rows, reverse=True)[:20]:
        print(f"  {ticks:6} {pid:6} {name}")
    rows, clients = memory_by_process(p1)
    print("Top visible processes, proportional set size (PSS) after sample")
    for pss, pid, name in sorted(rows, reverse=True)[:20]:
        print(f"  {pss / 1024:7.2f} MiB {pid:6} {name}")
    print("Visible DRM clients (shared allocations can occur in several clients)")
    if not clients:
        print("  No client fdinfo visible")
    for key, (owners, mem) in sorted(clients.items()):
        print(f"  {key[0]}/{key[1]} {', '.join(sorted(owners))}")
        for field, value in sorted(mem.items()):
            if re.fullmatch(r"\d+(?:\s+(?:KiB|MiB))?", value):
                print(f"    {field}: {value}")


if __name__ == "__main__":
    main()
