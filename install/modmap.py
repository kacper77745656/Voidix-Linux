#!/usr/bin/env python3
"""modmap.py: turn a list of kernel module names into the kernel options that build them.

Part B of the installer (maintainer, 2026-11-27: the live USB boots a kernel with every driver as a module; the modules it
loads on a PC are the drivers that PC needs; this turns that list into options for the PC's own kernel, built in).

usage: modmap.py KERNEL-SOURCE-DIR MODULES.txt > fragment.config
   MODULES.txt: one module name per line (the names `lsmod` prints; - and _ are the same; blank lines and # lines are ignored)
   output: a kernel config fragment, CONFIG_X=y for each option found, plus the options of the folders it sits in;
           what it could not find is printed to the error output with the word "missing:".

How: it reads the Makefiles of the source tree (obj-$(CONFIG_X) += name.o, name-y := a.o b.o, obj-$(CONFIG_Y) += folder/).
A module found under several options (a driver with a choice of two) gets all of them; the caller checks with
kernel/check-config.py which ones the kernel kept (an option whose Kconfig dependencies are not met is dropped by make).
Needs only Python 3 and the source tree (no build)."""
import os, re, sys

ROOTS = ("drivers", "sound", "net", "fs", "block", "crypto", "lib", "security", "arch/x86", "kernel", "mm")

def norm(n):
    return n.replace("-", "_")

def read_makefile(path):
    """The logical lines of a Makefile: comments dropped, continuation lines joined."""
    out, cur = [], ""
    try:
        f = open(path, errors="replace")
    except OSError:
        return out
    with f:
        for line in f:
            line = line.rstrip("\n")
            line = re.sub(r"(?<!\\)#.*$", "", line)
            if line.endswith("\\"):
                cur += line[:-1] + " "
                continue
            cur += line
            out.append(cur.strip())
            cur = ""
    return out

def scan(src):
    """Returns (owners, gates): owners[module] = set of (symbol, folder); gates[folder] = set of symbols that
    switch the folder on (obj-$(CONFIG_Y) += folder/ in its parent)."""
    owners, gates = {}, {}
    for root in ROOTS:
        top = os.path.join(src, root)
        for d, dirs, files in os.walk(top):
            mk = None
            for name in ("Makefile", "Kbuild"):
                if name in files:
                    mk = os.path.join(d, name)
                    break
            if not mk:
                continue
            rel = os.path.relpath(d, src)
            comp = {}                      # composite module -> the options its parts are under
            lines = read_makefile(mk)
            for ln in lines:
                m = re.match(r"^obj-\$\((CONFIG_\w+)\)\s*[:+]?=\s*(.*)$", ln)
                if m:
                    sym, items = m.group(1), m.group(2).split()
                    for it in items:
                        if it.endswith("/"):
                            gates.setdefault(os.path.normpath(os.path.join(rel, it)), set()).add(sym)
                        elif it.endswith(".o"):
                            owners.setdefault(norm(it[:-2]), set()).add((sym, rel))
                    continue
                m = re.match(r"^obj-y\s*[:+]?=\s*(.*)$", ln)
                if m:
                    for it in m.group(1).split():
                        if it.endswith("/"):
                            gates.setdefault(os.path.normpath(os.path.join(rel, it)), set())
                    continue
                # name-y := a.o b.o     name-objs := ...     name-$(CONFIG_Z) += c.o   (a part that depends on Z: not needed for the module itself)
                m = re.match(r"^(\S+?)-(?:y|objs)\s*[:+]?=\s*(.*)$", ln)
                if m:
                    comp.setdefault(norm(m.group(1)), True)
            # a composite module is a module through its own obj- line (name.o): nothing more to add
    return owners, gates

def folder_symbols(folder, gates):
    """Every option that has to be on for the files in this folder to be built at all (its parents' obj-$(CONFIG_Y) += folder/)."""
    syms, parts = set(), folder
    while parts and parts != ".":
        syms |= gates.get(parts, set())
        parts = os.path.dirname(parts)
    return syms

def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    src, listfile = argv[1], argv[2]
    mods = []
    for ln in open(listfile):
        ln = ln.strip()
        if ln and not ln.startswith("#"):
            mods.append(norm(ln.split()[0]))
    owners, gates = scan(src)
    want, missing = {}, []
    for m in mods:
        found = owners.get(m)
        if not found:
            missing.append(m)
            continue
        for sym, folder in sorted(found):
            want.setdefault(sym, m)
            for g in folder_symbols(folder, gates):
                want.setdefault(g, "folder of " + m)
    print("# Made by install/modmap.py from %d modules (%d not found)." % (len(mods), len(missing)))
    for sym in sorted(want):
        print("%s=y   # %s" % (sym, want[sym]))
    for m in missing:
        print("missing: " + m, file=sys.stderr)
    return 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
