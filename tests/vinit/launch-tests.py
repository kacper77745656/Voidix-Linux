#!/usr/bin/python3 -I
"""Tests of vinit's launch socket (core/vinit/launch.c) on the workspace: launchd.c runs the socket alone, as root, with a
folder of .app files made here; requests come from root and from the user "nobody" (uid 65534), because the kernel's idea
of who is asking decides which rights the started program gets. Root's requests normally go through the app sandbox (vapp);
here they must not reach the real one:
  gcc -O2 -DVAPP='"/nonexistent"' -DADDONS_DIR='"/tmp/launch-addons"' -Icore/vinit -o launchd tests/vinit/launchd.c core/vinit/launch.c core/vinit/service.c
Usage: launch-tests.py PATH-TO-launchd"""
import os, pwd, shutil, subprocess, sys, tempfile, time

LAUNCHD = sys.argv[1]
ROOT = tempfile.mkdtemp(prefix="lat", dir="/tmp")
os.chmod(ROOT, 0o755)
SOCK = ROOT + "/apps.sock"
APPS = ROOT + "/apps"
OUT = ROOT + "/out"
os.makedirs(APPS)
os.makedirs(OUT)
os.chmod(OUT, 0o777)
passed = failed = 0


def ok(name, cond, extra=""):
    global passed, failed
    if cond:
        passed += 1
        print("PASS", name)
    else:
        failed += 1
        print("FAIL", name, extra)


def app(name, text):
    with open(f"{APPS}/{name}.app", "w") as f:
        f.write(text)
    os.chmod(f"{APPS}/{name}.app", 0o644)


# The program the apps start: writes what it sees into OUT/NAME.
script = ROOT + "/probe.sh"
with open(script, "w") as f:
    f.write('''#!/bin/sh
o="$1"
{
echo "uid $(id -u)"
echo "gid $(id -g)"
echo "groups $(id -G)"
echo "args $#:$*"
echo "cwd $(pwd)"
grep NoNewPrivs /proc/self/status
echo "fds $(ls /proc/self/fd | tr '\\n' ' ')"
env | sort
} > "$o.txt"
''')
os.chmod(script, 0o755)

CLIENT = r'''
import socket, sys
s = socket.socket(socket.AF_UNIX); s.settimeout(5)
s.connect(sys.argv[1])
s.sendall(sys.argv[2].encode().decode("unicode_escape").encode("latin1"))
if len(sys.argv) > 3: import time; time.sleep(float(sys.argv[3]))
d = b""
while not d.endswith(b"\n"):
    c = s.recv(1000)
    if not c: break
    d += c
sys.stdout.write(d.decode(errors="replace"))
'''


def ask(request, user=None, wait=None):
    cmd = [sys.executable, "-I", "-c", CLIENT, SOCK, request] + ([str(wait)] if wait else [])
    kw = dict(user=65534, group=65534, extra_groups=[]) if user == "nobody" else {}
    t = time.time()
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=20, **kw)
    return p.stdout.strip(), time.time() - t


def got(name, timeout=3):
    for _ in range(int(timeout * 20)):
        try:
            with open(f"{OUT}/{name}.txt") as f:
                t = f.read()
            if "WAYLAND_DISPLAY" in t or "fds " in t and "\nTZ=" in t:
                return t
        except OSError:
            pass
        time.sleep(0.05)
    return None


os.environ["LEAK_CHECK"] = "from-the-server"          # an app must not see the server's own environment
srv = subprocess.Popen([LAUNCHD, SOCK, APPS], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
ok("the launch socket starts", srv.stdout.readline().strip() == "ready")
ok("anyone may connect: mode 0666", oct(os.stat(SOCK).st_mode & 0o777) == "0o666", oct(os.stat(SOCK).st_mode & 0o777))

# ---- a normal start, as an ordinary user --------------------------------------------------------------------------------
app("probe", f"# a test app\nname = Probe\ncommand = {script} {OUT}/probe-nobody \"two words\" three   # trailing comment\nicon = vk:folder\n")
ans, took = ask("launch probe\n", "nobody")
ok("an app is started and the answer is ok", ans == "ok", ans)
t = got("probe-nobody")
ok("the app ran", t is not None)
t = t or ""
ok("it runs as the asker (uid and gid 65534), without extra groups", "uid 65534" in t and "gid 65534" in t and "groups 65534" in t, t)
ok("its arguments are split like a service's, quotes keep spaces", "args 3:%s/probe-nobody two words three" % OUT in t, t)
ok("no new privileges can be gained", "NoNewPrivs:\t1" in t, t)
ok("it starts in the user's home when there is one (else /)", "cwd /\n" in t, t)
try:
    who = pwd.getpwuid(65534)
    who = (f"HOME={who.pw_dir}", f"USER={who.pw_name}")
except KeyError:                                        # Voidix has no such user
    who = ("HOME=/", "USER='?'")
ok("it gets a small environment (HOME, USER, PATH, LANG, TZ, the shell's runtime folder and display) and nothing else",
   all(k in t for k in (*who, "PATH=/usr/bin", "LANG=en_GB.UTF-8", "TZ=Europe/London", "XDG_RUNTIME_DIR=/run/vcomp", "WAYLAND_DISPLAY=wayland-0"))
   and "LEAK_CHECK" not in t, t)
fds = [l for l in t.splitlines() if l.startswith("fds ")]
ok("it has only the three standard files open (no leaked descriptors)", fds and set(fds[0].split()[1:]) <= {"0", "1", "2", "3"}, fds)

# ---- a file to open: "launch ID /full/path" -----------------------------------------------------------------------------------
ans, _ = ask("launch probe /home/app/Downloads/my file.txt\n", "nobody")
t = got("probe-nobody") if ans == "ok" else ""
time.sleep(0.3)
t = open(f"{OUT}/probe-nobody.txt").read() if os.path.exists(f"{OUT}/probe-nobody.txt") else ""
ok("a file path is passed to the app as one more argument (spaces kept)", ans == "ok" and "args 4:%s/probe-nobody two words three /home/app/Downloads/my file.txt" % OUT in t, (ans, t))
for bad in ("launch probe relative/path\n", "launch probe \n", "launch probe /a\\x01b\n", "launch probe /" + "x" * 450 + "\n"):
    ans, _ = ask(bad, "nobody")
    ok("a bad file argument %r is refused" % bad[:30], ans == "error bad request", ans)

# ---- the same as root -------------------------------------------------------------------------------------------------------
app("rootprobe", f"command = {script} {OUT}/probe-root\n")
ans, _ = ask("launch rootprobe\n")
t = got("probe-root") or ""
ok("a request from root runs as root (no more and no less than the asker)", ans == "ok" and "uid 0" in t and "gid 0" in t, (ans, t))

# ---- what the Apps app installed: a second folder (/var/apps; here ADDONS), the packages' apps come first ------------------------
ADDONS = "/tmp/launch-addons"
shutil.rmtree(ADDONS, ignore_errors=True)
os.makedirs(ADDONS)
for name, out in (("addon", "addon"), ("probe", "wrong-probe")):
    with open(f"{ADDONS}/{name}.app", "w") as f:
        f.write(f"command = {script} {OUT}/probe-{out}\n")
    os.chmod(f"{ADDONS}/{name}.app", 0o644)
ans, _ = ask("launch addon\n", "nobody")
ok("an app of the second folder is started", ans == "ok" and got("probe-addon") is not None, ans)
ans, _ = ask("launch probe\n", "nobody")
time.sleep(0.3)
ok("an app that is in both folders comes from the packages", ans == "ok" and not os.path.exists(f"{OUT}/probe-wrong-probe.txt"), ans)
shutil.rmtree(ADDONS)

# ---- refusals ---------------------------------------------------------------------------------------------------------------
ans, _ = ask("launch nosuch\n", "nobody")
ok("an app that does not exist: error", ans == "error no app nosuch", ans)
app("relative", "command = probe.sh\n")
ans, _ = ask("launch relative\n", "nobody")
ok("a command that is not a full path: error", ans.startswith("error the command of relative is missing or not a full path"), ans)
app("empty", "name = nothing here\n")
ans, _ = ask("launch empty\n", "nobody")
ok("a file without a command: error", ans.startswith("error the command of empty is missing"), ans)
app("gone", "command = /nonexistent/program --flag\n")
ans, _ = ask("launch gone\n", "nobody")
ok("a program that cannot be run: error with the reason", ans.startswith("error cannot run /nonexistent/program: No such file"), ans)
app("commented", f"# command = {script} {OUT}/commented-out\ncommand = {script} {OUT}/probe-comment\n")
ans, _ = ask("launch commented\n", "nobody")
ok("a commented-out command line is ignored", ans == "ok" and got("probe-comment") is not None and not os.path.exists(f"{OUT}/commented-out.txt"), ans)
# a file the asker may not read: made unreadable for others
app("secret", f"command = {script} {OUT}/probe-secret\n")
os.chmod(f"{APPS}/secret.app", 0o600)
ans, _ = ask("launch secret\n", "nobody")
ok("the description file is read with the asker's rights: unreadable means no app", ans == "error no app secret", ans)

for bad in ("launch ../etc/passwd\n", "launch .hidden\n", "launch a/b\n", "launch \n", "launch " + "x" * 80 + "\n", "hello\n", "launc probe\n", "launch probe;ls\n", "launch pro be\n", "\n"):
    ans, _ = ask(bad, "nobody")
    ok("bad request %r is refused" % bad[:22], ans == "error bad request", ans)
app("org.example.app", f"command = {script} {OUT}/dots\n")
ans, _ = ask("launch org.example.app\n", "nobody")
ok("dots inside a name are fine (org.example.app)", ans == "ok" and got("dots") is not None, ans)

# ---- manners ----------------------------------------------------------------------------------------------------------------
t0 = time.time()
ans, took = ask("", "nobody", 0)           # connects and says nothing: the socket gives up after a moment
ok("a client that says nothing is dropped within a second and the server goes on", took < 2 and ans == "", (ans, took))
ans, _ = ask("launch probe\n", "nobody")
ok("the server still answers after that", ans == "ok", ans)
app("slow", "command = /bin/sleep 30\n")
ans, took = ask("launch slow\n", "nobody")
ok("a program that keeps running does not delay the answer", ans == "ok" and took < 1.5, (ans, took))
subprocess.run(["pkill", "-u", "65534", "-x", "sleep"])

# the rate limit: more than 20 requests inside one second
import socket
res = []
t0 = time.time()
for _ in range(40):
    c = socket.socket(socket.AF_UNIX)
    c.settimeout(5)
    c.connect(SOCK)
    c.sendall(b"launch nosuch\n")
    res.append(c.recv(100).decode().strip())
    c.close()
limited = [a for a in res if a == "error too many requests"]
elapsed = time.time() - t0
ok("a flood is limited: no more than 20 requests are accepted inside one second, the rest get 'error too many requests'", elapsed < 1.0 and len(res) - len(limited) <= 20 and len(limited) >= 15, (len(limited), elapsed))
time.sleep(1.2)
ans, _ = ask("launch probe\n", "nobody")
ok("a second later asking works again", ans == "ok", ans)

# a client that connects and says nothing must not hold anyone up (process 1 never waits for a client)
time.sleep(1.2)
silent = []
for _ in range(4):
    c = socket.socket(socket.AF_UNIX)
    c.connect(SOCK)
    silent.append(c)
t0 = time.time()
ans, _ = ask("launch probe\n", "nobody")
took = time.time() - t0
ok("four connections that send nothing do not delay a real request (%.0f ms)" % (took * 1000), ans == "ok" and took < 0.25, (ans, took))
time.sleep(0.5)
closed = 0
for c in silent:
    c.settimeout(1)
    try:
        closed += c.recv(10) == b""
    except OSError:
        pass
    c.close()
ok("and they are closed without an answer after 0.3 s", closed == 4, closed)
full = []
for _ in range(8):
    c = socket.socket(socket.AF_UNIX)
    c.connect(SOCK)
    full.append(c)
t0 = time.time()
c9 = socket.socket(socket.AF_UNIX)
c9.settimeout(3)
c9.connect(SOCK)
c9.sendall(b"launch nosuch\n")
ans = c9.recv(100).decode().strip()
took = time.time() - t0
ok("with eight silent connections (the table is full) the ninth waits its turn and is answered within 0.5 s (%.0f ms)" % (took * 1000), ans == "error no app nosuch" and 0.1 < took < 0.5, (ans, took))
c9.close()
for c in full:
    c.close()

ok("the server is still running", srv.poll() is None)
srv.terminate()
srv.wait()
shutil.rmtree(ROOT, ignore_errors=True)
print(f"RESULT SUMMARY pass={passed} fail={failed}")
sys.exit(1 if failed else 0)
