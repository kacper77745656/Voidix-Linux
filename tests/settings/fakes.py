#!/usr/bin/python3 -I
"""Stand-ins for vpower's shell socket and vwifi's control socket, for trying the Settings app in the workspace
(tests/settings/run.sh). Usage: fakes.py DIR   (makes DIR/power, DIR/wifi and writes what the app sent to DIR/log.txt)"""
import os, socket, sys, threading, time

D = sys.argv[1]
LOG = open(f"{D}/log.txt", "a", buffering=1)


def log(s):
    LOG.write(s + "\n")


def serve(path, handler):
    if os.path.exists(path):
        os.unlink(path)
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.bind(path)
    s.listen(4)

    def loop():
        while True:
            c, _ = s.accept()
            threading.Thread(target=handler, args=(c,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()


state = {"volume": 40, "muted": 0, "bright": 7, "airplane": 0, "wifi": 1, "idle_lock": 0, "idle_sleep": 0, "idle_dim": 120, "saver": 0, "mic": 0, "kbd": 2}
KBD_MAX = int(os.environ.get("FAKES_KBD_MAX", "3"))   # (2026-12-10) the keyboard light; 0 = none
clients = []


def power(c):
    clients.append(c)

    def send(l):
        try:
            c.sendall((l + "\n").encode())
        except OSError:
            pass
    send(f"volume {state['volume']} {state['muted']}")
    send("brightness 7 16")
    send(f"airplane {state['airplane']}")
    send(f"idle {state['idle_lock']} {state['idle_sleep']} {state['idle_dim']}")
    send(f"powersaver {state['saver']}")
    send(f"mic {state['mic']}")
    send("wifi connected Home-5G")
    if KBD_MAX:
        send(f"kbdlight {state['kbd']} {KBD_MAX}")
    buf = b""
    while True:
        d = c.recv(200)
        if not d:
            return
        buf += d
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.decode()
            log("power< " + line)
            w = line.split()
            if w[0] == "volume":
                state["volume"] = int(w[1]); state["muted"] = 0
            elif w[0] == "mute":
                state["muted"] = int(w[1])
            elif w[0] == "idle":
                state["idle_" + w[1]] = int(w[2])
            elif w[0] == "airplane":
                state["airplane"] = int(w[1])
            elif w[0] == "powersaver":
                state["saver"] = int(w[1])
            elif w[0] == "mic":
                state["mic"] = int(w[1])
            elif w[0] == "kbdlight" and KBD_MAX:
                if w[1] != "get":
                    state["kbd"] = max(0, min(KBD_MAX, int(w[1])))
                send(f"kbdlight {state['kbd']} {KBD_MAX}")
            send(f"powersaver {state['saver']}")
            send(f"mic {state['mic']}")
            send(f"volume {state['volume']} {state['muted']}")
            send(f"idle {state['idle_lock']} {state['idle_sleep']} {state['idle_dim']}")
            send(f"airplane {state['airplane']}")


saved = [("486f6d652d3547", "ok"), ("436166652057694669", "wrong-password")]
nearby = [("486f6d652d3547", 1), ("4e65696768626f75722d32", 0), ("4f70656e2043616665", 0), ("46726965646e64", 0)]


def wifi(c):
    buf = b""
    while True:
        d = c.recv(400)
        if not d:
            return
        buf += d
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.decode()
            log("wifi< " + line)
            w = line.split()
            if w[0] == "list":
                for h, st in saved:
                    c.sendall(f"net {h} {st}\n".encode())
                c.sendall(b"end\n")
            elif w[0] == "watch":
                c.sendall(b"ok\nend\n")
            elif w[0] == "scan":
                time.sleep(0.5)
                sigs = [-50, -60, -70, -80]
                for i, (h, sv) in enumerate(nearby):
                    sec = "open" if i == 2 else "wpa2"
                    c.sendall(f"bss 00:11:22:33:44:5{i} 2412 {sigs[i]} {sec} 1 {sv} {h}\n".encode())
                c.sendall(b"end\n")
            elif w[0] == "add":
                saved.append((w[1], "ok"))
                c.sendall(b"ok\nend\n")
            elif w[0] == "forget":
                for s_ in list(saved):
                    if s_[0] == w[1]:
                        saved.remove(s_)
                c.sendall(b"ok\nend\n")
            else:
                c.sendall(b"error unknown command\nend\n")


serve(f"{D}/power", power)
serve(f"{D}/wifi", wifi)
print("fakes ready", flush=True)
while True:
    time.sleep(1)
