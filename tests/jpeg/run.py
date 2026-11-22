#!/usr/bin/env python3
# (2026-11-22) Our JPEG reader (desktop/vkit/vk_jpeg.c) against Pillow's (libjpeg): pictures made with Pillow in many kinds
# are read by both and compared (PSNR, and the largest difference in smooth pictures), the Exif orientations are checked by
# where a red corner ends up, the refused kinds must say why, and damaged files (cut short, bytes changed: 300 of them) must
# never crash (the tool is built with AddressSanitizer). Usage: python3 tests/jpeg/run.py JPEGTOOL
import io, math, os, random, subprocess, sys, tempfile
from PIL import Image

TOOL = sys.argv[1]
T = tempfile.mkdtemp(prefix="jpegt", dir="/tmp/claude-0")
passed = failed = 0

def ok(cond, what):
    global passed, failed
    print(("ok   " if cond else "FAIL ") + what)
    if cond: passed += 1
    else: failed += 1

def ours(data):
    src, dst = f"{T}/in.jpg", f"{T}/out.ppm"
    with open(src, "wb") as f: f.write(data)
    r = subprocess.run([TOOL, src, dst], capture_output=True, text=True)
    if r.returncode == 0: return Image.open(dst).convert("RGB"), r.stdout + r.stderr, 0
    return None, r.stdout + r.stderr, r.returncode

def psnr(a, b):
    da, db = a.tobytes(), b.tobytes()
    se = sum((x - y) ** 2 for x, y in zip(da, db))
    return 99.0 if se == 0 else 10 * math.log10(255 * 255 * len(da) / se)

def picture(w, h, kind):
    im = Image.new("RGB", (w, h))
    px = im.load()
    for y in range(h):
        for x in range(w):
            if kind == "smooth":
                px[x, y] = (int(255 * x / max(1, w - 1)), int(255 * y / max(1, h - 1)), int(128 + 100 * math.sin((x + y) / 23)))
            else:     # a photo-like mix: gradients, edges, noise
                n = random.randint(-20, 20)
                px[x, y] = (max(0, min(255, (x * 7 + y * 3) % 256 + n)), max(0, min(255, (128 if (x // 37 + y // 29) % 2 else 40) + n)), max(0, min(255, int(127 + 120 * math.cos(x / 31.0) * math.sin(y / 17.0)) + n)))
    return im

def jpeg(im, **kw):
    b = io.BytesIO()
    im.save(b, "JPEG", **kw)
    return b.getvalue()

random.seed(7)
# kinds that must be read like libjpeg reads them (4:4:4 nearly exactly; subsampled chroma is picked from the nearest sample here,
# libjpeg smooths it: compared with a lower bar)
cases = [
    ("4:4:4, quality 95", picture(320, 200, "smooth"), dict(quality=95, subsampling=0), 40),
    ("4:2:2, quality 90", picture(320, 200, "smooth"), dict(quality=90, subsampling=1), 33),
    ("4:2:0, quality 85 (what phones write)", picture(320, 200, "smooth"), dict(quality=85, subsampling=2), 33),
    ("4:2:0, a size that is no multiple of 16 (333 x 211)", picture(333, 211, "smooth"), dict(quality=85, subsampling=2), 33),
    ("4:2:0, photo-like with edges and noise", picture(256, 192, "photo"), dict(quality=90, subsampling=2), 26),
    ("4:4:4, photo-like", picture(256, 192, "photo"), dict(quality=92, subsampling=0), 33),
    ("quality 30 (coarse tables)", picture(200, 150, "photo"), dict(quality=30, subsampling=2), 24),
    ("optimised Huffman tables", picture(240, 160, "photo"), dict(quality=88, subsampling=2, optimize=True), 26),
    ("1 x 1 pixel", picture(1, 1, "smooth"), dict(quality=90), 30),
    ("a tall thin picture (7 x 300; its colour changes fully across 7 pixels, so the nearest-sample chroma differs most here: its luma alone is 48.9 dB)", picture(7, 300, "smooth"), dict(quality=90, subsampling=2), 28),
]
for name, im, kw, bar in cases:
    data = jpeg(im, **kw)
    got, out, rc = ours(data)
    ref = Image.open(io.BytesIO(data)).convert("RGB")
    if got is None or got.size != ref.size:
        ok(False, "%s: read (%s)" % (name, out.strip()))
        continue
    p = psnr(got, ref)
    ok(p >= bar, "%s: like libjpeg's reading (PSNR %.1f dB, at least %d)" % (name, p, bar))

# grey
g = picture(160, 120, "smooth").convert("L")
data = jpeg(g, quality=90)
got, out, rc = ours(data)
ref = Image.open(io.BytesIO(data)).convert("RGB")
ok(got is not None and psnr(got, ref) >= 40, "grey: like libjpeg's (%s)" % ("PSNR %.1f dB" % psnr(got, ref) if got else out.strip()))

# restart markers (Pillow passes restart_marker_blocks to libjpeg when it can)
try:
    data = jpeg(picture(320, 200, "photo"), quality=90, subsampling=2, restart_marker_blocks=3)
    has_rst = b"\xff\xdd" in data
    got, out, rc = ours(data)
    ref = Image.open(io.BytesIO(data)).convert("RGB")
    ok(has_rst and got is not None and psnr(got, ref) >= 26, "restart markers every 3 MCUs: read (%s)" % ("PSNR %.1f dB" % psnr(got, ref) if got else out.strip()))
except TypeError:
    print("(this Pillow cannot write restart markers: skipped)")

# Exif orientation: a picture with a red top-left corner; after turning, where is red?
base = Image.new("RGB", (64, 32), (0, 0, 160))
for y in range(8):
    for x in range(8): base.putpixel((x, y), (255, 0, 0))
want = {1: (0, 0), 2: (1, 0), 3: (1, 1), 4: (0, 1), 5: (0, 0), 6: (1, 0), 7: (1, 1), 8: (0, 1)}   # which corner (right?, bottom?) is red after turning
for o in range(1, 9):
    ex = Image.Exif()
    ex[0x0112] = o
    data = jpeg(base, quality=95, exif=ex.tobytes())
    got, out, rc = ours(data)
    if not got:
        ok(False, "Exif orientation %d: read (%s)" % (o, out.strip())); continue
    w, h = got.size
    size_ok = (w, h) == ((32, 64) if o >= 5 else (64, 32))
    cx, cy = want[o]
    px = got.getpixel((3 if not cx else w - 4, 3 if not cy else h - 4))
    ok(size_ok and px[0] > 200 and px[2] < 80, "Exif orientation %d: %dx%d, the red corner at the %s %s" % (o, w, h, "bottom" if cy else "top", "right" if cx else "left"))

# refused kinds, with a reason
prog = jpeg(picture(64, 48, "photo"), quality=85, progressive=True)
got, out, rc = ours(prog)
ok(got is None and rc == 3 and "progressive" in out, "a progressive JPEG is refused and says so (%s)" % out.strip())
cmyk = io.BytesIO(); Image.new("CMYK", (16, 16), (0, 0, 0, 0)).save(cmyk, "JPEG")
got, out, rc = ours(cmyk.getvalue())
ok(got is None and rc == 3 and "CMYK" in out, "a CMYK JPEG is refused and says so (%s)" % out.strip())
got, out, rc = ours(b"\x89PNG\r\n\x1a\n" + b"\0" * 40)
ok(got is None and rc == 3 and "not a JPEG" in out, "a PNG is not a JPEG (%s)" % out.strip())

# damaged files: never a crash or a memory error
good = jpeg(picture(96, 64, "photo"), quality=80, subsampling=2)
crashes = 0
for i in range(300):
    d = bytearray(good)
    if i % 3 == 0: d = d[:random.randint(2, len(d) - 1)]
    else:
        for _ in range(random.randint(1, 8)): d[random.randrange(len(d))] = random.randrange(256)
    got, out, rc = ours(bytes(d))
    if rc not in (0, 3) or "Sanitizer" in out or "runtime error" in out:
        crashes += 1
        if crashes == 1: print(out[:800])
ok(crashes == 0, "300 damaged files: no crash and no memory error (%d bad)" % crashes)
print("jpeg: %d passed, %d failed" % (passed, failed))
sys.exit(1 if failed else 0)
