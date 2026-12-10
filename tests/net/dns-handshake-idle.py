#!/usr/bin/env python3
"""Run in an isolated network namespace with loopback enabled."""
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

vdns = sys.argv[1]
here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="vdns-idle-") as directory:
    subprocess.run([sys.executable, "-I", str(here / "dot-server.py"), directory, "18853", "--certs-only"],
                   check=True, stdout=subprocess.DEVNULL)
    listener = socket.socket()
    listener.bind(("127.0.0.1", 18853))
    listener.listen()
    accepted = threading.Event()

    def hold_handshake():
        conn, _ = listener.accept()
        accepted.set()
        time.sleep(2)
        conn.close()

    worker = threading.Thread(target=hold_handshake, daemon=True)
    worker.start()
    proc = subprocess.Popen([vdns, "--server", "127.0.0.1:18853", "--name", "dns.test",
                             "--ca", str(Path(directory) / "ca.pem")], stderr=subprocess.DEVNULL)
    try:
        time.sleep(0.3)
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        question = struct.pack(">HHHHHH", 123, 0x100, 1, 0, 0, 0) + b"\x04slow\x04test\0" + struct.pack(">HH", 1, 1)
        sock.sendto(question, ("127.0.0.1", 53))
        assert accepted.wait(2), "upstream connection was not made"

        def ticks():
            fields = Path(f"/proc/{proc.pid}/stat").read_text().rsplit(") ", 1)[1].split()
            return int(fields[11]) + int(fields[12])

        time.sleep(0.1)
        start = ticks()
        time.sleep(1)
        used = ticks() - start
        assert used < 15, f"TLS handshake used {used} CPU ticks while waiting"
        print(f"PASS: stalled TLS handshake used {used} CPU ticks in one second")
    finally:
        proc.terminate()
        proc.wait(timeout=3)
        listener.close()
