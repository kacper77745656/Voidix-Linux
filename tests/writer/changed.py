#!/usr/bin/python3
"""A document that something else changes while it is open (desktop/vapps/fops.c: fops_stamp). Writer, Spreadsheet and Database in
the headless compositor: Ctrl+S saves without a question as long as nothing else wrote the file, asks once it did, Esc keeps the other
version and Enter replaces it.
Usage: B=~/vwork/plain python3 tests/writer/changed.py [PICTURE-DIR]     (after bd.sh plain and bhh.sh plain)"""
import os, shutil, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

B = Path(os.environ.get("B", Path.home() / "vwork/plain"))
HH = os.environ.get("HH", B / "hh")
PICS = Path(sys.argv[1]) if len(sys.argv) > 1 else None
ESC, ENTER, CTRL, S = 1, 28, 29, 31


def run(app, name, first, click):
    """first: what the file holds (None: the app makes it, with Save as); click: where a line, a cell or a record begins."""
    other = "from another program\n"
    t = Path(tempfile.mkdtemp(prefix="changed."))
    for d in ("sock", "look", "Documents", "Downloads"):
        (t / d).mkdir()
    (t / "look/look").write_text("palette 4\nanim off\n")
    doc = t / "Documents" / name
    if first:
        doc.write_text(first)
    save = f"chord {CTRL} {S}"
    script = [(1200, f"click {click}"), (1300, "type 1"), (1400, f"key {ENTER}"), (1800, save),                     # nothing else wrote it
              *([] if first else [(2000, f"key {ENTER}")]),
              (2600, "type 2"), (2700, f"key {ENTER}"), (3100, save), (3500, "shot PIC"), (3700, f"key {ESC}"),    # changed at 2300
              (4400, save), (4900, f"key {ENTER}"), (5600, "type 3"), (5700, f"key {ENTER}"), (6100, save), (7000, "quit")]
    if PICS:
        PICS.mkdir(parents=True, exist_ok=True)
    (t / "script").write_text("".join(f"{ms} {c}\n".replace("PIC", str((PICS or t) / f"{app}.ppm")) for ms, c in script))
    env = dict(PATH="/usr/bin:/bin", HOME=str(t), XDG_RUNTIME_DIR=str(t / "sock"), WAYLAND_DISPLAY="wayland-0", HH_LOOK=str(t / "look"),
               VWIN_LOOK_DIR=str(t / "look"), VWRITER_HOME=str(t), VCOMP_APPS_CGROUP=str(t / "none"), LD_LIBRARY_PATH=os.environ.get("LD_LIBRARY_PATH", ""))
    with open(t / "log", "w") as log:
        start = time.time()
        hh = subprocess.Popen([HH, t / "sock", "/usr/share/fonts/inter", t / "script", "1440", "900"], env=env, stdout=log, stderr=log)
        while not (t / "sock/wayland-0").exists() and time.time() < start + 3:
            time.sleep(.02)
        p = subprocess.Popen([B / "desktop/vapps" / app, *([doc] if first else [])], env=env, stdout=log, stderr=log)
        out = []

        def at(ms, what, test):
            time.sleep(max(0, start + ms / 1000 - time.time()))
            now = doc.read_bytes() if doc.exists() else b""
            out.append((bool(test(now)), f"{app}: {what}", now[:80]))
            return now
        at(2200, "saved without a question while nothing else wrote it", lambda d: d and d != (first or "").encode())
        time.sleep(.05)
        doc.write_text(other)
        at(3600, "asks when something else changed the file", lambda d: d == other.encode())
        at(4300, "Esc keeps the other version", lambda d: d == other.encode())
        at(4800, "the next save asks again", lambda d: d == other.encode())
        mine = at(5500, "Enter replaces it", lambda d: d != other.encode())
        at(6900, "after that it saves without a question again", lambda d: d not in (mine, other.encode()))
        p.kill()
        p.wait()
        hh.wait(timeout=20)
    for ok, what, got in out:
        print(f"{'ok  ' if ok else 'FAIL'} {what}" + ("" if ok else f"   the file holds {got!r}"))
    shutil.rmtree(t, ignore_errors=True)
    return [ok for ok, _, _ in out]


with ThreadPoolExecutor(3) as ex:
    res = sum(ex.map(lambda a: run(*a), [("vwriter", "Letter.txt", "world\n", "720 450"), ("vspreadsheet", "Untitled.vxs", None, "720 450"), ("vdatabase", "Untitled.vxb", None, "400 240")]), [])
print(f"changed: {sum(res)} passed, {len(res) - sum(res)} failed")
sys.exit(0 if all(res) else 1)
