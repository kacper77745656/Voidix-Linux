#!/usr/bin/python3
"""Shutting down with unsaved documents, in the headless compositor: the real shell, Writer and Spreadsheet, and a stand-in for
vpower. Checks the question (desktop/vshell/ask.c) from the home menu and from the power button, Cancel, "anyway", "Save first" with
the apps' own dialogs, the countdown, and that nothing is asked when everything is saved.
Usage: B=~/vwork/plain python3 tests/shell/ask.py [PICTURE-DIR]     (after bd.sh plain and bhh.sh plain)"""
import math, os, re, shutil, socket, struct, subprocess, sys, tempfile, threading, time, wave
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

B = Path(os.environ.get("B", Path.home() / "vwork/plain"))
HH = os.environ.get("HH", B / "hh")
REPO = Path(__file__).resolve().parents[2]
PICS = Path(sys.argv[1]) if len(sys.argv) > 1 else None
SCALE = int(os.environ.get("HH_SCALE", "1"))
ESC, ENTER, LEFT = 1, 28, 105
results = []


class Power:
    """vpower's socket for the shell: remembers what it is sent."""
    def __init__(self, path):
        self.rx, self.conn = [], None
        self.srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.srv.bind(str(path))
        self.srv.listen(2)
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                c, _ = self.srv.accept()
            except OSError:
                return
            self.conn = c
            c.sendall(b"volume 40 0\nbrightness 60 100\nairplane 0\nidle 0 0 120\npowersaver 0\nmic 0\n")
            buf = b""
            while True:
                try:
                    d = c.recv(4096)
                except OSError:
                    break
                if not d:
                    break
                buf += d
                *ls, buf = buf.split(b"\n")
                self.rx += [l.decode() for l in ls]

    def send(self, line):
        self.conn.sendall((line + "\n").encode())


class Desk:
    """One desktop: hh with a script, the shell, and apps started by hand."""
    def __init__(self, name, script, seconds):
        self.name, self.t = name, Path(tempfile.mkdtemp(prefix="ask."))
        for d in ("sock", "socks", "state", "run", "sys", "look", "Documents", "Downloads", ".config"):
            (self.t / d).mkdir()
        (self.t / "look/look").write_text("palette 4\n")
        self.power = Power(self.t / "socks/power")
        lines = [f"{ms} {c}".replace("PIC", str((PICS or self.t) / name)) for ms, c in script]
        (self.t / "script").write_text("\n".join(lines + [f"{seconds * 1000} quit"]) + "\n")
        self.env = dict(PATH="/usr/bin:/bin", HOME=str(self.t), XDG_RUNTIME_DIR=str(self.t / "sock"), WAYLAND_DISPLAY="wayland-0",
                        HH_LOOK=str(self.t / "look"), HH_SCALE=str(SCALE), VWIN_LOOK_DIR=str(self.t / "look"), VWRITER_HOME=str(self.t),
                        VCOMP_APPS_CGROUP=str(self.t / "none"), LD_LIBRARY_PATH=os.environ.get("LD_LIBRARY_PATH", ""))
        self.log = open(self.t / "log", "w")
        self.start = time.time()
        self.hh = subprocess.Popen([HH, self.t / "sock", "/usr/share/fonts/inter", self.t / "script", str(1440 * SCALE), str(900 * SCALE)],
                                   env=self.env, stdout=self.log, stderr=self.log)
        while not (self.t / "sock/wayland-0").exists() and time.time() < self.start + 3:
            time.sleep(.02)
        self.procs = [subprocess.Popen([B / "desktop/vshell/vshell", "--test", "--fonts", "/usr/share/fonts/inter", "--apps", REPO / "desktop/apps",
                      "--state", self.t / "state", "--run", self.t / "run", "--sys", self.t / "sys", "--look", self.t / "look",
                      "--power", self.t / "socks/power", "--launch", self.t / "socks/launch", "--recording", self.t / "none"],
                      env=self.env, stdout=self.log, stderr=self.log)]

    def at(self, ms):
        time.sleep(max(0, self.start + ms / 1000 - time.time()))

    def app(self, name, *args):
        self.procs.append(subprocess.Popen([B / f"desktop/vapps/{name}", *map(str, args)], env=self.env, stdout=self.log, stderr=self.log))
        return self.procs[-1]

    def ctl(self, line="dump"):
        return subprocess.run([B / "desktop/vshell/vshell", "--run", self.t / "run", "--ctl", line], env=self.env, capture_output=True, text=True).stdout

    def ok(self, what, cond, more=""):
        results.append(bool(cond))
        print(f"{'ok  ' if cond else 'FAIL'} {self.name}: {what}" + ("" if cond else f"   {str(more)[-900:]}"))

    def asked(self):
        """What the question shows: (open, restart, documents, counting), or None."""
        m = re.search(r"^ask (\d) restart (\d) n (\d+) counting (\d)", self.ctl(), re.M)
        return m and tuple(map(int, m.groups()))

    def orders(self):
        return [l for l in self.power.rx if l not in ("asks",)]

    def end(self):
        for p in self.procs:
            if p.poll() is None:
                p.kill()
            p.wait()
        self.hh.wait(timeout=20)
        self.power.srv.close()
        self.log.close()
        if PICS and not all(results):
            shutil.copy(self.t / "log", PICS / f"{self.name}.log")
        shutil.rmtree(self.t, ignore_errors=True)


def home_buttons():
    """Where the home menu's four power buttons are."""
    d = Desk("probe", [], 3)
    d.at(1200)
    d.ctl("home")
    time.sleep(.5)
    x, y, w, h = map(int, re.search(r"^homerect (\d+) (\d+) (\d+) (\d+)", d.ctl(), re.M).groups())
    d.end()
    return {name: f"{x + 17 + int(i * 83.5) + 37} {y + h - 17 - 28}" for i, name in enumerate(("lock", "sleep", "restart", "off"))}


def from_home(at):
    d = Desk("home menu", [(1900, "click 720 400"), (2000, "type hello"), (3400, "click " + at["off"]), (3900, "shot PIC-one.ppm"), (4300, f"key {ESC}"),
                           (5400, "click " + at["restart"]), (6300, f"key {LEFT}"), (6600, "shot PIC-key.ppm"), (6700, f"key {ENTER}")], 8)
    d.at(700)
    w = d.app("vwriter")
    d.at(2700)
    d.ok("Writer's title says that it is not saved", "title Untitled * - Writer" in d.ctl(), d.ctl())
    d.ctl("home")
    d.at(4000)
    d.ok("Shut down asks first", d.asked() == (1, 0, 1, 0), d.ctl())
    d.ok("and nothing is switched off meanwhile", "poweroff" not in d.orders(), d.orders())
    d.at(4700)
    d.ok("Esc closes the question, Writer stays", d.asked() is None and w.poll() is None and d.orders() == ["asking", "asked"], (d.asked(), d.orders()))
    d.ctl("home")
    d.at(5900)
    d.ok("Restart asks too", d.asked() == (1, 1, 1, 0), d.ctl())
    d.at(7100)
    d.ok("Restart anyway restarts at once", d.orders()[-1] == "reboot", d.orders())
    d.end()


def save_first(cancel):
    """Two documents; one has a file, the other has not. The dialogs are answered with Enter: Save."""
    script = [(1700, "click 720 400"), (1800, "type hello "), (3200, "click 720 450"), (3300, "type 5"), (3400, f"key {ENTER}"),
              (4600, "shot PIC-two.ppm"), (4800, f"key {ENTER}"), (5500, "shot PIC-writer.ppm"), (5700, f"key {ENTER}"), (6600, f"key {ENTER}"),
              (7300, "shot PIC-saveas.ppm"), (7400, f"key {ENTER}"), (8500, "shot PIC-count.ppm")]
    d = Desk("stop the countdown" if cancel else "save first", script + ([(9200, f"key {ESC}")] if cancel else []), 17)
    letter = d.t / "Documents/Letter.txt"
    letter.write_text("world\n")
    d.at(600)
    w = d.app("vwriter", letter)
    d.at(2300)
    s = d.app("vspreadsheet")
    d.at(4000)
    d.power.send("ask poweroff button")
    d.at(4500)
    d.ok("the power button: both documents are listed, vpower is told", d.asked() == (1, 0, 2, 0) and d.orders() == ["asking"], (d.ctl(), d.orders()))
    d.at(6300)
    d.ok("Save first: Writer saved its file and closed", w.poll() == 0 and letter.read_text() != "world\n", (w.poll(), letter.read_text(), d.ctl()))
    d.at(8300)
    d.ok("then Spreadsheet asked for a name, saved and closed", s.poll() == 0 and list((d.t / "Documents").glob("*.vxs")), (s.poll(), os.listdir(d.t / "Documents"), d.ctl()))
    d.at(8700)
    d.ok("the countdown runs, the computer is still on", d.asked() == (1, 0, 0, 1) and "poweroff" not in d.orders(), (d.asked(), d.orders()))
    d.at(15200)
    if cancel:
        d.ok("Esc stops it", "poweroff" not in d.orders() and d.asked() is None, (d.asked(), d.orders()))
    else:
        d.ok("after five seconds the computer goes off, once", d.orders().count("poweroff") == 1, d.orders())
    d.end()


def nothing_open(at):
    """Everything is saved, and a saved document whose own name looks like the mark does not count either."""
    d = Desk("all saved", [(3000, "click " + at["off"])], 5)
    letter = d.t / "Documents/Letter * - Writer * - 2.txt"
    letter.write_text("world\n")
    d.at(700)
    d.app("vwriter", letter)
    d.at(2400)
    d.ok("the odd name is open", "title Letter * - Writer * - 2.txt - Writer" in d.ctl(), d.ctl())
    d.ctl("home")
    d.at(3500)
    d.ok("Shut down does not ask", d.orders()[-1:] == ["poweroff"], (d.orders(), d.ctl()))
    d.end()


def many():
    """Seven documents: five are listed, and a document that closes leaves the list."""
    d = Desk("seven", [(ms, c) for i in range(7) for ms, c in ((1500 + i * 700, "click 720 420"), (1550 + i * 700, "type x"))] +
             [(7500, "shot PIC-seven.ppm"), (8300, "shot PIC-six.ppm")], 10)
    apps = []
    for i in range(7):
        d.at(900 + i * 700)
        apps.append(d.app("vwriter"))
    d.at(6900)
    d.power.send("ask reboot")
    d.at(7300)
    d.ok("seven documents", d.asked() == (1, 1, 7, 0), d.ctl())
    d.at(7700)
    apps[0].kill()
    d.at(8400)
    d.ok("one closed: six are left in the question", d.asked() == (1, 1, 6, 0), d.ctl())
    d.end()


def media():
    """V-Media has pages of its own for closing and saving."""
    d = Desk("v-media", [(3000, "click 300 352"), (4400, "shot PIC-ask.ppm"), (4500, f"key {ENTER}"), (5400, "shot PIC-close.ppm"), (5500, f"key {ENTER}"), (6300, "shot PIC-name.ppm"),
                         (6400, f"key {ENTER}")], 10)
    song = d.t / "Downloads/tone.wav"
    with wave.open(str(song), "wb") as f:
        f.setnchannels(2); f.setsampwidth(2); f.setframerate(48000)
        f.writeframes(b"".join(struct.pack("<hh", v, v) for v in (int(9000 * math.sin(i * .05)) for i in range(48000))))
    (d.t / "alsa").write_text("pcm.!default { type null }\n")
    d.env["ALSA_CONFIG_PATH"] = str(d.t / "alsa")
    d.at(700)
    m = d.app("vmedia", song)
    d.at(2700)
    d.ok("a sound file that was only opened is not unsaved work", "title V-Media\n" in d.ctl(), d.ctl())
    d.at(3600)                                          # (the track was muted meanwhile)
    d.ok("a changed project is marked in the title", "title Project * - V-Media" in d.ctl(), d.ctl())
    d.power.send("ask poweroff")
    d.at(4300)
    d.ok("it is listed", d.asked() == (1, 0, 1, 0), d.ctl())
    d.at(8600)
    d.ok("Save first saved the project and closed it", m.poll() == 0 and list((d.t / "Downloads").glob("*.vmedia")), (m.poll(), os.listdir(d.t / "Downloads"), d.ctl()))
    d.ok("then the countdown runs", d.asked() == (1, 0, 0, 1), d.ctl())
    d.end()


if PICS:
    PICS.mkdir(parents=True, exist_ok=True)
at = home_buttons()
with ThreadPoolExecutor(6) as ex:
    for f in [ex.submit(from_home, at), ex.submit(save_first, False), ex.submit(save_first, True), ex.submit(nothing_open, at), ex.submit(many), ex.submit(media)]:
        f.result()
print(f"ask: {sum(results)} passed, {len(results) - sum(results)} failed")
sys.exit(0 if all(results) else 1)
