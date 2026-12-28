"""Draws Workshop's Home icon: one that leads and three that work, in the plain light lines of Voidix's own icons.
Usage: python3 -I icon.py workshop.png [SIZE]      240 dots divide evenly into the sizes Home and the bar show (20, 24, 40, 48)."""
import math, struct, sys, zlib

LINE, LIT = (232, 233, 239), (145, 175, 209)
TOP, TEAM = (12, 6.2), [(4.6, 18.2), (12, 18.2), (19.4, 18.2)]

def seg(x, y, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = max(0, min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / (dx * dx + dy * dy or 1)))
    return math.hypot(x - a[0] - t * dx, y - a[1] - t * dy)

def draw(n):
    k, w, out = n / 24, 1.7, bytearray()
    bar = 12.6                                   # the lines go down from the leader, along, and down to each of the three
    lines = [(TOP, (12, 16)), ((TEAM[0][0] + 2, bar), (TEAM[2][0] - 2, bar))] + [((x, bar + 2), (x, 16)) for x, y in (TEAM[0], TEAM[2])]
    def bend(x, y, cx, side):                    # a quarter of a circle of radius 2 at the ends of the line across
        dx, dy = (x - cx) * side, y - (bar + 2)
        return abs(math.hypot(dx, dy) - 2) if dx >= 0 and dy <= 0 else 99
    for j in range(n):
        for i in range(n):
            x, y = (i + .5) / k, (j + .5) / k
            d = min([seg(x, y, a, b) for a, b in lines] + [bend(x, y, TEAM[0][0] + 2, -1), bend(x, y, TEAM[2][0] - 2, 1)]) - w / 2
            cover = lambda v: max(0, min(1, .5 - v * k))
            a = cover(d)
            col = LINE
            for c in TEAM:                           # rings, empty inside
                r = math.hypot(x - c[0], y - c[1])
                a = max(a * (1 - cover(r - 2.6)), cover(abs(r - 2.6 + w / 2) - w / 2))
            t = cover(math.hypot(x - TOP[0], y - TOP[1]) - 4)
            if t: col, a = tuple(int(LINE[q] + (LIT[q] - LINE[q]) * t + .5) for q in range(3)), max(a, t)
            out += bytes(col) + bytes([int(a * 255 + .5)])
    return out

if __name__ == "__main__":
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 240
    p = draw(n)
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    raw = b"".join(b"\0" + bytes(p[y * n * 4:(y + 1) * n * 4]) for y in range(n))
    open(sys.argv[1], "wb").write(b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", n, n, 8, 6, 0, 0, 0)) + part(b"IDAT", zlib.compress(raw, 9)) + part(b"IEND", b""))
