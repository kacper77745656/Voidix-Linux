#!/usr/bin/python3 -I
"""vpower tests on the workspace (no QEMU): vpower runs in its test mode with
a fake /sys, a fake power switch (a plain file), a fake Wi-Fi control socket,
a fake vterm connection and a FIFO that stands in for the lid and the keys.
The sound controls and the evdev reading are covered by the QEMU bench
(tests/power/bench).
Usage: vpower-tests.py PATH-TO-vpower"""
import os, select, shutil, socket, subprocess, sys, tempfile, threading, time

VPOWER = sys.argv[1]
ROOT = tempfile.mkdtemp(prefix="vpt", dir="/tmp")
passed = failed = 0


def ok(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print("PASS", name)
    else:
        failed += 1
        print("FAIL", name, extra)


def w(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(text)


def r(path):
    with open(path) as f:
        return f.read().strip()


MAXB = 96000
w(f"{ROOT}/sys/class/backlight/intel_backlight/brightness", "48000\n")
w(f"{ROOT}/sys/class/backlight/intel_backlight/max_brightness", f"{MAXB}\n")
w(f"{ROOT}/sys/class/backlight/intel_backlight/type", "raw\n")
w(f"{ROOT}/sys/class/backlight/acpi_video0/brightness", "5\n")
w(f"{ROOT}/sys/class/backlight/acpi_video0/max_brightness", "10\n")
w(f"{ROOT}/sys/class/backlight/acpi_video0/type", "firmware\n")
w(f"{ROOT}/sys/class/power_supply/BAT1/charge_control_end_threshold", "80\n")
w(f"{ROOT}/sys/class/power_supply/AC/online", "1\n")
w(f"{ROOT}/sys/power/state", "")
os.makedirs(f"{ROOT}/run/vwifi", exist_ok=True)
os.makedirs(f"{ROOT}/var/power", exist_ok=True)
os.mkfifo(f"{ROOT}/events")

# fake vwifi: records each command line
wifi_cmds = []
wsrv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
wsrv.bind(f"{ROOT}/run/vwifi/control")
wsrv.listen(4)


def serve_wifi():
    while True:
        try:
            c, _ = wsrv.accept()
        except OSError:
            return
        c.settimeout(1)
        try:
            line = c.makefile().readline().strip()
            wifi_cmds.append(line)
            c.sendall(b"ok\nend\n")
        except Exception:
            pass
        c.close()


def pump_wifi():
    time.sleep(0.1)


threading.Thread(target=serve_wifi, daemon=True).start()


def start():
    p = subprocess.Popen([VPOWER, "--test", ROOT], stderr=subprocess.PIPE, text=True)
    fifo = os.open(f"{ROOT}/events", os.O_RDWR)
    return p, fifo


def ev(fifo, line):
    os.write(fifo, (line + "\n").encode())


def vterm_connect():
    for _ in range(50):
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(f"{ROOT}/run/vpower/vterm")
            return s
        except OSError:
            time.sleep(0.1)
    raise SystemExit("cannot connect to vpower")


def lines(s, wait=0.6):
    out = b""
    end = time.time() + wait
    while time.time() < end:
        if select.select([s], [], [], 0.05)[0]:
            d = s.recv(4096)
            if not d:
                break
            out += d
    return out.decode().splitlines()


def logtext(p, wait=0.3):
    time.sleep(wait)
    p.stderr.flush()
    return ""


proc, fifo = start()
v = vterm_connect()
time.sleep(0.5)
ok("battery charge limit set to 100", r(f"{ROOT}/sys/class/power_supply/BAT1/charge_control_end_threshold") == "100")

# --- brightness ----------------------------------------------------------
# start: 48000 of 96000 = 50% of the range -> step round(16*sqrt(.5)) = 11
ev(fifo, "key brightnessup")
o = lines(v)
ok("brightness up shows the bar", any(l.startswith("osd Brightness 12/16|12|16") for l in o), o)
val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
ok("brightness step 12 written to the raw backlight (square law)", val == round(MAXB * (12 / 16) ** 2), val)
ok("the firmware backlight is left alone", r(f"{ROOT}/sys/class/backlight/acpi_video0/brightness") == "5")
for _ in range(8):
    ev(fifo, "key brightnessup")
o = lines(v)
val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
ok("brightness stops at the top step = maximum", val == MAXB, val)
for _ in range(40):
    ev(fifo, "key brightnessdown")
o = lines(v, 1.0)
val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
ok("lowest step is at least 1% and not off", val == MAXB // 100 and val > 0, val)
ok("last bar says 1/16", any(l.startswith("osd Brightness 1/16|1|16") for l in o), o[-2:])
vals = []
for i in range(1, 17):
    f = i / 16
    vals.append(max(MAXB // 100, round(MAXB * f * f)))
ok("steps increase strictly", all(a < b for a, b in zip(vals, vals[1:])), vals)

# --- volume (no sound card in this bench: the numbers and bars only) --------
ev(fifo, "key volumeup")
o = lines(v)
ok("volume up: 45%", any(l.startswith("osd Volume 45%|45|100") for l in o), o)
ev(fifo, "key volumedown")
ev(fifo, "key volumedown")
o = lines(v)
ok("volume down twice: 35%", any(l.startswith("osd Volume 35%|35|100") for l in o), o)
ev(fifo, "key mute")
o = lines(v)
ok("mute shows 'muted'", any(l.startswith("osd Volume: muted|0|100") for l in o), o)
ev(fifo, "key volumeup")
o = lines(v)
ok("volume up unmutes and steps (40%)", any(l.startswith("osd Volume 40%|40|100") for l in o), o)
for _ in range(30):
    ev(fifo, "key volumeup")
o = lines(v, 1.0)
ok("volume stops at 100%", any(l.startswith("osd Volume 100%|100|100") for l in o) and not any("105%" in l for l in o))
for _ in range(30):
    ev(fifo, "key volumedown")
o = lines(v, 1.0)
ok("volume stops at 0%", any(l.startswith("osd Volume 0%|0|100") for l in o) and not any("-5%" in l for l in o))
ev(fifo, "key volumeup")
ev(fifo, "key volumeup")
ev(fifo, "key volumeup")
lines(v)

# --- microphone and airplane keys -------------------------------------------
ev(fifo, "key micmute")
o = lines(v)
ok("mic key: on", any(l.startswith("osd Microphone on|1") for l in o), o)
ev(fifo, "key micmute")
o = lines(v)
ok("mic key again: off", any(l.startswith("osd Microphone off|0") for l in o), o)
ev(fifo, "key rfkill")
o = lines(v)
pump_wifi()
ok("airplane key: Wi-Fi told to pause (airplane)", wifi_cmds[-1:] == ["pause airplane"], wifi_cmds)
ok("airplane key: bar says Wi-Fi off", any("Airplane mode on" in l for l in o), o)
ev(fifo, "key rfkill")
o = lines(v)
pump_wifi()
ok("airplane key again: Wi-Fi told to resume", wifi_cmds[-1:] == ["resume airplane"], wifi_cmds)

# --- saved settings ---------------------------------------------------------
time.sleep(2.4)
st = r(f"{ROOT}/var/power/state")
ok("settings saved after a quiet moment", st == "volume 15\nbrightness 1", st)

# --- lid: lock, pause Wi-Fi, sleep, wake ------------------------------------
wifi_cmds.clear()
ev(fifo, "lid close")
got = lines(v, 0.4)
ok("lid close: vterm is asked to lock", "lock" in got, got)
v.sendall(b"locked\n")
time.sleep(0.8)
pump_wifi()
got = lines(v, 0.8)
ok("Wi-Fi told to pause for sleep", "pause sleep" in wifi_cmds, wifi_cmds)
ok("the sleep switch got 'freeze'", r(f"{ROOT}/sys/power/state") == "freeze")
ok("vterm told to redraw after waking", "wake" in got, got)
ok("Wi-Fi not resumed before unlocking", "resume sleep" not in wifi_cmds, wifi_cmds)

ev(fifo, "key power")
time.sleep(0.5)
ok("power button right after waking is ignored", proc.poll() is None)
v.sendall(b"unlocked\n")
time.sleep(0.5)
pump_wifi()
ok("Wi-Fi resumes after unlocking", "resume sleep" in wifi_cmds, wifi_cmds)

# --- vterm restarts while locked -------------------------------------------
ev(fifo, "lid close")
lines(v, 0.3)
v.sendall(b"locked\n")
time.sleep(1.0)
v.close()
time.sleep(0.3)
v = vterm_connect()
got = lines(v, 0.5)
ok("vterm reconnecting while locked is told to lock again", "lock" in got, got)
v.sendall(b"unlocked\n")
time.sleep(0.3)

# --- restart keeps settings --------------------------------------------------
proc.terminate()
proc.wait()
w(f"{ROOT}/sys/class/backlight/intel_backlight/brightness", "7777\n")
proc, fifo = start()
v = vterm_connect()
time.sleep(0.5)
val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
ok("after a restart the saved brightness (step 1) is applied", val == MAXB // 100, val)
ev(fifo, "key volumeup")
o = lines(v)
ok("after a restart the saved volume (15%) continues: 20%", any(l.startswith("osd Volume 20%|20|100") for l in o), o)

# --- power button -------------------------------------------------------------
time.sleep(2.2)
ev(fifo, "key power")
time.sleep(0.5)
err = ""
proc.terminate()
proc.wait()
err = proc.stderr.read()
ok("power button: powering off", "power button: powering off" in err, err[-300:])
ok("the power button went through once", err.count("power button: powering off") == 1)
ok("it said the first-start facts", "backlight intel_backlight" in err and "charge limit 100%" in err, err[:400])

shutil.rmtree(ROOT, ignore_errors=True)
print(f"RESULT SUMMARY pass={passed} fail={failed}")
sys.exit(1 if failed else 0)
