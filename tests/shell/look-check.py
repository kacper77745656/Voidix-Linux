#!/usr/bin/env python3
# The checks of tests/shell/look.sh: pixels of its pictures (2880x1800, scale 2) and the strip vcomp keeps free (hh's log).
import re, sys
T = sys.argv[1]
W, H, S = 1440, 900, 1      # hh draws the scene in logical pixels, in the top left of its picture
PILL, BORDER, BLACK = (0x12, 0x14, 0x1a), (0x32, 0x36, 0x42), (48, 48, 48)   # BLACK: hh's empty screen (grey 48)

def load(name):
    with open(f"{T}/{name}.ppm", "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    w, h = map(int, parts[1].split())
    return w, h, parts[3]

def px(img, x, y):
    w, h, d = img
    i = (y * w + x) * 3
    return tuple(d[i:i + 3])

def near(a, b, tol=3):
    return all(abs(p - q) <= tol for p, q in zip(a, b))

passed = failed = 0
def ok(cond, what):
    global passed, failed
    print(("ok   " if cond else "FAIL ") + what)
    if cond: passed += 1
    else: failed += 1

log = open(f"{T}/hh.log", errors="replace").read()
kept = [int(m) for m in re.findall(r"shell: (\d+) kept free at the bottom", open(f"{T}/vcomp-debug.log", errors="replace").read())]

a = load("a")
ok(near(px(a, 10, H - 10), BLACK) and near(px(a, W // 2, H - S * (12 + 28)), PILL),
   "a: pills: the corner of the screen is free, the middle of the pill is the pill's colour (%s, %s)" % (px(a, 10, H - 10), px(a, W // 2, H - S * (12 + 28))))
ok(near(px(a, W // 2, H - S * 5), BLACK), "a: under the pill (5 from the bottom) nothing: it floats 12 above the edge (%s)" % (px(a, W // 2, H - S * 5),))

b = load("b")
ok(near(px(b, 10, H - 10), PILL) and near(px(b, W - 10, H - 10), PILL), "b: bar: the bottom corners are the bar's colour (%s, %s)" % (px(b, 10, H - 10), px(b, W - 10, H - 10)))
ok(near(px(b, 10, H - S * 56), BORDER) and near(px(b, 10, H - S * 56 - 2), BLACK), "b: the bar is 56 high with a line along its top (%s, above %s)" % (px(b, 10, H - S * 56), px(b, 10, H - S * 56 - 2)))

c = load("c")
half = tuple((v + b) // 2 for v, b in zip(PILL, BLACK))
ok(near(px(c, W // 2, H - 10), half, 2), "c: opacity 50: the bar is half see-through (%s, want about %s)" % (px(c, W // 2, H - 10), half))
ok(near(px(c, 10, H - S * 72 + 4), half, 2) and near(px(c, 10, H - S * 72 - 4), BLACK), "c: size 72: the bar is 72 high (%s inside, %s above)" % (px(c, 10, H - S * 72 + 4), px(c, 10, H - S * 72 - 4)))
row = H - S * 36
bright_left = sum(1 for x in range(0, 200) if sum(px(c, x, row)) > 400)
bright_mid = sum(1 for x in range(W // 2 - 100, W // 2 + 100) if sum(px(c, x, row)) > 400)
ok(bright_left > 0 and bright_mid == 0, "c: apps on the left: the home icon is drawn near the left edge, nothing in the middle (%d, %d lit pixels)" % (bright_left, bright_mid))

c2 = load("c2")
MENU = (0x18, 0x1a, 0x20)
ok(near(px(c2, 20, H - 72 - 12 - 20), MENU, 2) and not near(px(c2, 20, H - 72 - 6), MENU, 2) and not near(px(c2, W // 2 + 300, H - 72 - 12 - 20), MENU, 2),
   "c: the home menu opens at the left, its bottom 12 above the 72-high bar (%s inside, %s below)" % (px(c2, 20, H - 72 - 12 - 20), px(c2, 20, H - 72 - 6)))

d = load("d")
ok(near(px(d, W // 2 - 60, H - S * (12 + 20)), BLACK, 1), "d: opacity 0: the pill's background does not show (%s)" % (px(d, W // 2 - 60, H - S * (12 + 20)),))
lit = sum(1 for x in range(W // 2 - 100, W // 2 + 100) for y in range(H - S * 52, H - S * 12) if sum(px(d, x, y)) > 400)
ok(lit > 0, "d: the home icon is still drawn in full (%d lit pixels)" % lit)

e = load("e")
ok(near(px(e, 10, H - 10), BLACK) and near(px(e, W // 2, H - S * (12 + 28)), PILL), "e: back to the pills (%s, %s)" % (px(e, 10, H - 10), px(e, W // 2, H - S * (12 + 28))))

ok(kept[:1] == [80] and 56 in kept and 72 in kept and 64 in kept and kept[-1] == 80,
   "the strip kept free for windows follows: 80 (pills), 56 (bar), 72 (bar 72), 64 (pills 40), 80 (%s)" % kept)
vlog = open(f"{T}/vshell.log", errors="replace").read()
ok("ERROR: AddressSanitizer" not in vlog and "runtime error" not in vlog and "ERROR: AddressSanitizer" not in log, "nothing found by the memory checker")
print("look: %d passed, %d failed (files in %s)" % (passed, failed, T))
sys.exit(1 if failed else 0)
