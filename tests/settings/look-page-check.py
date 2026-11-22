#!/usr/bin/env python3
# The checks of tests/settings/look-page.sh.
import re, sys
sys.path.insert(0, "/nonexistent")
T = sys.argv[1]
passed = failed = 0
def ok(cond, what):
    global passed, failed
    print(("ok   " if cond else "FAIL ") + what)
    if cond: passed += 1
    else: failed += 1
def read(p):
    try: return open(f"{T}/{p}", errors="replace").read()
    except OSError: return ""
def kv(text):
    return dict(l.split(" ", 1) for l in text.splitlines() if " " in l)

a = kv(read("look-after-pick"))
ok(a.get("wallpaper") == "picture" and a.get("picture", "").endswith("Gallery/Pictures/sunset.jpg"),
   "picking sunset.jpg: the look says wallpaper picture, from that file (%s)" % a)
v1 = read("vset.log")
ok("Wallpaper changed." in v1, "Settings says the wallpaper changed (%s)" % (v1.strip().splitlines()[-1:] if v1 else "no log"))
wp = f"{T}/root/var/lib/voidix/look/wallpaper"
try:
    data = open(wp, "rb").read()
    w, h = int.from_bytes(data[4:8], "little"), int.from_bytes(data[8:12], "little")
    good = data[:4] == b"VXWP" and len(data) == 12 + w * h * 4
    ok(good and (w, h) == (2880, 1800), "the prepared wallpaper: VXWP %dx%d, %d bytes (the screen's size: a 4:3 photo cut to 16:10)" % (w, h, len(data)))
    def px(x, y):
        i = 12 + (y * w + x) * 4
        b, g, r = data[i], data[i + 1], data[i + 2]
        return (r, g, b)
    top = px(w // 2, 2)
    ok(not (top[0] > 200 and top[1] < 60), "\"Fill\" cut off the red band along the photo's top (top middle pixel %s)" % (top,))
    mid = px(w // 2, h // 2)
    ok(sum(mid) > 30, "the picture has content in the middle (%s)" % (mid,))
except OSError as e:
    ok(False, "the prepared wallpaper exists (%s)" % e)
c = kv(read("look-after-clicks"))
ok(c.get("style") == "bar" and c.get("apps") == "left" and c.get("size") == "72" and c.get("opacity") == "50" and c.get("wallpaper") == "waves-blue",
   "after the clicks: bar, apps left, size 72, background 50%%, Blue waves (%s)" % c)
vs = read("vshell.log")
seq = re.findall(r"look: (\w+), apps (\w+), size (\d+), opacity (\d+)%", vs)
ok(("bar", "centre", "56", "100") in seq and ("bar", "left", "56", "100") in seq and ("bar", "left", "72", "100") in seq and seq[-1] == ("bar", "left", "72", "50"),
   "the shell followed each change: %s" % seq)
kept = [int(m) for m in re.findall(r"shell: (\d+) kept free", read("vcomp-debug.log"))]
ok(kept[:1] == [80] and 56 in kept and kept[-1] == 72, "the strip kept free for windows: %s (80 pills, 56 bar, 72 bar at 72)" % kept)
v2 = read("vset2.log")
ok("can't be used: progressive JPEGs are not read yet" in v2, "the progressive JPEG is refused with the reason (%s)" % v2.strip()[-120:])
ok(read("look-after-progressive") == read("look-after-clicks") and read("wp-sum-1").split()[:1] == read("wp-sum-2").split()[:1],
   "after the refusal the look and the wallpaper are unchanged")
asan = [n for n in ("vshell.log", "vset.log", "vset2.log", "hh.log") if "ERROR: AddressSanitizer" in read(n) or "runtime error" in read(n)]
ok(not asan, "nothing found by the memory checker %s" % asan)
print("Personalisation page: %d passed, %d failed (files in %s)" % (passed, failed, T))
sys.exit(1 if failed else 0)
