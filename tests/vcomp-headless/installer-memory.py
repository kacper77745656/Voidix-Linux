"""How often each TEXT stands in the writable memory of process PID (installer.sh).   usage: installer-memory.py PID TEXT..."""
import sys

pid, texts = sys.argv[1], [t.encode() for t in sys.argv[2:]]
hits = [0] * len(texts)
with open(f"/proc/{pid}/maps") as maps, open(f"/proc/{pid}/mem", "rb", 0) as mem:
    for line in maps:
        where, how = line.split()[:2]
        a, b = (int(x, 16) for x in where.split("-"))
        if how[:2] != "rw":
            continue
        try:
            mem.seek(a)
            data = mem.read(b - a)
        except OSError:
            continue
        hits = [n + data.count(t) for n, t in zip(hits, texts)]
print(*hits)
