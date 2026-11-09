#!/usr/bin/python3 -I
"""A stand-in for vinit's launch socket (/run/vinit/apps) for the Snipping app's headless tests. Usage: launcher.py SOCKET LOG DEVROOT
Logs every request line, answers "ok", and for "launch snipping" really starts /work/vsnip inside the dev root (as the compositor's
Windows + Shift + S does on the laptop)."""
import os, socket, subprocess, sys, threading

path, log, root = sys.argv[1], sys.argv[2], sys.argv[3]
if os.path.exists(path):
    os.unlink(path)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(path)
os.chmod(path, 0o666)
s.listen(4)
n = 0


def handle(c):
    global n
    data = b""
    while not data.endswith(b"\n"):
        d = c.recv(1024)
        if not d:
            break
        data += d
    line = data.decode(errors="replace").rstrip("\n")
    with open(log, "a") as f:
        f.write(line + "\n")
    if line == "launch snipping":
        n += 1
        out = open(root + "/work/vsnip%d.log" % n, "w")
        subprocess.Popen(["chroot", root, "/usr/bin/env", "-i", "PATH=/usr/bin", "XDG_RUNTIME_DIR=/run/vcomp",
                          "WAYLAND_DISPLAY=wayland-0", "VSNIP_HOME=/work/shome", "VSNIP_DEBUG=1"] + (["WAYLAND_DEBUG=1"] if os.environ.get("SNIP_WLDEBUG") else []) + ["/work/vsnip", "--secs", "40"],
                         stdout=out, stderr=out)
    try:
        c.sendall(b"ok\n")
    except OSError:
        pass
    c.close()


while True:
    c, _ = s.accept()
    threading.Thread(target=handle, args=(c,), daemon=True).start()
