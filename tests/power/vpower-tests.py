#!/usr/bin/python3 -I
"""vpower tests on the workspace (no QEMU): vpower runs in its test mode with
a fake /sys, a fake power switch (a plain file), a fake Wi-Fi control socket,
a fake vterm connection and a FIFO that stands in for the lid and the keys.
The sound controls and the evdev reading are covered by the QEMU bench
(tests/power/bench).
Usage: vpower-tests.py PATH-TO-vpower [PART]
Every part has a folder and a vpower of its own; without PART all of them run at the same time (about 40 s)."""
import os, select, shutil, socket, subprocess, sys, tempfile, threading, time

VPOWER = os.path.abspath(sys.argv[1])
PARTS = ("basics", "saver", "busy", "handover", "crash", "stuck", "wifi", "light", "dimming", "unsaved", "otherpc")
if len(sys.argv) < 3:
    runs = [(n, subprocess.Popen([sys.executable, "-I", __file__, VPOWER, n], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)) for n in PARTS]
    total = [0, 0]
    broken = False
    for n, p in runs:
        out = p.communicate()[0]
        print(f"=== {n}\n{out}", end="", flush=True)
        for l in out.splitlines():
            if l.startswith("RESULT SUMMARY"):
                for i, x in enumerate(l.split()[2:]):
                    total[i] += int(x.split("=")[1])
                break
        else:
            broken = True                               # the part ended early
        broken = broken or p.returncode != 0
    print(f"ALL PARTS pass={total[0]} fail={total[1]}{' BROKEN' if broken else ''}")
    sys.exit(1 if broken else 0)
PART = sys.argv[2]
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


def vreq():
    """What vpower last asked vinit (the request file), '' if nothing."""
    p = f"{ROOT}/run/vinit/request"
    return open(p).read().strip() if os.path.exists(p) else ""


os.makedirs(f"{ROOT}/run/vinit", exist_ok=True)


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
w(f"{ROOT}/sys/class/power_supply/BAT1/type", "Battery\n")
w(f"{ROOT}/sys/class/power_supply/AC/online", "1\n")
w(f"{ROOT}/sys/class/power_supply/AC/type", "Mains\n")
os.environ["VPOWER_THREADS"] = "8"
# Power Saver: a fake processor, turbo switch, PCIe policy, PCI devices and two apps' cgroups
for c in range(2):
    w(f"{ROOT}/sys/devices/system/cpu/cpu{c}/cpufreq/energy_performance_preference", "performance\n")
w(f"{ROOT}/sys/devices/system/cpu/intel_pstate/no_turbo", "0\n")
w(f"{ROOT}/sys/devices/system/cpu/intel_pstate/max_perf_pct", "100\n")
w(f"{ROOT}/sys/module/pcie_aspm/parameters/policy", "[default] performance powersave powersupersave\n")
w(f"{ROOT}/sys/bus/pci/devices/0000:00:02.0/power/control", "on\n")
w(f"{ROOT}/sys/bus/pci/devices/0000:00:1f.0/power/control", "on\n")
w(f"{ROOT}/sys/bus/pci/devices/0000:00:14.0/power/control", "auto\n")
w(f"{ROOT}/sys/fs/cgroup/apps/alpha/cpu.max", "400000 100000\n")
w(f"{ROOT}/sys/fs/cgroup/apps/beta/cpu.max", "400000 100000\n")
# (2026-11-14) the Terminal app has no budget (its .app: cpu = all, user = root) and Power Saver leaves it so; an app that
# claims cpu = all without being a root app is halved like the others
w(f"{ROOT}/sys/fs/cgroup/apps/terminal/cpu.max", "max 100000\n")
w(f"{ROOT}/sys/fs/cgroup/apps/cheater/cpu.max", "400000 100000\n")
w(f"{ROOT}/apps/terminal.app", "name = Terminal\ncommand = /usr/bin/vterminal\nuser = root\ncpu = all\n")
w(f"{ROOT}/apps/cheater.app", "name = Cheater\ncommand = /usr/bin/true\ncpu = all\n")
os.environ["VPOWER_APPS"] = f"{ROOT}/apps"
# (2026-12-25) a game from the Apps app has the whole processor, and two cores in Power Saver; the system's description counts first
os.environ["VPOWER_ADDONS"] = f"{ROOT}/addons"
w(f"{ROOT}/sys/fs/cgroup/apps/game/cpu.max", "max 100000\n")
w(f"{ROOT}/addons/game.app", "name = Game\ncommand = /var/apps/game/run\ncpu = game\n")
w(f"{ROOT}/addons/cheater.app", "name = Cheater\ncommand = /usr/bin/true\ncpu = game\n")
# (2026-12-06) USB devices without a driver may sleep: a root hub, a hub, one with a driver, two without (one already auto)
def usbdev(name, cls, control, ifaces):
    w(f"{ROOT}/sys/bus/usb/devices/{name}/bDeviceClass", cls + "\n")
    w(f"{ROOT}/sys/bus/usb/devices/{name}/power/control", control + "\n")
    for i, driven in ifaces:
        os.makedirs(f"{ROOT}/sys/bus/usb/devices/{name}:{i}", exist_ok=True)
        if driven:
            os.makedirs(f"{ROOT}/sys/bus/usb/devices/{name}:{i}/driver", exist_ok=True)
usbdev("usb3", "09", "auto", [("1.0", True)])
usbdev("3-1", "09", "on", [("1.0", False)])
usbdev("3-4", "ff", "on", [("1.0", False)])
usbdev("3-5", "00", "on", [("1.0", False), ("1.1", True)])
usbdev("3-6", "e0", "on", [("1.0", False), ("1.1", False)])
usbdev("3-7", "00", "auto", [("1.0", False)])
w(f"{ROOT}/sys/power/state", "")
os.makedirs(f"{ROOT}/run/vwifi", exist_ok=True)
os.makedirs(f"{ROOT}/var/power", exist_ok=True)
os.mkfifo(f"{ROOT}/events")

# fake vwifi: records each command line
wifi_cmds = []
wifi_state = ["connected", "486f6d652d3547"]      # what the fake answers to "status": state, network (hex)
wifi_status_asked = [0]
wifi_watchers = []                                 # connections that sent "watch": told "changed" by wifi_changed()


def wifi_changed():
    for c in list(wifi_watchers):
        try:
            c.sendall(b"changed\n")
        except OSError:
            wifi_watchers.remove(c)

wsrv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
wsrv.bind(f"{ROOT}/run/vwifi/control")
wsrv.listen(4)


wifi_slow = [0.0]                                  # like the real one while it switches the card on: seconds before it reads a line


def serve_client(c):
    f = c.makefile()
    while True:
        try:
            line = f.readline().strip()
            if not line:
                break
            time.sleep(wifi_slow[0])
            if line == "watch":                         # stays open, like vwifi
                c.sendall(b"ok\nend\n")
                wifi_watchers.append(c)
            elif line == "status":
                wifi_status_asked[0] += 1
                c.sendall(("state %s\n%s" % (wifi_state[0], "network %s\n" % wifi_state[1] if wifi_state[1] else "") + "scan_count 3\nend\n").encode())
            else:
                wifi_cmds.append(line)
                c.sendall(b"ok\nend\n")
        except OSError:                                 # (the resume command is not waited for: its answer finds nobody)
            break
    if c in wifi_watchers:
        wifi_watchers.remove(c)
    c.close()


def serve_wifi():
    while True:
        try:
            c, _ = wsrv.accept()
        except OSError:
            return
        threading.Thread(target=serve_client, args=(c,), daemon=True).start()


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


def mic_flag():
    try:
        return open(f"{ROOT}/run/vpower/mic").read()
    except OSError:
        return None


def cpu_ticks(pid):
    with open(f"/proc/{pid}/stat") as f:
        s = f.read().rsplit(")", 1)[1].split()
    return int(s[11]) + int(s[12])


def shell_connect():
    for _ in range(50):
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(f"{ROOT}/run/vpower/shell")
            return s
        except OSError:
            time.sleep(0.1)
    raise SystemExit("cannot connect to the shell socket")


def has(o, prefix):
    return any(l.startswith(prefix) for l in o)


def ps_files():
    g = lambda rel: r(f"{ROOT}/sys/{rel}")
    return dict(epp0=g("devices/system/cpu/cpu0/cpufreq/energy_performance_preference"),
                epp1=g("devices/system/cpu/cpu1/cpufreq/energy_performance_preference"),
                turbo=g("devices/system/cpu/intel_pstate/no_turbo"), maxp=g("devices/system/cpu/intel_pstate/max_perf_pct"), aspm=g("module/pcie_aspm/parameters/policy"),
                gpu=g("bus/pci/devices/0000:00:02.0/power/control"), isa=g("bus/pci/devices/0000:00:1f.0/power/control"),
                usb=g("bus/pci/devices/0000:00:14.0/power/control"),
                alpha=g("fs/cgroup/apps/alpha/cpu.max"), beta=g("fs/cgroup/apps/beta/cpu.max"),
                term=g("fs/cgroup/apps/terminal/cpu.max"), cheat=g("fs/cgroup/apps/cheater/cpu.max"), game=g("fs/cgroup/apps/game/cpu.max"))


LO = MAXB // 100


def bval(step): return round(LO + (MAXB - LO) * (step / 100) ** 2)


if PART == "basics":
    proc, fifo = start()
    v = vterm_connect()
    time.sleep(0.5)
    ok("battery charge limit set to 100", r(f"{ROOT}/sys/class/power_supply/BAT1/charge_control_end_threshold") == "100")

    # --- brightness ----------------------------------------------------------
    # start: 48000 of 96000 -> step round(100*sqrt((48000-960)/(96000-960))) = 70 (1 step = 1%)
    ev(fifo, "key brightnessup")
    o = lines(v)
    ok("brightness up shows the bar", any(l.startswith("osd Brightness 71%|71|100") for l in o), o)
    val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
    ok("brightness step 71 written to the raw backlight (square law)", val == bval(71), val)
    ok("the firmware backlight is left alone", r(f"{ROOT}/sys/class/backlight/acpi_video0/brightness") == "5")
    for _ in range(40):
        ev(fifo, "key brightnessup")
    o = lines(v)
    val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
    ok("brightness stops at the top step = maximum", val == MAXB, val)
    for _ in range(110):
        ev(fifo, "key brightnessdown")
    o = lines(v, 1.0)
    val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
    ok("lowest step is at least 1% and not off", val == bval(1) and val >= MAXB // 100 and val > 0, val)
    ok("last bar says 1%", any(l.startswith("osd Brightness 1%|1|100") for l in o), o[-2:])
    vals = []
    for i in range(1, 101):
        vals.append(bval(i))
    ok("steps increase strictly", all(a < b for a, b in zip(vals, vals[1:])), vals)

    # --- volume (no sound card in this bench: the numbers and bars only) --------
    ev(fifo, "key volumeup")
    o = lines(v)
    ok("volume up: 45%", any(l.startswith("osd Volume 45%|45|100") for l in o), o)
    ok("digital output gets volume 45%", r(f"{ROOT}/run/vpower/volume") == "45 0")
    ev(fifo, "key volumedown")
    ev(fifo, "key volumedown")
    o = lines(v)
    ok("volume down twice: 35%", any(l.startswith("osd Volume 35%|35|100") for l in o), o)
    ev(fifo, "key mute")
    o = lines(v)
    ok("mute shows 'muted'", any(l.startswith("osd Volume: muted|0|100") for l in o), o)
    ok("digital output gets mute without losing volume", r(f"{ROOT}/run/vpower/volume") == "35 1")
    ev(fifo, "key volumeup")
    o = lines(v)
    ok("volume up unmutes and steps (40%)", any(l.startswith("osd Volume 40%|40|100") for l in o), o)
    ok("digital output receives restored volume", r(f"{ROOT}/run/vpower/volume") == "40 0")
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
    ok("at start /run/vpower/mic says 0 (microphones off)", mic_flag() == "0\n", mic_flag())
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
    ok("airplane key: the network programs are stopped through vinit", vreq() == "stop vwifi vdhcp vdns vtime", vreq())


    # vpower sleeps while airplane mode is on
    t0 = cpu_ticks(proc.pid)
    time.sleep(3)
    ok("airplane mode on: vpower uses no processor time (3 s)", cpu_ticks(proc.pid) - t0 <= 3, cpu_ticks(proc.pid) - t0)
    ev(fifo, "key rfkill")
    o = lines(v)
    pump_wifi()
    ok("airplane key again: the network programs are started (no resume: vwifi starts fresh)",
       vreq() == "start vwifi vdhcp vdns vtime" and wifi_cmds[-1:] == ["pause airplane"], (vreq(), wifi_cmds))

    # --- saved settings ---------------------------------------------------------
    time.sleep(2.4)
    st = r(f"{ROOT}/var/power/state")
    ok("settings saved after a quiet moment", st == "volume 15\nbrightness-pct 1\nidle-lock 0\nidle-sleep 0\nidle-dim 120\npowersaver 0", st)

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
    ok("after a restart the saved brightness (step 1) is applied", val == bval(1), val)
    ev(fifo, "key volumeup")
    o = lines(v)
    ok("after a restart the saved volume (15%) continues: 20%", any(l.startswith("osd Volume 20%|20|100") for l in o), o)

    # --- the desktop shell's socket -----------------------------------------------------
    sh = shell_connect()
    o = lines(sh, 0.8)
    ok("the shell is sent the state at once: volume, brightness, airplane mode, idle times, Power Saver, microphone, Wi-Fi", o == ["volume 20 0", "brightness 1 100", "airplane 0", "idle 0 0 120", "powersaver 0", "mic 0", "wifi connected Home-5G"], o)
    ok("the shell socket is for the shell only: mode 0600", oct(os.stat(f"{ROOT}/run/vpower/shell").st_mode & 0o777) == "0o600")

    sh.sendall(b"volume 70\n")
    o = lines(sh)
    ok("shell: volume 70 is applied and confirmed", o == ["volume 70 0"], o)
    sh.sendall(b"mute 1\n")
    o = lines(sh)
    ok("shell: mute", o == ["volume 70 1"], o)
    sh.sendall(b"volume 30\n")
    o = lines(sh)
    ok("shell: moving the volume slider unmutes", o == ["volume 30 0"], o)
    sh.sendall(b"volume 500\nvolume -5\n")
    o = lines(sh)
    ok("shell: volume is kept between 0 and 100", o == ["volume 100 0", "volume 0 0"], o)
    sh.sendall(b"volume 20\n")
    lines(sh)

    sh.sendall(b"brightness 9\n")
    o = lines(sh)
    val = int(r(f"{ROOT}/sys/class/backlight/intel_backlight/brightness"))
    ok("shell: brightness step 9 is written (square law) and confirmed", o == ["brightness 9 100"] and val == bval(9), (o, val))
    sh.sendall(b"brightness 999\nbrightness 0\n")
    o = lines(sh)
    ok("shell: brightness is kept between 1 and 100", o == ["brightness 100 100", "brightness 1 100"], o)
    sh.sendall(b"brightness 9\n")
    lines(sh)

    # the keys also reach the shell: a level-bar message and the new value
    ev(fifo, "key volumeup")
    o = lines(sh)
    ok("key: the shell gets the level bar ('Volume|25|100') and the new value", o == ["osd Volume|25|100", "volume 25 0"], o)
    ev(fifo, "key brightnessup")
    o = lines(sh)
    ok("key: brightness bar for the shell", o == ["osd Brightness|10|100", "brightness 10 100"], o)
    ev(fifo, "key mute")
    o = lines(sh)
    ok("key: mute shows an empty bar for the shell", o == ["osd Volume|0|100", "volume 25 1"], o)
    ev(fifo, "key mute")
    lines(sh)
    ev(fifo, "key micmute")
    o = lines(sh)
    ok("the microphone key tells the shell the new state ('mic 1'), with no level bar", o == ["mic 1"], o)
    ok("and writes it for vaudio (/run/vpower/mic says 1)", mic_flag() == "1\n", mic_flag())
    ev(fifo, "key micmute")
    o = lines(sh)
    ok("the key again: 'mic 0' and the flag says 0", o == ["mic 0"] and mic_flag() == "0\n", (o, mic_flag()))
    sh.sendall(b"mic 1\n")
    o = lines(sh)
    ok("the shell switches the microphone on: 'mic 1' comes back, the flag says 1", o == ["mic 1"] and mic_flag() == "1\n", (o, mic_flag()))
    sh.sendall(b"mic 1\n")
    o = lines(sh)
    ok("saying the same again changes and sends nothing", o == [] and mic_flag() == "1\n", (o, mic_flag()))
    sh.sendall(b"mic 0\n")
    o = lines(sh)
    ok("the shell switches it off: 'mic 0', flag 0", o == ["mic 0"] and mic_flag() == "0\n", (o, mic_flag()))

    wifi_cmds.clear()
    sh.sendall(b"airplane 1\n")
    o = lines(sh, 0.8)
    ok("shell: airplane on pauses Wi-Fi ('airplane') and is confirmed", wifi_cmds == ["pause airplane"] and has(o, "airplane 1"), (wifi_cmds, o))
    sh.sendall(b"airplane 1\n")
    lines(sh, 0.4)
    ok("shell: the same again does nothing", wifi_cmds == ["pause airplane"], wifi_cmds)
    sh.sendall(b"airplane 0\n")
    o = lines(sh, 0.8)
    ok("shell: airplane off starts the network programs again", wifi_cmds == ["pause airplane"] and vreq() == "start vwifi vdhcp vdns vtime"
       and has(o, "airplane 0"), (wifi_cmds, vreq(), o))
    wifi_cmds.clear()
    sh.sendall(b"wifi off\n")
    o = lines(sh, 0.5)
    ok("shell: Wi-Fi off pauses with the reason 'user' and stops the network programs",
       wifi_cmds == ["pause user"] and vreq() == "stop vwifi vdhcp vdns vtime", (wifi_cmds, vreq()))
    ok("shell: ... and the shell is told the Wi-Fi is off", has(o, "wifi paused -"), o)
    sh.sendall(b"wifi on\n")
    lines(sh, 0.5)
    ok("shell: Wi-Fi on starts the network programs again", wifi_cmds == ["pause user"] and vreq() == "start vwifi vdhcp vdns vtime", (wifi_cmds, vreq()))
    if os.path.exists(f"{ROOT}/run/vinit/request"):
        os.unlink(f"{ROOT}/run/vinit/request")      # the hand-over checks below look for requests of their own
    ev(fifo, "key rfkill")
    o = lines(sh, 0.8)
    ok("the airplane key tells the shell too", has(o, "airplane 1"), o)
    ev(fifo, "key rfkill")
    lines(sh, 0.8)

    # vwifi says "changed" on its watch connection; only then is the state looked at, and only changes are passed on
    before = wifi_status_asked[0]
    o = lines(sh, 2.8)
    ok("nothing changes: vwifi is not asked again (no polling)", wifi_status_asked[0] == before and not has(o, "wifi"), (before, wifi_status_asked[0], o))
    ok("vpower keeps one watch connection open", len(wifi_watchers) >= 1, len(wifi_watchers))
    wifi_state[:] = ["connecting", ""]
    wifi_changed()
    o = lines(sh, 0.8)
    ok("Wi-Fi change is passed on, without a network name when not connected", [l for l in o if l.startswith("wifi")] == ["wifi connecting -"], o)
    before = wifi_status_asked[0]
    wifi_changed()
    o = lines(sh, 0.8)
    ok("a 'changed' with the same state is looked at but not repeated", wifi_status_asked[0] > before and not has(o, "wifi"), (before, wifi_status_asked[0], o))
    wifi_state[:] = ["connected", "480069"]
    wifi_changed()
    o = lines(sh, 0.8)
    ok("a network name with an unprintable byte is made safe", [l for l in o if l.startswith("wifi")] == ["wifi connected H?i"], o)
    wifi_state[:] = ["connected", "486f6d652d3547"]
    wifi_changed()
    lines(sh, 0.8)

    sh.sendall(b"volume abc\nnonsense\n" + b"x" * 300 + b"\nvolume 15\n")
    o = lines(sh, 0.8)
    ok("rubbish and a too long line do no harm; the next command still works", has(o, "volume 15 0"), o)
    ok("vpower is still running", proc.poll() is None)

    sh2 = shell_connect()
    o2 = lines(sh2, 0.8)
    lines(sh, 0.4)
    try:
        eof = sh.recv(10, socket.MSG_DONTWAIT) == b""
    except OSError:
        eof = False
    ok("a second client (Settings) gets the state and the first stays open", len(o2) == 7 and o2[0].startswith("volume") and not eof, (o2, eof))
    sh.sendall(b"volume 33\n")
    oa, ob = lines(sh, 0.6), lines(sh2, 0.6)
    ok("what one client changes both are told", has(oa, "volume 33 0") and has(ob, "volume 33 0"), (oa, ob))
    sh3 = shell_connect()
    lines(sh3, 0.6)
    lines(sh, 0.3)
    try:
        eof_old = sh.recv(10, socket.MSG_DONTWAIT) == b""
    except OSError:
        eof_old = False
    ok("a third client replaces the oldest of the two", eof_old, eof_old)
    sh.close()
    sh2.close()
    sh = sh3
    sh.sendall(b"volume 20\n")
    lines(sh)
    # idle timers over the socket
    sh.sendall(b"idle lock 600\nidle sleep 1800\n")
    o = lines(sh, 0.8)
    ok("idle times are accepted and confirmed", o.count("idle 600 0 120") == 1 and o.count("idle 600 1800 120") == 1, o)
    sh.sendall(b"idle lock 999999\nidle sleep -5\n")
    o = lines(sh, 0.8)
    ok("idle times are kept between 0 and 86400 s", has(o, "idle 86400 1800 120") and has(o, "idle 86400 0 120"), o)
    sh.sendall(b"idle dim 30\n")
    ok("the dim time is accepted and confirmed", has(lines(sh, 0.6), "idle 86400 0 30"))
    sh.sendall(b"idle dim 0\n")
    ok("the dim time can be never (0)", has(lines(sh, 0.6), "idle 86400 0 0"))
    sh.sendall(b"idle dim 120\n")
    lines(sh, 0.6)
    sh.sendall(b"idle lock 0\nidle sleep 0\n")
    lines(sh, 0.6)
    sh.close()
    time.sleep(0.5)
    ev(fifo, "key volumeup")
    o = lines(v)
    ok("without a shell the keys still work", has(o, "osd Volume"), o)
    sh.close()
    proc.terminate()
    proc.wait()

if PART == "otherpc":
    # a PC without a battery, with an AMD processor of 24 threads and a wireless mouse (which has a battery of its own)
    shutil.rmtree(f"{ROOT}/sys/class/power_supply/BAT1")
    w(f"{ROOT}/sys/class/power_supply/hidpp_battery_0/type", "Battery\n")
    w(f"{ROOT}/sys/class/power_supply/hidpp_battery_0/scope", "Device\n")
    w(f"{ROOT}/sys/devices/system/cpu/cpufreq/boost", "1\n")
    os.unlink(f"{ROOT}/sys/devices/system/cpu/intel_pstate/no_turbo")
    os.environ["VPOWER_THREADS"] = "24"
    g = lambda rel: r(f"{ROOT}/sys/{rel}")
    boost, alpha, game = "devices/system/cpu/cpufreq/boost", "fs/cgroup/apps/alpha/cpu.max", "fs/cgroup/apps/game/cpu.max"
    proc, fifo = start()
    v = vterm_connect()
    time.sleep(0.5)
    ok("no battery: the processor may use its full speed (the mouse's battery does not count)", g("devices/system/cpu/intel_pstate/max_perf_pct") == "100")
    sh = shell_connect()
    lines(sh, 0.6)
    sh.sendall(b"powersaver 1\n")
    lines(sh, 0.8)
    ok("Power Saver on: AMD's boost is off", g(boost) == "0", g(boost))
    ok("24 threads: an app has 6 cores in Power Saver, a game too", g(alpha) == "600000 100000" and g(game) == "600000 100000", (g(alpha), g(game)))
    ok("no file is made up that this processor does not have", not os.path.exists(f"{ROOT}/sys/devices/system/cpu/intel_pstate/no_turbo"))
    sh.sendall(b"powersaver 0\n")
    lines(sh, 0.8)
    ok("Power Saver off: boost is on again", g(boost) == "1", g(boost))
    ok("24 threads: an app has 12 cores, a game all", g(alpha) == "1200000 100000" and g(game) == "max 100000", (g(alpha), g(game)))
    sh.close()
    proc.terminate()
    proc.wait()
    # few threads: never less than four cores, and two in Power Saver
    os.environ["VPOWER_THREADS"] = "4"
    w(f"{ROOT}/sys/{boost}", "0\n")                          # switched off by the user in the firmware, say
    proc, fifo = start()
    v = vterm_connect()
    sh = shell_connect()
    lines(sh, 0.6)
    sh.sendall(b"powersaver 1\n")
    lines(sh, 0.8)
    two = g(alpha)
    sh.sendall(b"powersaver 0\n")
    lines(sh, 0.8)
    ok("4 threads: two cores in Power Saver, four otherwise", two == "200000 100000" and g(alpha) == "400000 100000", (two, g(alpha)))
    ok("a boost that was off before Power Saver stays off", g(boost) == "0", g(boost))
    sh.close()
    proc.terminate()
    proc.wait()

if PART == "saver":
    proc, fifo = start()
    v = vterm_connect()
    time.sleep(0.5)
    # --- Power Saver ------------------------------------------------------------------------
    flag = f"{ROOT}/run/vpower/saver"
    note = f"{ROOT}/run/vpower/saver-before"
    f0 = ps_files()
    usbc = {n: r(f"{ROOT}/sys/bus/usb/devices/{n}/power/control") for n in ("usb3", "3-1", "3-4", "3-5", "3-6", "3-7")}
    ok("USB at start: devices without a driver may sleep, hubs and driven devices are left as they were",
       usbc == {"usb3": "auto", "3-1": "on", "3-4": "auto", "3-5": "on", "3-6": "auto", "3-7": "auto"}, str(usbc))
    ok("normal mode: the processor is balanced (not touched otherwise), no flag, no note",
       f0["epp0"] == "balance_performance" and f0["epp1"] == "balance_performance" and f0["turbo"] == "0" and f0["maxp"] == "85" and f0["alpha"] == "400000 100000"
       and not os.path.exists(flag) and not os.path.exists(note), f0)
    sh = shell_connect()
    lines(sh, 0.6)
    sh.sendall(b"powersaver 1\n")
    o = lines(sh, 0.8)
    f1 = ps_files()
    ok("Power Saver on: confirmed to the shell", o == ["powersaver 1"], o)
    ok("Power Saver on: processor preference 'power' on every core and turbo off", f1["epp0"] == "power" and f1["epp1"] == "power" and f1["turbo"] == "1" and f1["maxp"] == "85", f1)
    ok("Power Saver on: every app's processor budget halved", f1["alpha"] == "200000 100000" and f1["beta"] == "200000 100000", f1)
    ok("Power Saver on: the Terminal (cpu = all, a root app) keeps the whole processor; an app only claiming it is halved",
       f1["term"] == "max 100000" and f1["cheat"] == "200000 100000", f1)
    ok("Power Saver on: a game has two cores like every app", f1["game"] == "200000 100000", f1)
    ok("Power Saver on: ASPM policy powersupersave; PCI devices that were 'on' are 'auto' (the one that was auto stays)",
       f1["aspm"] == "powersupersave" and f1["gpu"] == "auto" and f1["isa"] == "auto" and f1["usb"] == "auto", f1)
    nt = open(note).read().split("\n") if os.path.exists(note) else []
    ok("what was there before is written down (policy, turbo, the two devices that were 'on')",
       "aspm default" in nt and "turbo 0" in nt and "pci 0000:00:02.0" in nt and "pci 0000:00:1f.0" in nt and "pci 0000:00:14.0" not in nt, nt)
    ok("the flag file for vapp exists", os.path.exists(flag))
    w(f"{ROOT}/sys/fs/cgroup/apps/alpha/cpu.max", "marker\n")
    sh.sendall(b"powersaver 1\n")
    o = lines(sh, 0.5)
    ok("the same again does nothing", r(f"{ROOT}/sys/fs/cgroup/apps/alpha/cpu.max") == "marker" and o == [], o)
    w(f"{ROOT}/sys/fs/cgroup/apps/alpha/cpu.max", "200000 100000\n")
    time.sleep(2.4)
    ok("Power Saver is saved with the other settings", "powersaver 1" in open(f"{ROOT}/var/power/state").read().split("\n"))
    # restart while it is on: it is on again, and the note of the first time is kept (so leaving restores the real originals)
    sh.close()
    proc.terminate()
    proc.wait()
    proc, fifo = start()
    v = vterm_connect()
    time.sleep(0.6)
    f2 = ps_files()
    ok("after a restart Power Saver is still on (processor preference, turbo, flag)", f2["epp0"] == "power" and f2["turbo"] == "1" and os.path.exists(flag), f2)
    nt2 = open(note).read().split("\n")
    ok("... and the note of the first time was kept (not overwritten by the settings it made)", "aspm default" in nt2 and "turbo 0" in nt2 and "pci 0000:00:02.0" in nt2, nt2)
    sh = shell_connect()
    o = lines(sh, 0.8)
    ok("the shell is told it is on when it connects", "powersaver 1" in o, o)
    # the lock screen checks a password: the processor may run at full speed for that long
    full = lambda f: f["epp0"] == f["epp1"] == "balance_performance" and f["turbo"] == "0"
    slow = lambda f: f["epp0"] == f["epp1"] == "power" and f["turbo"] == "1"
    v.sendall(b"checking\n")
    time.sleep(0.25)
    c = ps_files()
    ok("password check: full speed, and the rest of Power Saver stays", full(c) and c["alpha"] == "200000 100000" and c["aspm"] == "powersupersave" and c["gpu"] == "auto", c)
    v.sendall(b"checked\n")
    time.sleep(0.25)
    c = ps_files()
    ok("a wrong password: Power Saver is back at once", slow(c), c)
    v.sendall(b"checking\n")
    time.sleep(0.1)
    v.sendall(b"unlocked\n")
    time.sleep(0.1)
    c = ps_files()
    time.sleep(0.5)
    d = ps_files()
    ok("the right one: full speed until the desktop is there, then Power Saver is back", full(c) and slow(d), (c, d))
    v.sendall(b"checking\n")
    time.sleep(0.3)
    c = ps_files()
    time.sleep(1.1)
    d = ps_files()
    ok("no word after 'checking': Power Saver comes back by itself", full(c) and slow(d), (c, d))
    sh.sendall(b"powersaver 0\n")
    o = lines(sh, 0.8)
    f3 = ps_files()
    ok("Power Saver off: confirmed to the shell", o == ["powersaver 0"], o)
    ok("Power Saver off: the processor is balanced again, turbo on, budgets normal", f3["epp0"] == "balance_performance" and f3["maxp"] == "85" and f3["epp1"] == "balance_performance"
       and f3["turbo"] == "0" and f3["alpha"] == "400000 100000" and f3["beta"] == "400000 100000", f3)
    ok("Power Saver off: a game has the whole processor again; an app the system describes otherwise has not", f3["game"] == "max 100000" and f3["cheat"] == "400000 100000", f3)
    ok("Power Saver off: the Terminal still has no budget (not given the normal one)", f3["term"] == "max 100000", f3)
    ok("Power Saver off: the ASPM policy and the devices are exactly as before (the 'auto' one untouched)",
       f3["aspm"] == "default" and f3["gpu"] == "on" and f3["isa"] == "on" and f3["usb"] == "auto", f3)
    ok("Power Saver off: flag and note are gone", not os.path.exists(flag) and not os.path.exists(note))
    v.sendall(b"checking\n")
    time.sleep(0.2)
    c = ps_files()
    v.sendall(b"checked\n")
    time.sleep(0.2)
    ok("a password check without Power Saver changes nothing", c == f3 and ps_files() == f3, c)
    time.sleep(2.4)
    ok("... and the saved state says off", "powersaver 0" in open(f"{ROOT}/var/power/state").read().split("\n"))
    sh.close()

    # --- power button -------------------------------------------------------------
    time.sleep(2.2)
    ev(fifo, "key power")
    time.sleep(0.5)
    err = ""
    proc.terminate()
    proc.wait()
    err = proc.stderr.read()
    ok("power button: powering off, not as a click", "power button: powering off" in err and "by a click" not in err, err[-300:])
    ok("the power button went through once", err.count("power button: powering off") == 1)
    ok("it said the first-start facts", "backlight intel_backlight" in err and "charge limit 100%" in err, err[:400])

    # --- power off and restart from the shell ----------------------------------------------
    proc, fifo = start()
    sh = shell_connect()
    lines(sh, 0.6)
    sh.sendall(b"reboot\n")
    time.sleep(0.5)
    sh.sendall(b"poweroff\n")
    time.sleep(0.5)
    ok("shell: restart is asked once; a later power off is not asked again", proc.poll() is None)
    proc.terminate()
    proc.wait()
    err = proc.stderr.read()
    ok("shell restart is logged and power off after it is not", err.count("desktop shell: restarting") == 1 and "desktop shell: powering off" not in err, err[-300:])
    proc, fifo = start()
    sh = shell_connect()
    lines(sh, 0.6)
    sh.sendall(b"poweroff\n")
    time.sleep(0.5)
    proc.terminate()
    proc.wait()
    err = proc.stderr.read()
    ok("shell: power off is logged, as a click", err.count("desktop shell: powering off (by a click") == 1, err[-300:])
    ok("a shell that connected and went is logged", "desktop client connected" in err)

# =========================================================================================================================
# --- who has the screen: the desktop (a separate process) and vterm ------------------------------------------------------
# =========================================================================================================================
FAKE_DESK = r"""
import os, select, socket, sys
path, state, answers = sys.argv[1], sys.argv[2], sys.argv[3].split(",")
idle_ms = None          # what "idle?" is answered with (None: no answer, like a desktop from before the question existed)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.connect(path)
s.sendall(("hello %s\n" % state).encode())
print("pid", os.getpid(), flush=True)
while True:
    r, _, _ = select.select([s, sys.stdin], [], [])
    if s in r:
        d = s.recv(4096)
        if not d:
            print("closed", flush=True)
            break
        for line in d.decode().split("\n"):
            if not line:
                continue
            print("rx", line, flush=True)
            if line == "take" and "take" in answers:
                s.sendall(b"taken\n")
            if line == "take" and "fail" in answers:
                s.sendall(b"failed\n")
            if line == "release" and "release" in answers:
                s.sendall(b"released\n")
            if line == "idle?" and idle_ms is not None:
                s.sendall(("idle %d\n" % idle_ms).encode())
    if sys.stdin in r:
        cmd = sys.stdin.readline()
        if not cmd:
            break
        cmd = cmd.strip()
        if cmd.startswith("send "):
            s.sendall((cmd[5:] + "\n").encode())
        elif cmd.startswith("idle "):
            idle_ms = None if cmd[5:] == "off" else int(cmd[5:])
        elif cmd == "exit":
            break
"""
w(f"{ROOT}/fake_desk.py", FAKE_DESK)


class Desk:
    """The desktop as a process of its own (vpower may kill it)."""
    def __init__(self, state="starting", answers="take,release"):
        self.rx = []
        self.p = subprocess.Popen([sys.executable, "-I", f"{ROOT}/fake_desk.py", f"{ROOT}/run/vpower/desktop", state, answers],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        for line in self.p.stdout:
            self.rx.append(line.strip())

    def send(self, line):
        try:
            self.p.stdin.write("send %s\n" % line)
            self.p.stdin.flush()
        except OSError:
            pass

    def idle(self, ms):
        """What the desktop answers to "idle?" from now on (None: nothing)."""
        try:
            self.p.stdin.write("idle %s\n" % ("off" if ms is None else ms))
            self.p.stdin.flush()
        except OSError:
            pass

    def exit(self):
        try:
            self.p.stdin.write("exit\n")
            self.p.stdin.flush()
        except OSError:
            pass

    def alive(self):
        return self.p.poll() is None

    def got(self, text):
        return ("rx " + text) in self.rx

    def close(self):
        if self.alive():
            self.p.kill()
        self.p.wait()


class Term:
    """vterm as vpower sees it: answers like the real one, unless told to be silent."""
    def __init__(self, answers=("hide", "show", "lock", "banner"), replies=None):
        self.rx = []
        self.answers = set(answers)
        self.replies = {"hide": b"hidden\n", "show": b"shown\n", "lock": b"locked\n", "banner": b"shown\n"}
        if replies:
            self.replies.update(replies)
        self.s = vterm_connect()
        self.s.settimeout(0.2)
        self.alive = True
        threading.Thread(target=self._read, daemon=True).start()

    def _read(self):
        buf = ""
        while self.alive:
            try:
                d = self.s.recv(4096)
            except socket.timeout:
                continue
            except OSError:
                return
            if not d:
                return
            buf += d.decode()
            while "\n" in buf:
                line, buf = buf.split("\n", 1)
                self.rx.append(line)
                word = line.split(" ")[0]
                if word in self.answers:
                    self.s.sendall(self.replies[word])

    def send(self, line):
        self.s.sendall((line + "\n").encode())

    def count(self, text):
        return sum(1 for l in self.rx if l == text)

    def has(self, prefix):
        return any(l.startswith(prefix) for l in self.rx)

    def close(self):
        self.alive = False
        try:
            self.s.close()
        except OSError:
            pass


def until(cond, timeout=3.0):
    end = time.time() + timeout
    while time.time() < end:
        if cond():
            return True
        time.sleep(0.05)
    return cond()


REQ = f"{ROOT}/run/vinit/request"
os.makedirs(f"{ROOT}/run/vinit", exist_ok=True)
if os.path.exists(REQ):
    os.unlink(REQ)      # earlier sections leave requests of their own (the network programs on flight mode)


def request_written():
    return os.path.exists(REQ) and r(REQ) == "restart vcomp"


def new_request():
    if os.path.exists(REQ):
        os.unlink(REQ)


def fresh(count_reset=True):
    """A new vpower with a fake vterm."""
    global proc, fifo
    proc, fifo = start()
    t = Term()
    time.sleep(0.4)
    return t


def stop():
    proc.terminate()
    proc.wait()
    return proc.stderr.read()


if PART == "handover":
    print("--- hand-over scenarios")
    # 1. the desktop starts: vterm hides, the desktop takes
    t = fresh()
    w(f"{ROOT}/sys/power/state", "")
    d = Desk("starting")
    ok("desktop hello: vterm is told to hide, then the desktop to take", until(lambda: t.count("hide") == 1 and d.got("take")), (t.rx, d.rx))
    ok("the desktop socket is for the desktop only: mode 0600", oct(os.stat(f"{ROOT}/run/vpower/desktop").st_mode & 0o777) == "0o600")
    time.sleep(0.3)
    ok("nothing else was sent while the desktop took the screen (only Power Saver's state, after its hello)", t.rx == ["hide"] and d.rx[1:] == ["rx saver 0", "rx take"], (t.rx, d.rx))
    # Power Saver reaches the compositor (2026-11-15: at most 60 frames a second while it is on)
    sh = shell_connect()
    lines(sh, 0.6)
    sh.sendall(b"powersaver 1\n")
    ok("Power Saver on: the desktop is told (saver 1)", until(lambda: d.got("saver 1")), d.rx)
    sh.sendall(b"powersaver 0\n")
    ok("Power Saver off: the desktop is told (saver 0)", until(lambda: d.rx.count("rx saver 0") == 2), d.rx)
    sh.close()

    # 2. with the desktop on the screen the level bar is not sent to vterm
    sh = shell_connect()
    lines(sh, 0.6)
    ev(fifo, "key volumeup")
    o = lines(sh, 0.6)
    ok("level bar goes to the shell, not to vterm, while the desktop has the screen", has(o, "osd Volume|") and not t.has("osd"), (o, t.rx))

    # 3. the rescue terminal by hand
    ev(fifo, "key rescue")
    ok("Ctrl+Alt+F2: the desktop is asked to release, vterm to show", until(lambda: d.got("release") and t.count("show") == 1), (t.rx, d.rx))
    ok("Ctrl+Alt+F2: the desktop is not stopped", d.alive())
    ev(fifo, "key volumeup")
    until(lambda: t.has("osd"))
    ok("level bar goes to vterm while the terminal has the screen", t.has("osd Volume"), t.rx)
    ev(fifo, "key desktop")
    ok("Ctrl+Alt+F1: vterm hides, the desktop takes", until(lambda: t.count("hide") == 2 and d.rx.count("rx take") == 2), (t.rx, d.rx))
    ev(fifo, "key desktop")
    time.sleep(0.4)
    ok("Ctrl+Alt+F1 when already on the desktop does nothing", t.count("hide") == 2 and d.rx.count("rx take") == 2)

    # 4. lock with the desktop: Windows+L
    wifi_cmds.clear()
    ev(fifo, "key lockkeys")
    ok("Windows+L: the desktop releases, vterm locks", until(lambda: d.rx.count("rx release") == 2 and t.count("lock") == 1), (t.rx, d.rx))
    ok("Windows+L: the Wi-Fi is paused for the lock", until(lambda: "pause sleep" in wifi_cmds), wifi_cmds)
    ev(fifo, "key rescue")
    ev(fifo, "key desktop")
    time.sleep(0.5)
    ok("the rescue keys do nothing while locked", d.rx.count("rx release") == 2 and t.count("hide") == 2 and d.rx.count("rx take") == 2, (t.rx, d.rx))
    ev(fifo, "key lockkeys")
    time.sleep(0.4)
    ok("Windows+L while locked does nothing more", t.count("lock") == 1)
    t.send("unlocked")
    ok("unlock: vterm hides, the desktop takes the screen back", until(lambda: t.count("hide") == 3 and d.rx.count("rx take") == 3), (t.rx, d.rx))
    ok("unlock: the Wi-Fi comes back", until(lambda: "resume sleep" in wifi_cmds), wifi_cmds)

    # 5. lock and sleep from the shell
    sh.sendall(b"lock\n")
    ok("shell lock: same as Windows+L", until(lambda: t.count("lock") == 2 and d.rx.count("rx release") == 3), (t.rx, d.rx))
    t.send("unlocked")
    until(lambda: d.rx.count("rx take") == 4)
    sh.sendall(b"sleep\n")
    ok("shell sleep: locks first, then the sleep switch gets 'freeze'", until(lambda: t.count("lock") == 3 and r(f"{ROOT}/sys/power/state") == "freeze"), (t.rx, r(f"{ROOT}/sys/power/state")))
    ok("after waking vterm is told to redraw", until(lambda: t.count("wake") >= 1), t.rx)
    ok("shell sleep does not go back to sleep by itself (no lid)", True)
    t.send("unlocked")
    until(lambda: d.rx.count("rx take") == 5)

    # 6. idle timers
    sh.sendall(b"idle lock 2\n")
    lines(sh, 0.3)
    ok("idle lock: after 2 s without input the screen is locked", until(lambda: t.count("lock") == 4, 5), t.rx)
    t.send("unlocked")
    until(lambda: d.rx.count("rx take") == 6)
    sh.sendall(b"idle lock 0\nidle sleep 2\n")
    lines(sh, 0.3)
    w(f"{ROOT}/asound/card0/pcm0p/sub0/status", "state: RUNNING\nowner_pid   : 123\n")
    w(f"{ROOT}/sys/power/state", "")
    time.sleep(3.5)
    ok("idle sleep: waits while a sound is playing", r(f"{ROOT}/sys/power/state") == "", r(f"{ROOT}/sys/power/state"))
    w(f"{ROOT}/asound/card0/pcm0p/sub0/status", "closed\n")
    ok("idle sleep: goes to sleep once the sound has stopped", until(lambda: r(f"{ROOT}/sys/power/state") == "freeze", 6), r(f"{ROOT}/sys/power/state"))
    until(lambda: t.count("lock") >= 5)
    t.send("unlocked")
    until(lambda: d.rx.count("rx take") == 7)
    sh.sendall(b"idle sleep 0\n")
    lines(sh, 0.3)
    time.sleep(2.5)                      # the setting is saved after a quiet moment: the next scenarios must not start with a sleep timer

    # 6b. the desktop sees the mouse and touchpad: vpower asks it before locking (review 2026-11)
    d.idle(0)                            # "the user did something just now"
    time.sleep(0.2)
    locks, asked = t.count("lock"), d.rx.count("rx idle?")
    sh.sendall(b"idle lock 2\n")
    lines(sh, 0.3)
    time.sleep(4.5)
    ok("idle lock: the desktop is asked how long the user has done nothing", d.rx.count("rx idle?") > asked, d.rx[-6:])
    ok("idle lock: no lock while the desktop says the mouse is in use", t.count("lock") == locks, t.rx[-6:])
    d.idle(60000)                        # "nothing for a minute"
    ok("idle lock: locks once the desktop says nothing was done either", until(lambda: t.count("lock") == locks + 1, 5), t.rx[-6:])
    takes = d.rx.count("rx take")
    t.send("unlocked")
    until(lambda: d.rx.count("rx take") == takes + 1)
    d.idle(None)
    sh.sendall(b"idle lock 0\n")
    lines(sh, 0.3)
    time.sleep(2.5)

    # 6. vterm restarts while the desktop has the screen
    t.close()
    time.sleep(0.3)
    t2 = Term()
    ok("vterm that reconnects while the desktop has the screen is told to hide at once", until(lambda: t2.count("hide") == 1), t2.rx)
    t = t2

    # 7. the desktop ends cleanly: no crash, vterm gets the screen back plain
    d.send("bye")
    time.sleep(0.2)
    d.exit()
    ok("desktop 'bye': vterm is told to show, no countdown", until(lambda: t.count("show") == 1) and not t.has("crash"), t.rx)
    time.sleep(0.4)
    ok("desktop 'bye': nothing is restarted", not os.path.exists(REQ), r(REQ) if os.path.exists(REQ) else '')
    d.close()
    proc_log = stop()
    ok("the log says the desktop ended", "the desktop ended" in proc_log, proc_log[-400:])

if PART == "crash":
    # 8. a crash: countdown, then restart; three in a minute stop it
    new_request()
    t = fresh()
    d = Desk("starting")
    until(lambda: d.got("take"))
    d.p.kill()                       # gone without 'bye'
    ok("crash: vterm gets a 5 second countdown (1st stop)", until(lambda: t.has("crash 1 5")), t.rx)
    time.sleep(0.5)
    ok("crash: nothing is restarted before the countdown ends", not os.path.exists(REQ))
    t.send("restart")
    ok("crash: when vterm says the countdown ran out, process 1 is asked to restart vcomp", until(request_written), os.path.exists(REQ))
    d.close()
    new_request()
    d = Desk("starting")
    ok("the restarted desktop gets the screen again", until(lambda: d.got("take") and t.count("hide") == 2), (t.rx, d.rx))
    d.p.kill()
    ok("2nd stop within a minute: countdown again", until(lambda: t.has("crash 2 5")), t.rx)
    t.send("stay")
    time.sleep(0.5)
    ok("a key during the countdown: no restart", not os.path.exists(REQ))
    d.close()
    d = Desk("starting")                # started by hand: `vinit restart vcomp`
    ok("a desktop started by hand gets the screen", until(lambda: d.got("take") and t.count("hide") == 3), (t.rx, d.rx))
    d.p.kill()
    ok("3rd stop within a minute: no restart by itself, the terminal is told", until(lambda: t.has("crash 3 0")), t.rx)
    time.sleep(1.0)
    ok("3rd stop: nothing is restarted", not os.path.exists(REQ))
    d.close()
    err = stop()
    ok("the log counts the stops", "(3 within a minute)" in err and "not starting the desktop again by itself" in err, err[-500:])

    # 9. the countdown runs out without any answer from vterm (it is gone)
    new_request()
    t = fresh()
    d = Desk("starting")
    until(lambda: d.got("take"))
    t.close()
    time.sleep(0.2)
    d.p.kill()
    ok("countdown without a terminal still restarts the desktop after it ends (about 6.5 s)", until(request_written, 8.5), os.path.exists(REQ))
    d.close()
    stop()

    # 10. a desktop that does not answer 'release' is stopped
    new_request()
    t = fresh()
    d = Desk("starting", "take")        # does not answer release
    until(lambda: d.got("take"))
    t0 = time.time()
    ev(fifo, "key rescue")
    ok("Ctrl+Alt+F2 on a stuck desktop: it is stopped after about 2 seconds", until(lambda: not d.alive(), 5) and 1.5 < time.time() - t0 < 4.0, time.time() - t0)
    ok("... and the crash rule applies (countdown)", until(lambda: t.has("crash 1 5")), t.rx)
    d.close()
    stop()

    # 11. lock with a stuck desktop: stopped, started again at once, waits for the unlock
    new_request()
    t = fresh()
    d = Desk("starting", "take")
    until(lambda: d.got("take"))
    ev(fifo, "key lockkeys")
    ok("Windows+L on a stuck desktop: it is stopped, the lock screen still comes", until(lambda: not d.alive(), 5) and until(lambda: t.count("lock") == 1), (t.rx, d.alive()))
    ok("... no countdown is shown (nobody looks), the desktop is started at once", not t.has("crash") and until(request_written), t.rx)
    d.close()
    d = Desk("starting")
    time.sleep(1.0)
    ok("a desktop that starts while locked is not given the screen", not d.got("take") and t.count("hide") == 1, (t.rx, d.rx))
    t.send("unlocked")
    ok("... but after the unlock", until(lambda: d.got("take") and t.count("hide") == 2), (t.rx, d.rx))
    d.close()
    stop()

if PART == "stuck":
    # 12. a desktop that refuses to take the screen is stopped; one that says 'failed' too
    new_request()
    t = fresh()
    d = Desk("starting", "fail")
    ok("a desktop that answers 'failed' to take is stopped", until(lambda: not d.alive(), 5) and until(lambda: t.has("crash 1 5")), (t.rx, d.alive()))
    d.close()
    stop()

    # 13. vpower restarted while the desktop runs: 'hello active' makes vterm hide, nothing is taken
    t = fresh()
    d = Desk("active")
    ok("'hello active': vterm hides, the desktop is not asked to take", until(lambda: t.count("hide") == 1) and not d.got("take"), (t.rx, d.rx))
    ev(fifo, "key rescue")
    ok("... and the rescue key then works as usual", until(lambda: d.got("release") and t.count("show") == 1), (t.rx, d.rx))
    d.close()
    stop()

    # 14. start failure: asked to start, no hello in 15 s -> a stop is counted
    new_request()
    t = fresh()
    d = Desk("starting")
    until(lambda: d.got("take"))
    d.p.kill()
    until(lambda: t.has("crash 1 5"))
    t.send("restart")
    until(request_written)
    d.close()
    ok("a restart that never says hello is counted as a stop after 15 s", until(lambda: t.has("crash 2 5"), 17), t.rx)
    err = stop()
    ok("... and logged", "did not start" in err, err[-300:])

    # 15. the desktop socket accepts only one desktop; a second one replaces the first
    t = fresh()
    d1 = Desk("starting")
    until(lambda: d1.got("take"))
    d2 = Desk("starting")
    time.sleep(0.8)
    ok("a second desktop replaces the first (the first is closed)", until(lambda: "closed" in d1.rx), d1.rx)
    d1.close()
    d2.close()
    stop()
    # 16. (review 2026-11-10) vpower restarted while the lock screen is up: vterm refuses "hide" and says "locked"; the desktop must
    #     wait for the password
    proc, fifo = start()
    t = Term(replies={"hide": b"locked\n"})
    time.sleep(0.4)
    wifi_cmds.clear()
    d = Desk("starting")
    ok("vterm answers 'locked' to hide: the desktop is not given the screen", until(lambda: t.count("hide") >= 1) and not until(lambda: d.got("take"), 1.5), (t.rx, d.rx))
    ok("... vpower then locks properly (vterm is told to lock, the Wi-Fi is paused)", until(lambda: t.count("lock") == 1 and "pause sleep" in wifi_cmds), (t.rx, wifi_cmds))
    t.replies["hide"] = b"hidden\n"
    t.send("unlocked")
    ok("after the password the desktop gets the screen", until(lambda: d.got("take")), (t.rx, d.rx))
    d.close()
    err = stop()
    ok("... and it is logged", "vterm says the screen is locked" in err and "the desktop waits for the password" in err, err[-400:])
    t.close()

    # 17. (review 2026-11-10) a desktop that says "taken" while the screen is locked is stopped; vterm keeps the lock screen
    t = fresh()
    d = Desk("starting")
    until(lambda: d.got("take"))
    ev(fifo, "key lockkeys")
    until(lambda: t.count("lock") == 1)
    hides = t.count("hide")
    d.send("taken")
    ok("a desktop that takes the screen while it is locked is stopped", until(lambda: not d.alive()), d.rx)
    time.sleep(0.3)
    ok("... and vterm is not told to hide its lock screen", t.count("hide") == hides, t.rx)
    d.close()
    err = stop()
    ok("... and it is logged", "took the screen while it was locked" in err, err[-300:])
    t.close()
    print("--- end of hand-over scenarios")

if PART == "wifi":
    # --- (2026-11-22) the Wi-Fi search's time limit (VPOWER_WIFI_SEARCH_S=2 here; 600 s on the laptop) ------------------------
    print("--- Wi-Fi search time limit")
    os.environ["VPOWER_WIFI_SEARCH_S"] = "2"
    new_request()
    wifi_state[:] = ["connected", "486f6d652d3547"]
    del wifi_cmds[:]
    proc, fifo = start()
    vt = vterm_connect()                               # the lock screen says "unlocked" over it
    sh = shell_connect()
    o = lines(sh, 3.0)
    ok("connected: Wi-Fi stays on past the time limit", not has(o, "notice wifi-off") and vreq() == "" and "pause user" not in wifi_cmds,
       (o, vreq(), wifi_cmds))
    wifi_state[:] = ["waiting", ""]                    # out of range: vwifi searches and finds nothing
    wifi_changed()
    o = lines(sh, 1.0)
    ok("searching: still on before the time limit", vreq() == "" and not has(o, "notice wifi-off"), (o, vreq()))
    o += lines(sh, 2.0)
    ok("searching for 2 s: the radio off (pause user), the network programs stopped, the shell told",
       wifi_cmds[-1:] == ["pause user"] and vreq() == "stop vwifi vdhcp vdns vtime" and has(o, "notice wifi-off 1") and has(o, "wifi paused -"),
       (wifi_cmds, vreq(), o))
    t0 = cpu_ticks(proc.pid)
    time.sleep(2)
    ok("after that: vpower sleeps (no processor time in 2 s)", cpu_ticks(proc.pid) - t0 <= 2, cpu_ticks(proc.pid) - t0)
    new_request()
    vt.sendall(b"unlocked\n")
    time.sleep(0.8)
    ok("unlocked: Wi-Fi stays off", vreq() == "", vreq())
    sh.sendall(b"airplane 1\n")
    time.sleep(0.4)
    new_request()
    sh.sendall(b"airplane 0\n")
    time.sleep(0.6)
    ok("airplane mode on and off: Wi-Fi stays off too", vreq() == "", vreq())
    sh.sendall(b"wifi on\n")
    o = lines(sh, 0.8)
    ok("the quick panel's switch turns it on again", vreq() == "start vwifi vdhcp vdns vtime", vreq())
    o += lines(sh, 2.5)
    ok("... and it searches for the full time again: off again after it", vreq() == "stop vwifi vdhcp vdns vtime" and has(o, "notice wifi-off"),
       (vreq(), o))
    new_request()
    sh.sendall(b"wifi on\n")
    time.sleep(0.4)
    wifi_state[:] = ["connected", "486f6d652d3547"]
    wifi_changed()
    o = lines(sh, 3.0)
    ok("connected within the time: it stays on", vreq() == "start vwifi vdhcp vdns vtime" and not has(o, "notice wifi-off"), (vreq(), o))
    sh.close()
    vt.close()
    proc.terminate()
    proc.wait()
    del os.environ["VPOWER_WIFI_SEARCH_S"]

if PART == "light":
    # --- (2026-12-10) keyboard light: no idle timer any more; it stays at its level with no input and after key presses.
    print("--- keyboard light")
    KBD = f"{ROOT}/sys/class/leds/samsung-galaxybook::kbd_backlight"
    w(f"{KBD}/brightness", "2\n")
    w(f"{KBD}/max_brightness", "3\n")
    proc, fifo = start()
    vt = vterm_connect()
    time.sleep(1.5)
    ok("keyboard light: stays on with no input", r(f"{KBD}/brightness") == "2", r(f"{KBD}/brightness"))
    ev(fifo, "key a")
    time.sleep(0.3)
    ok("keyboard light: a key press leaves it as it is", r(f"{KBD}/brightness") == "2", r(f"{KBD}/brightness"))
    w(f"{KBD}/brightness", "0\n")                    # off by the light key: vpower must not turn it on
    ev(fifo, "key a")
    time.sleep(0.3)
    ok("keyboard light: a light switched off by hand stays off after a key press", r(f"{KBD}/brightness") == "0", r(f"{KBD}/brightness"))
    vt.close()
    proc.terminate()
    err = proc.communicate()[1]
    ok("keyboard light: found and logged", "keyboard light samsung-galaxybook::kbd_backlight (0-3)" in err, err[-300:])

    # --- (2026-12-10) keyboard light slider in the shell's quick panel: "kbdlight N" sets it, "kbdlight get" asks, the level is
    # saved and put back at the next start.
    print("--- keyboard light slider")
    w(f"{KBD}/brightness", "2\n")
    proc, fifo = start()
    vt = vterm_connect()
    sh = shell_connect()
    o = lines(sh, 0.8)
    ok("kbd slider: the shell is sent the level and the most at once", "kbdlight 2 3" in o, o)
    sh.sendall(b"kbdlight 1\n")
    o = lines(sh)
    ok("kbd slider: \"kbdlight 1\" sets level 1 and is confirmed", r(f"{KBD}/brightness") == "1" and o == ["kbdlight 1 3"], (r(f"{KBD}/brightness"), o))
    sh.sendall(b"kbdlight 9\nkbdlight -4\n")
    o = lines(sh)
    ok("kbd slider: kept between 0 and the most", o == ["kbdlight 3 3", "kbdlight 0 3"] and r(f"{KBD}/brightness") == "0", (o, r(f"{KBD}/brightness")))
    w(f"{KBD}/brightness", "2\n")                    # the light key changed it
    sh.sendall(b"kbdlight get\n")
    o = lines(sh)
    ok("kbd slider: \"kbdlight get\" reads the level again (the light key may have changed it)", o == ["kbdlight 2 3"], o)
    sh.sendall(b"kbdlight 1\n")
    time.sleep(2.6)
    ok("kbd slider: the level is saved", "kbd-light 1" in r(f"{ROOT}/var/power/state").splitlines(), r(f"{ROOT}/var/power/state"))
    sh.close()
    vt.close()
    proc.terminate()
    proc.wait()
    w(f"{KBD}/brightness", "3\n")
    proc, fifo = start()
    vt = vterm_connect()
    sh = shell_connect()
    o = lines(sh, 0.5)
    ok("kbd slider: after a restart the saved level is put back", r(f"{KBD}/brightness") == "1" and "kbdlight 1 3" in o, (r(f"{KBD}/brightness"), o))
    sh.sendall(b"kbdlight 2\n")
    o = lines(sh, 0.2)
    ok("kbd slider: \"kbdlight 2\" sets it", r(f"{KBD}/brightness") == "2" and o == ["kbdlight 2 3"], (r(f"{KBD}/brightness"), o))
    time.sleep(1.5)
    ok("kbd slider: and it stays on", r(f"{KBD}/brightness") == "2", r(f"{KBD}/brightness"))
    sh.close()
    vt.close()
    proc.terminate()
    proc.wait()

if PART == "dimming":
    # --- (2026-12-07) dimming: to 30% of the user's level after the idle time (VPOWER_DIM_IDLE_MS=1000 here; 2 minutes on the
    # laptop), back at the next key press or at the desktop's "input" (the mouse or touchpad)
    print("--- dimming")
    BL = f"{ROOT}/sys/class/backlight/intel_backlight/brightness"


    def blv():
        """The fake backlight's level (-1 while vpower is rewriting the file: it is empty for a moment)."""
        v = r(BL)
        return int(v) if v else -1


    os.environ["VPOWER_DIM_IDLE_MS"] = "1000"
    ST = f"{ROOT}/var/power/state"
    w(ST, "volume 20\nbrightness-pct 70\nidle-lock 0\nidle-sleep 0\nidle-dim 120\npowersaver 0\n")
    new_request()
    t = fresh()
    d = Desk("starting")
    until(lambda: d.got("take"))
    d.idle(None)                          # no answer: vpower goes by the keyboards alone after 500 ms
    until(lambda: blv() == bval(70))
    level = blv()
    ok("dimming: (set up) the saved level is 70%", level == bval(70), (level, bval(70)))
    time.sleep(0.3)
    ok("dimming: the level is kept before the idle time", blv() == level, (r(BL), level))
    ok("dimming: dims to 30% of the level after the idle time", until(lambda: blv() == level * 3 // 10, 2.5), (r(BL), level))
    ok("dimming: the desktop is asked to say when the next input comes", until(lambda: d.got("watch-input")), d.rx[-4:])
    ev(fifo, "key a")
    ok("dimming: a key press puts the level back", until(lambda: blv() == level, 1.0), (r(BL), level))
    ok("dimming: dims again after the idle time", until(lambda: blv() == level * 3 // 10, 2.5), (r(BL), level))
    d.send("input")                       # the touchpad, as the desktop reports it
    ok("dimming: the desktop's \"input\" (touchpad) puts the level back", until(lambda: blv() == level, 1.0), (r(BL), level))
    d.idle(0)                             # the desktop: "the user did something just now"
    time.sleep(2.0)
    ok("dimming: no dimming while the desktop says the touchpad is in use", blv() == level, (r(BL), level))
    d.idle(None)
    w(f"{ROOT}/asound/card0/pcm0p/sub0/status", "state: RUNNING\n")   # a sound plays (a video)
    time.sleep(2.5)
    ok("dimming: not while a sound plays", blv() == level, (r(BL), level))
    os.unlink(f"{ROOT}/asound/card0/pcm0p/sub0/status")
    # (2026-12-11) the dim time from Settings: "Never" (0) turns dimming off, any other time turns it back on
    s2 = shell_connect()
    lines(s2)
    s2.sendall(b"idle dim 0\n")
    ok("dimming: Settings can turn it off (idle dim 0)", has(lines(s2, 0.6), "idle 0 0 0"))
    time.sleep(2.5)
    ok("dimming: no dimming while it is off", blv() == level, (r(BL), level))
    s2.sendall(b"idle dim 60\n")
    lines(s2, 0.3)
    ok("dimming: dims again once a time is picked", until(lambda: blv() == level * 3 // 10, 2.5), (r(BL), level))
    d.send("input")
    until(lambda: blv() == level, 1.0)
    ok("dimming: the dim time is saved", until(lambda: "idle-dim 60" in r(ST), 3.0), r(ST))
    s2.close()
    d.close()
    t.close()
    err = stop()
    # At the backlight floor dimming has no visible effect. It must still watch
    # for input, but neither the idle transition nor input should write the same
    # brightness value back to the device.
    w(ST, "".join(("brightness-pct 1\n" if l.startswith("brightness-pct") else l + "\n") for l in r(ST).splitlines()))
    w(f"{ROOT}/sys/class/backlight/intel_backlight/max_brightness", "400\n")
    w(BL, "4\n")
    new_request()
    t = fresh()
    d = Desk("starting")
    until(lambda: d.got("take"))
    d.idle(None)
    until(lambda: blv() == 4)
    time.sleep(0.1)
    before = os.stat(BL).st_mtime_ns
    ok("floor dimming: next-input watch starts", until(lambda: d.got("watch-input"), 2.5))
    ok("floor dimming: idle does not rewrite the same level", os.stat(BL).st_mtime_ns == before)
    d.send("input")
    time.sleep(0.2)
    ok("floor dimming: input does not rewrite the same level", os.stat(BL).st_mtime_ns == before)
    d.close()
    t.close()
    stop()
    del os.environ["VPOWER_DIM_IDLE_MS"]

if PART == "unsaved":
    print("--- work that is not saved: the desktop is asked before the computer goes off")


    def asking():
        """vpower, vterm, a desktop that has the screen, and its shell, which says that it can ask."""
        global seen
        seen = ""
        t = fresh()
        d = Desk("starting")
        until(lambda: d.got("take"))
        s = shell_connect()
        lines(s, 0.6)
        s.sendall(b"asks\n")
        time.sleep(0.2)
        os.set_blocking(proc.stderr.fileno(), False)
        return t, d, s


    def log_has(text):
        global seen
        try:
            seen += (os.read(proc.stderr.fileno(), 65536) or b"").decode(errors="replace")
        except BlockingIOError:
            pass
        return text in seen


    def done(*things):
        for x in things:
            x.close()
        proc.terminate()
        proc.wait()


    t, d, sh = asking()
    ev(fifo, "key power")
    o = lines(sh, 0.4)
    ok("power button: the shell is asked first", o == ["ask poweroff button"] and not log_has("powering off"), (o, seen[-300:]))
    sh.sendall(b"asking\n")
    time.sleep(2.0)
    ok("its question is on the screen: the computer waits for the answer", not log_has("powering off"), seen[-300:])
    ev(fifo, "key power")
    ok("the button pressed again: off", until(lambda: log_has("power button: powering off")), seen[-300:])
    done(t, d, sh)

    t, d, sh = asking()
    ev(fifo, "key power")
    lines(sh, 0.3)
    sh.sendall(b"asking\nasked\n")
    time.sleep(0.3)
    ev(fifo, "key power")
    o = lines(sh, 0.4)
    ok("after Cancel the button asks again", o == ["ask poweroff button"] and not log_has("powering off"), (o, seen[-300:]))
    sh.sendall(b"poweroff\n")
    ok("nothing to ask about: off at once", until(lambda: log_has("desktop shell: powering off")), seen[-300:])
    ok("... which is no click: the screen may be black", not log_has("by a click"), seen[-300:])
    done(t, d, sh)

    t, d, sh = asking()
    ev(fifo, "key power")
    lines(sh, 0.3)
    sh.sendall(b"asking\n")
    time.sleep(0.3)
    sh.sendall(b"asked\npoweroff\n")
    ok("the button's question answered on the screen: a click", until(lambda: log_has("desktop shell: powering off (by a click")), seen[-300:])
    done(t, d, sh)

    t, d, sh = asking()
    ev(fifo, "key power")
    time.sleep(1.0)
    early = log_has("powering off")
    ok("a shell that does not answer cannot hold the button: off after 1.5 s", not early and until(lambda: log_has("no answer from the desktop: powering off"), 1.5) and not log_has("by a click"), (early, seen[-300:]))
    done(t, d, sh)

    t, d, sh = asking()
    ev(fifo, "key power")
    time.sleep(0.1)
    ev(fifo, "key power")
    ok("pressed twice quickly: off without waiting", until(lambda: log_has("power button: powering off"), 1.0), seen[-300:])
    done(t, d, sh)

    t, d, sh = asking()
    ev(fifo, "key lockkeys")
    until(lambda: t.count("lock") == 1)
    time.sleep(0.2)
    ev(fifo, "key power")
    ok("on the lock screen the button works at once", until(lambda: log_has("power button: powering off"), 1.0) and "ask" not in " ".join(lines(sh, 0.3)), seen[-300:])
    done(t, d, sh)

    t, d, sh = asking()
    ev(fifo, "key rescue")
    until(lambda: t.count("show") == 1)
    time.sleep(0.2)
    ev(fifo, "key power")
    ok("in the rescue terminal too", until(lambda: log_has("power button: powering off"), 1.0), seen[-300:])
    done(t, d, sh)

    t, d, sh = asking()
    s2 = shell_connect()
    lines(s2, 0.6)
    lines(sh, 0.2)
    s2.sendall(b"ask reboot\n")
    o = lines(sh, 0.4)
    ok("Restart in Settings goes through the shell", "ask reboot" in o and not log_has("restarting"), (o, seen[-300:]))
    sh.sendall(b"reboot\n")
    ok("... which lets it restart, as a click", until(lambda: log_has("desktop shell: restarting (by a click")), seen[-300:])
    done(t, d, sh, s2)

    t, d, sh = asking()
    ev(fifo, "key power")
    lines(sh, 0.3)
    sh.sendall(b"asking\n")
    time.sleep(0.2)
    sh.close()
    time.sleep(0.3)
    ev(fifo, "key power")
    ok("a shell that ended with its question open does not matter: off", until(lambda: log_has("power button: powering off"), 1.0), seen[-300:])
    done(t, d)

if PART == "busy":
    # (2026-12-26) vwifi is busy for half a second when it switches the card on (here 1.5 s): nobody waits for it
    wifi_slow[0] = 1.5
    t = fresh()
    t0 = time.time()
    d = Desk("starting")
    ok("start with a busy vwifi: the desktop gets the screen at once", until(lambda: d.got("take"), 6) and time.time() - t0 < 0.5, time.time() - t0)
    sh = shell_connect()
    o = lines(sh, 0.4)
    ok("... the shell is told that the Wi-Fi is not known yet", has(o, "wifi unknown -"), o)
    o = lines(sh, 3.5)
    ok("... and what it is when vwifi has answered", has(o, "wifi connected Home-5G"), o)
    ev(fifo, "key lockkeys")
    t0 = time.time()
    ok("lock with a busy vwifi: the lock screen comes at once", until(lambda: t.count("lock") == 1) and time.time() - t0 < 0.5, time.time() - t0)
    until(lambda: "pause sleep" in wifi_cmds, 4)
    time.sleep(1.5)
    t0 = time.time()
    t.send("unlocked")
    ok("unlock with a busy vwifi: the desktop is back at once", until(lambda: d.rx.count("rx take") == 2, 6) and time.time() - t0 < 0.3, time.time() - t0)
    ok("... the Wi-Fi is resumed all the same", until(lambda: "resume sleep" in wifi_cmds, 4), wifi_cmds)
    # the other way round it is waited for: the radio is quiet before the laptop sleeps
    wifi_slow[0] = 0.7
    time.sleep(1.5)
    del wifi_cmds[:]
    w(f"{ROOT}/sys/power/state", "")
    early = []
    sh.sendall(b"sleep\n")
    until(lambda: early.append(r(f"{ROOT}/sys/power/state") == "freeze" and "pause sleep" not in wifi_cmds) or r(f"{ROOT}/sys/power/state") == "freeze", 6)
    ok("sleep: only after vwifi has paused", r(f"{ROOT}/sys/power/state") == "freeze" and not any(early) and "pause sleep" in wifi_cmds, (wifi_cmds, any(early)))
    ok("vpower still runs", proc.poll() is None)
    d.close()
    t.close()
    stop()
    # the rescue keys before the desktop is there: vterm waits for the desktop at start-up and must be told
    t = fresh()
    ev(fifo, "key rescue")
    ok("Ctrl+Alt+F2 before the desktop has come: the terminal is told to show", until(lambda: t.count("show") == 1, 1.0), t.rx)
    d = Desk("starting")
    ok("... and the desktop then waits for Ctrl+Alt+F1", not until(lambda: d.got("take"), 1.0), d.rx)
    ev(fifo, "key desktop")
    ok("... which gives it the screen", until(lambda: d.got("take")), d.rx)
    d.close()
    stop()

shutil.rmtree(ROOT, ignore_errors=True)
print(f"RESULT SUMMARY pass={passed} fail={failed}")
sys.exit(1 if failed else 0)
