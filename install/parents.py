#!/usr/bin/env python3
"""Installer part B, second step (maintainer, 2026-11-27): find the yes/no "parent" options a driver depends on.

`make localyesconfig` (install/make-config.sh) turns the drivers this PC loaded into built-in options, but the options they
depend on that were already yes on the live kernel (WIRELESS and WLAN for the Wi-Fi driver, for example) are not in its
list. Voidix builds its kernel from allnoconfig, so those parents are off there and the kernel's tools quietly drop the
driver. This reads the kernel's own Kconfig files with kconfiglib (the python-kconfiglib package, patched for Linux 7.x)
and, for every option that does not come out as requested, adds the parents that are on in the live kernel's reduced
config, until nothing more changes.

usage: parents.py KERNEL-SOURCE REFERENCE-CONFIG DRIVERS OUT [FRAGMENT...]
  REFERENCE-CONFIG  the .config `make localyesconfig` wrote (every option there is one this PC can use)
  DRIVERS           the options that went from module to built-in (CONFIG_X=y lines)
  OUT               written: the drivers' fragment for the build: the options of DRIVERS that have a prompt, then the
                    parents. Hidden options (no prompt: FB_CORE, CEC_CORE, ...) are left out: only another option can
                    select them, and they come on by themselves when one that is built in does.
  FRAGMENT          the other fragments the kernel is built from (kernel/base.config, the vendor set), in build order
Exits 1 when a driver option still does not come out as requested, naming it and its dependencies, so the installer
stops before a kernel is built that would lack it (OUT is still written, for a look).
COMPILE_TEST is never chosen as a parent: it only lets drivers for other machines be built.
"""
import os, re, sys

if len(sys.argv) < 4:
    sys.exit(__doc__)
ksrc, ref_path, drivers_path, out_path, frags = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5:]
NEVER = {"COMPILE_TEST"}
os.environ.update(srctree=ksrc, ARCH="x86", SRCARCH="x86", KERNELVERSION=os.environ.get("KERNELVERSION", "7"),
                  CC=os.environ.get("CC", "gcc"), LD=os.environ.get("LD", "ld"))
import kconfiglib
from kconfiglib import Symbol, AND, OR, BOOL, TRISTATE

def read_frag(path):
    want = {}
    for line in open(path):
        line = line.strip()
        m = re.match(r"^CONFIG_(\w+)=(.*)$", line)
        if m: want[m.group(1)] = m.group(2).strip('"')
        m = re.match(r"^# CONFIG_(\w+) is not set$", line)
        if m: want[m.group(1)] = "n"
    return want

ref = {k: v for k, v in read_frag(ref_path).items()}
want = {}
for f in frags:
    want.update(read_frag(f))
drivers_all = read_frag(drivers_path)

kconf = kconfiglib.Kconfig(os.path.join(ksrc, "Kconfig"), warn=False)
syms = kconf.syms

def has_prompt(sym):
    return any(node.prompt for node in sym.nodes)

drivers = {n: v for n, v in drivers_all.items() if n in syms and has_prompt(syms[n])}
want.update(drivers)

def configure(extra):
    """allnoconfig with the fragments (and the parents found so far) on top, as kernel/build.sh does it."""
    for sym in kconf.unique_defined_syms:
        sym.unset_value()
    for sym in kconf.unique_defined_syms:
        if sym.orig_type in (BOOL, TRISTATE):
            sym.set_value(2 if sym.is_allnoconfig_y else 0)
    for name, val in list(want.items()) + [(n, "y") for n in extra]:
        if name in syms:
            syms[name].set_value(val)

def on_in_ref(sym):
    return sym.name not in NEVER and ref.get(sym.name, "n") in ("y", "m")

def needed(expr, out, seen):
    """Collect the symbols that must be turned on for expr to be true, choosing, where the expression offers a choice
    (OR), a branch that is true in the reference config."""
    if expr.__class__ is Symbol:
        if expr.is_constant or expr.tri_value > 0 or expr.name in seen or not on_in_ref(expr):
            return
        seen.add(expr.name)
        if has_prompt(expr):
            out.add(expr.name)
            for node in expr.nodes:
                if node.prompt:
                    needed(node.prompt[1], out, seen)
        needed(expr.direct_dep, out, seen)
        if not has_prompt(expr):
            # A hidden option is set by a default or by another option selecting it: follow a selector that is on in
            # the reference config.
            for s in sorted(kconfiglib.expr_items(expr.rev_dep), key=lambda s: s.name or ""):
                if s.__class__ is Symbol and not s.is_constant and on_in_ref(s):
                    needed(s, out, seen)
                    break
            for default, cond in expr.defaults:
                if kconfiglib.expr_value(cond) == 0:
                    needed(cond, out, seen)
        return
    if expr.__class__ is not tuple:
        return
    if expr[0] is AND:
        needed(expr[1], out, seen); needed(expr[2], out, seen)
    elif expr[0] is OR:
        if kconfiglib.expr_value(expr) > 0:
            return
        for branch in (expr[1], expr[2]):
            if branch.__class__ is Symbol and on_in_ref(branch) or \
               branch.__class__ is tuple and branch[0] in (AND, OR):
                needed(branch, out, seen)
                return
    # NOT and comparisons: turning an option on cannot make them true; they are reported below if they block.

def wrong():
    bad = []
    for name, val in want.items():
        sym = syms.get(name)
        if sym is None or sym.orig_type not in (BOOL, TRISTATE):
            continue
        if sym.str_value != val:
            bad.append(sym)
    return bad

extra = set()
for _round in range(30):
    configure(extra)
    bad = wrong()
    new = set()
    for sym in bad:
        if want[sym.name] == "n":
            continue
        out = set()
        needed(sym, out, set())
        out.discard(sym.name)
        new |= out - extra - set(want)
    if not new:
        break
    extra |= new

configure(extra)
bad = wrong()
with open(out_path, "w") as out:
    out.write("# Made by install/make-config.sh and install/parents.py: the drivers this PC loaded, built in.\n")
    for name in sorted(drivers):
        out.write("CONFIG_%s=%s\n" % (name, drivers[name]))
    out.write("# The options those drivers depend on (on in the live kernel, off in allnoconfig).\n")
    for name in sorted(extra):
        out.write("CONFIG_%s=y\n" % name)
print("parents: %d driver options (%d hidden ones left out), %d parents" % (
    len(drivers), len(drivers_all) - len(drivers), len(extra)))
if bad:
    for sym in bad:
        print("parents: CONFIG_%s wants %s, comes out %s; its dependencies: %s" % (
            sym.name, want[sym.name], sym.str_value or "n", kconfiglib.expr_str(sym.direct_dep)), file=sys.stderr)
    sys.exit(1)
