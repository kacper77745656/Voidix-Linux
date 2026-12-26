"""Stands in for vpower and vinit (installer-live.sh): says what vpower says at the start, and writes down what it is asked.
usage: installer-asked.py FOLDER [LINE...]     makes FOLDER/power and FOLDER/launch, writes to FOLDER/asked"""
import os
import selectors
import socket
import sys

folder, say = sys.argv[1], "".join(line + "\n" for line in sys.argv[2:]).encode()
wait = selectors.DefaultSelector()
for name in ("power", "launch"):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.bind(f"{folder}/{name}")
    s.listen(8)
    wait.register(s, selectors.EVENT_READ, name)
with open(f"{folder}/asked", "ab", 0) as asked:
    while True:
        for key, _ in wait.select():
            if isinstance(key.data, str):
                c, _ = key.fileobj.accept()
                if key.data == "power":
                    c.sendall(say)
                wait.register(c, selectors.EVENT_READ, (key.data,))
                continue
            got = key.fileobj.recv(4096)
            if not got:
                wait.unregister(key.fileobj)
                key.fileobj.close()
                continue
            for line in got.decode().splitlines():
                asked.write(f"{key.data[0]}: {line}\n".encode())
            if key.data[0] == "launch":
                key.fileobj.sendall(b"ok\n")
