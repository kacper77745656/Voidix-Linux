# Chromium's kept settings and extensions (2026-12-05), run by keep.sh as root inside `unshare -m` with a fresh /tmp.
# keep-test.py A|B : A = first start (add an extension, change a setting, visit a page), B = the next start (what was kept).
# It talks to Chromium through --remote-debugging-pipe (file descriptors 3 and 4), no network port.
import json, os, signal, subprocess, sys, time, shutil

T = os.environ["T"]
phase = sys.argv[1]
r3, w3 = os.pipe()   # commands to Chromium (its fd 3)
r4, w4 = os.pipe()   # answers from Chromium (its fd 4)

def child():
    os.dup2(r3, 3); os.dup2(w4, 4)
    os.setgroups([]); os.setgid(20007); os.setuid(20007)

env = {"HOME": T + "/home", "PATH": "/usr/bin", "XDG_RUNTIME_DIR": "/tmp"}
p = subprocess.Popen([T + "/chromium", "--headless=new", "--remote-debugging-pipe", "--enable-unsafe-extension-debugging",
                      "--disable-gpu", "about:blank"], preexec_fn=child, pass_fds=(3, 4, r3, w4), env=env,
                     stdout=open(T + "/log-" + phase, "w"), stderr=subprocess.STDOUT)
os.close(r3); os.close(w4)
buf = b""; n = 0
def cmd(method, params=None, session=None):
    global buf, n
    n += 1; my = n
    m = {"id": my, "method": method, "params": params or {}}
    if session: m["sessionId"] = session
    os.write(w3, json.dumps(m).encode() + b"\0")
    while True:
        while b"\0" not in buf:
            c = os.read(r4, 65536)
            if not c: raise SystemExit("pipe closed")
            buf += c
        msg, buf = buf.split(b"\0", 1)
        d = json.loads(msg)
        if d.get("id") == my:
            if "error" in d: return {"error": d["error"]}
            return d["result"]

def page(url):
    t = cmd("Target.createTarget", {"url": url})["targetId"]
    s = cmd("Target.attachToTarget", {"targetId": t, "flatten": True})["sessionId"]
    time.sleep(2)
    return t, s

def ev(s, expr):
    r = cmd("Runtime.evaluate", {"expression": expr, "awaitPromise": True, "returnByValue": True}, s)
    return r.get("result", {}).get("value", r)

def profile_errors():
    h = cmd("Browser.getHistograms", {"query": "Profile.ProfileError"}).get("histograms", [])
    return [(x["name"], [(b["low"], b["count"]) for b in x["buckets"]]) for x in h]

def stored(ext):                 # chrome.storage.local of the test extension, in its LevelDB on the disk
    d = T + "/home/.config/chromium-keep/Local Extension Settings/" + ext
    return any(b"installed" in open(os.path.join(d, f), "rb").read() for f in os.listdir(d) if f.endswith(".log")) \
        if os.path.isdir(d) else False

ok = True
def check(what, good, detail=""):
    global ok
    ok &= bool(good)
    print(("PASS " if good else "FAIL ") + what + (" (" + str(detail) + ")" if detail else ""))

time.sleep(3)
cmd("Browser.getVersion")
if phase == "A":
    t0, s0 = page("chrome://extensions/")
    print("developer mode:", ev(s0, "new Promise(r => chrome.developerPrivate.updateProfileConfiguration({inDeveloperMode: true}, () => r(true)))"))
    r = cmd("Extensions.loadUnpacked", {"path": T + "/ext"})
    ext = r.get("id"); print("extension", r)
    open(T + "/ext-id", "w").write(str(ext))
    t, s = page("chrome://settings/")
    print("set home button:", ev(s, "new Promise(r => chrome.settingsPrivate.setPref('browser.show_home_button', true, '', r))"))
    for i in range(3):
        t2, s2 = page("http://127.0.0.1:8765/index.html")
        time.sleep(1)
    time.sleep(3)
    check("no profile error at start", not profile_errors(), profile_errors())
    time.sleep(2)
    check("extension stored its data in the kept folder", stored(ext))
    hist = "/tmp/chromium-mem/profile/Default/History"
    check("History is a real file in memory", os.path.isfile(hist) and not os.path.islink(hist))
    shutil.copy(hist, T + "/hist-copy")
    found = b"8765" in open(T + "/hist-copy", "rb").read()
    check("History records nothing (policy)", not found, "test page address found in History" if found else "")
    time.sleep(32)       # one 30 s save while running
    k = T + "/home/.config/chromium-keep/Preferences"
    check("settings saved while running", os.path.isfile(k))
else:
    ext = open(T + "/ext-id").read()
    time.sleep(3)
    check("no profile error at start", not profile_errors(), profile_errors())
    t, s = page("chrome://settings/")
    v = ev(s, "new Promise(r => chrome.settingsPrivate.getPref('browser.show_home_button', p => r(p.value)))")
    check("setting kept (home button on)", v is True, v)
    t, s = page("chrome://extensions/")
    info = ev(s, "new Promise(r => chrome.developerPrivate.getExtensionsInfo(l => r(l.map(e => [e.id, e.name, e.state]))))")
    check("extension still installed and on", any(e[0] == ext and e[2] == "ENABLED" for e in info), info)
    check("extension's data kept", stored(ext))

# End it the way Activity's End does: TERM to the start script.
p.send_signal(signal.SIGTERM)
try: p.wait(20)
except subprocess.TimeoutExpired: check("ended within 20 s", False); p.kill()
check("start script ended", p.poll() is not None, p.poll())
os.system("pkill -u 20007 -f /tmp/chromium-mem/profile 2>/dev/null")
print("RESULT", "OK" if ok else "FAILED")
