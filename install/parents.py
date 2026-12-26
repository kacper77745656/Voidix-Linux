#!/usr/bin/env python3
"""Installer part B, second step: find the yes/no "parent" options a driver depends on.

`make localyesconfig` (install/make-config.sh) turns the drivers this PC loaded into built-in options, but the options they
depend on that were already yes on the live kernel (WIRELESS and WLAN for the Wi-Fi driver, for example) are not in its
list. Voidix builds its kernel from allnoconfig, so those parents are off there and the kernel's tools quietly drop the
driver. This reads the kernel's Kconfig files with Voidix's own reader (install/kconfig.py) and, for every option that
does not come out as requested, adds the parents that are on in the live kernel's reduced config. The values always come
from the kernel's own `make allnoconfig` with the fragments (run again after each round), so its tools stay the judge.

usage: parents.py KERNEL-SOURCE REFERENCE-CONFIG DRIVERS OUT [FRAGMENT...]
  REFERENCE-CONFIG  the .config `make localyesconfig` wrote (every option there is one this PC can use)
  DRIVERS           the options that went from module to built-in (CONFIG_X=y lines)
  OUT               written: the drivers' fragment for the build: the options of DRIVERS that have a prompt, then the
                    parents. Hidden options (no prompt: FB_CORE, CEC_CORE, ...) are left out: only another option can
                    select them, and they come on by themselves when one that is built in does.
  FRAGMENT          the other fragments the kernel is built from (kernel/base.config, the vendor set), in build order
  MAYBE (environment) a fragment of wishes: the ones that come out as requested are written to OUT too, the others are named and left out
  START (environment) what allnoconfig makes of the FRAGMENTs alone: the first look at what is missing, which saves a round
Needs make, gcc, flex, bison on PATH (as install/make-config.sh does). Exits 1 when a driver option still does not come
out as requested, naming it and its dependencies, so the installer stops before a kernel is built that would lack it
(OUT is still written, for a look). COMPILE_TEST is never chosen as a parent: it only lets drivers for other machines be
built.
"""
import os, re, shutil, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kconfig

if len(sys.argv) < 5:
    sys.exit(__doc__)
ksrc, ref_path, drivers_path, out_path, frags = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5:]
NEVER = {"COMPILE_TEST"}
ROUNDS = 10


def read_frag(path):
    want = {}
    for line in open(path):
        line = line.strip()
        m = re.match(r"^CONFIG_(\w+)=(.*)$", line)
        if m:
            want[m.group(1)] = m.group(2).strip('"')
        m = re.match(r"^# CONFIG_(\w+) is not set$", line)
        if m:
            want[m.group(1)] = "n"
    return want


kc = kconfig.Kconfig(ksrc)
syms = kc.syms
ref = kconfig.read_config(ref_path)
base = {}
for f in frags:
    base.update(read_frag(f))
drivers_all = read_frag(drivers_path)
drivers = {n: v for n, v in drivers_all.items() if n in syms and syms[n].has_prompt()}
maybe = {n: v for n, v in read_frag(os.environ["MAYBE"]).items() if n not in base} if os.environ.get("MAYBE") else {}
want = dict(base)
want.update(drivers)
work = tempfile.mkdtemp(prefix="parents.", dir=os.environ.get("TMPDIR", "/var/tmp"))


def write_out(extra, own=(), wishes=()):
    with open(out_path, "w") as out:
        out.write("# Made by install/make-config.sh and install/parents.py: the drivers this PC loaded, built in.\n")
        for name in sorted(drivers):
            out.write("CONFIG_%s=%s\n" % (name, drivers[name]))
        out.write("# The options those drivers depend on (on in the live kernel, off in allnoconfig).\n")
        for name in sorted(extra):
            out.write("CONFIG_%s=y\n" % name)
        if own:
            out.write("# The drivers' own yes/no options that the kernel's authors have on (AMD's display part, for example).\n")
        for name in sorted(own):
            out.write("CONFIG_%s=y\n" % name)
        if wishes:
            out.write("# What fits this PC besides its drivers (install/fit.py).\n")
        for name in sorted(wishes):
            out.write("# CONFIG_%s is not set\n" % name if maybe[name] == "n" else "CONFIG_%s=%s\n" % (name, maybe[name]))


def allnoconfig(extra, own=(), wishes=()):
    """The kernel's own allnoconfig with the fragments and the parents found so far, as kernel/build.sh runs it."""
    write_out(extra, own, wishes)
    allfrag = os.path.join(work, "all.frag")
    with open(allfrag, "w") as f:
        for path in frags + [out_path]:
            f.write(open(path).read() + "\n")
    r = subprocess.run(["make", "-C", ksrc, "O=" + os.path.join(work, "o"), "KCONFIG_ALLCONFIG=" + allfrag,
                        "allnoconfig"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if r.returncode != 0:
        sys.exit("parents: make allnoconfig failed:\n" + r.stdout.decode(errors="replace")[-800:])
    return kconfig.read_config(os.path.join(work, "o", ".config"))


def on_in_ref(name):
    return name not in NEVER and ref.get(name, "n") in ("y", "m")


def needed(expr, cur, out, seen):
    """Collect the options that must be turned on for expr to be true under cur, choosing, where the expression offers
    a choice (||), a branch that is true in the reference config."""
    if expr is None:
        return
    kind = expr[0]
    if kind == "sym":
        name = expr[1]
        if kconfig.tri(expr, cur) > 0 or name in seen or name not in syms or not on_in_ref(name):
            return
        seen.add(name)
        s = syms[name]
        # Of several definitions, follow one whose dependencies hold in the reference config.
        nodes = [n for n in s.nodes if kconfig.tri(n.dep() or ("const", "y"), ref) > 0] or s.nodes
        if s.has_prompt():
            out.add(name)
            node = next((n for n in nodes if n.prompt), nodes[0])
            needed(node.dep(), cur, out, seen)
            needed(node.prompt_cond, cur, out, seen)
            return
        # A hidden option is set by another option selecting it, or by a default: follow one that is on in the
        # reference config.
        for node in nodes:
            needed(node.dep(), cur, out, seen)
        for selector, cond in sorted(s.selected_by, key=lambda x: x[0]):
            if on_in_ref(selector) and (cond is None or kconfig.tri(cond, ref) > 0):
                needed(("sym", selector), cur, out, seen)
                needed(cond, cur, out, seen)
                return
        for node in nodes:
            for value, cond in node.defaults:
                if kconfig.tri(value, ref) > 0 and (cond is None or kconfig.tri(cond, ref) > 0):
                    needed(value, cur, out, seen)
                    needed(cond, cur, out, seen)
                    return
        return
    if kind == "and":
        needed(expr[1], cur, out, seen)
        needed(expr[2], cur, out, seen)
    elif kind == "or":
        if kconfig.tri(expr, cur) > 0:
            return
        for branch in (expr[1], expr[2]):
            if kconfig.tri(branch, ref) > 0:
                needed(branch, cur, out, seen)
                return
    # !, "is n" and comparisons: turning an option on cannot make them true; they are reported if they block.


def own_options(cur, have):
    """The yes/no options of the drivers that are built in: on in the live kernel, with a prompt (so allnoconfig turned them
    off), and depending by name on a driver or on another such option."""
    out = set()
    while True:
        new = set()
        for name, s in syms.items():
            if s.type != "bool" or name in out or name in want or name in maybe or not s.has_prompt() or not on_in_ref(name):
                continue
            if re.search(r"DEBUG|TEST|TRACE|INJECT|WERROR|EXPERT|_STATS$", name) or cur.get(name, "n") != "n":
                continue
            for n in s.nodes:
                if n.where.startswith(("drivers/", "sound/", "net/")) and n.dep() and \
                        set(kconfig.symbols_in(n.dep())) & (have | out) and kconfig.tri(n.dep(), ref) > 0:
                    new.add(name)
        if not new:
            return out
        out |= new


def parents_of(names, cur):
    """The options that have to come on for these."""
    new = set()
    for name in names:
        out = set()
        needed(("sym", name), cur, out, set())
        out.discard(name)
        new |= out
    return new


def wrong(cur):
    bad = []
    for name, val in want.items():
        s = syms.get(name)
        if s is None or s.type not in ("bool", "tristate"):
            continue                      # other kinds of option: kernel/check-config.py checks those in the build
        if cur.get(name, "n") != val:
            bad.append(name)
    return bad


try:
    start = kconfig.read_config(os.environ["START"]) if os.path.isfile(os.environ.get("START", "")) else {}
    extra = parents_of([n for n in drivers if want[n] != "n"], start) - set(want) if start else set()
    for _round in range(ROUNDS):
        cur = allnoconfig(extra)
        bad = wrong(cur)
        new = parents_of([n for n in bad if want[n] != "n"], cur) - extra - set(want)
        if not new:
            break
        extra |= new
    own = wishes = more = set()
    if not bad:
        # What may be left out: the drivers' own options and the wishes for this PC. The ones that do not come on are no loss, and if the
        # rest does not come out as requested with them, it does without all of them.
        own = own_options(cur, {n for n in drivers_all if cur.get(n) == "y"})
        wishes = {n for n in maybe if n in syms}
        for _round in range(ROUNDS):
            cur = allnoconfig(extra | more, own, wishes)
            off = {n for n in wishes if cur.get(n, "n") != maybe[n]}
            new = parents_of([n for n in off if maybe[n] == "y"], cur) - extra - more - own - set(want) - set(maybe)
            if not new:
                break
            more = more | new
        out = {n for n in own if cur.get(n) != "y"}
        if out or off:
            own, wishes = own - out, wishes - off
            cur = allnoconfig(extra | more, own, wishes)
        if wrong(cur) or any(cur.get(n) != "y" for n in own) or any(cur.get(n, "n") != maybe[n] for n in wishes):
            print("parents: the drivers' own options and what fits this PC do not go together with the rest, so it does without them",
                  file=sys.stderr)
            own = wishes = more = set()
        extra |= more
    if set(maybe) - wishes:
        print("parents: left out: " + " ".join(sorted(set(maybe) - wishes)))
    write_out(extra, own, wishes)
    print("parents: %d driver options (%d hidden ones left out), %d parents, %d options of theirs, %d wishes" % (
        len(drivers), len(drivers_all) - len(drivers), len(extra), len(own), len(wishes)))
    if bad:
        for name in bad:
            deps = " || ".join("(%s)" % kconfig.show(n.dep()) for n in syms[name].nodes)
            print("parents: CONFIG_%s wants %s, comes out %s; it depends on %s" % (
                name, want[name], cur.get(name, "n"), deps), file=sys.stderr)
        sys.exit(1)
finally:
    shutil.rmtree(work, ignore_errors=True)
