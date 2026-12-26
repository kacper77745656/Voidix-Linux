#!/usr/bin/python3 -I
"""From the USB stick (run/live/stick is there) vpower never locks and never sleeps: not by the shell, Windows+L, the lid, the
idle times or a signal, and it does not spin when an idle time is up. An installed system still does. Fake /sys, 12 seconds.
usage: installer-nolock.py PATH-TO-vpower"""
import os, shutil, signal, socket, subprocess, sys, tempfile, threading, time

bad = 0
SLEEPS = ("shell sleep", "idle sleep", "lid")


def ok(name, cond, extra=""):
    global bad
    bad += not cond
    print("ok  " if cond else "FAIL", name, extra if not cond else "")


def connect(path):
    for _ in range(50):
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(path)
            return s
        except OSError:
            time.sleep(0.1)
    raise SystemExit("cannot connect to " + path)


def run(live):
    root = tempfile.mkdtemp(prefix="vnl", dir="/tmp")
    for d in ("sys/power", "run/vinit", "input", "snd") + (("run/live",) if live else ()):
        os.makedirs(f"{root}/{d}")
    open(f"{root}/sys/power/state", "w").close()
    os.mkfifo(f"{root}/events")
    if live:
        open(f"{root}/run/live/stick", "w").close()
    p = subprocess.Popen([sys.argv[1], "--test", root], stderr=subprocess.PIPE, text=True)
    said, told = [], []
    threading.Thread(target=lambda: said.extend(p.stderr), daemon=True).start()
    v = connect(f"{root}/run/vpower/vterm")

    def vterm():
        while data := v.recv(4096):
            for line in data.decode().split("\n"):
                told.append(line)
                if line == "lock":
                    v.sendall(b"locked\n")
    threading.Thread(target=vterm, daemon=True).start()
    fifo = os.open(f"{root}/events", os.O_RDWR)
    shell = connect(f"{root}/run/vpower/shell")
    slept = lambda: open(f"{root}/sys/power/state").read() != ""
    seen = {}

    def step(name, do, wait=0.7):
        told.clear()
        open(f"{root}/sys/power/state", "w").close()
        do()
        end = time.time() + (wait if live else 10)             # (installed: until it happened, on a busy computer too)
        while time.time() < end and (live or not ("lock" in told and (slept() or name not in SLEEPS))):
            time.sleep(0.05)
        seen[name] = ("lock" in told, slept())
        v.sendall(b"unlocked\n")
        time.sleep(0.2)
    time.sleep(0.4)
    step("shell lock", lambda: shell.sendall(b"lock\n"))
    step("shell sleep", lambda: shell.sendall(b"sleep\n"))
    step("signal", lambda: p.send_signal(signal.SIGUSR1))
    ticks = lambda: sum(map(int, open(f"/proc/{p.pid}/stat").read().rsplit(")", 1)[1].split()[11:13]))
    before = ticks()
    step("idle lock", lambda: shell.sendall(b"idle lock 1\n"), 2.5)
    shell.sendall(b"idle lock 0\n")
    step("idle sleep", lambda: shell.sendall(b"idle sleep 1\n"), 2.5)
    used = ticks() - before
    shell.sendall(b"idle sleep 0\n")
    step("lid", lambda: os.write(fifo, b"lid close\n"))       # (the last: it sleeps again as long as the lid stays closed)
    alive = p.poll() is None
    p.terminate()
    p.wait()
    shutil.rmtree(root)
    return seen, used, alive


got = {}
both = [threading.Thread(target=lambda k=k: got.__setitem__(k, run(k))) for k in (True, False)]
[t.start() for t in both]
[t.join() for t in both]
seen, used, alive = got[True]
ok("from the stick nothing locks", not any(a for a, _ in seen.values()), seen)
ok("and nothing sleeps", not any(b for _, b in seen.values()), seen)
ok("an idle time that is up does not keep it busy", used < 20, f"{used} ticks in 5 s")
ok("vpower is still there", alive)
seen, used, alive = got[False]
ok("installed: everything locks", all(a for a, _ in seen.values()), seen)
ok("installed: sleep, the lid and the idle time sleep", all(seen[k][1] for k in SLEEPS), seen)
sys.exit(bad > 0)
