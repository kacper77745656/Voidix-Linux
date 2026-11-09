#!/usr/bin/python3 -I
"""A stand-in for vinit's launch socket (/run/vinit/apps), for trying the Files app in the workspace. Usage: launcher-fake.py SOCKET LOG
Logs every request line; answers "ok", or "error REASON" for an app named "busy" (the real launcher says an app is already open)."""
import os, socket, sys, threading

path, log = sys.argv[1], sys.argv[2]
if os.path.exists(path):
    os.unlink(path)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
s.bind(path)
os.chmod(path, 0o666)
s.listen(4)


def handle(c):
    data = b""
    while not data.endswith(b"\n"):
        d = c.recv(1024)
        if not d:
            break
        data += d
    line = data.decode(errors="replace").rstrip("\n")
    with open(log, "a") as f:
        f.write(line + "\n")
    if line.startswith("launch busy"):
        c.sendall(b"error LibreWolf is already open (or still closing): open the file from inside it, or try again in a few seconds\n")
    else:
        c.sendall(b"ok\n")
    c.close()


while True:
    c, _ = s.accept()
    threading.Thread(target=handle, args=(c,), daemon=True).start()
