#!/usr/bin/env python3
"""Host side of the vcomp bench (milestone 7, step 3). Follows vcomp's
messages on the serial line (STATE lines), drives the QEMU mouse and
keyboard through the monitor, and checks screenshots: the background, the
status box, and where the pointer is drawn.
Usage: python3 -I tests/vcomp/bench.py SERIAL_LOG MONITOR_SOCKET OUTDIR WIDTHxHEIGHT SCALE
Prints RESULT PASS|FAIL lines and a summary; exit status 0 when nothing failed."""
import math, re, socket, sys, time
import numpy as np
from PIL import Image

log, mon, out, size, scale = sys.argv[1:6]
W, H = (int(v) for v in size.split('x'))
S = int(scale)
LW, LH = W // S, H // S
res = {'pass': 0, 'fail': 0}


def result(ok, name):
    res['pass' if ok else 'fail'] += 1
    print('RESULT %s %s' % ('PASS' if ok else 'FAIL', name), flush=True)


class Monitor:
    def __init__(self, path):
        for _ in range(300):
            self.s = socket.socket(socket.AF_UNIX)
            try:
                self.s.connect(path)
                break
            except OSError:
                self.s.close()
                time.sleep(0.2)
        else:
            raise RuntimeError('cannot reach the QEMU monitor')
        self.s.settimeout(3)
        self.read()

    def read(self):
        data = b''
        try:
            while not data.endswith(b'(qemu) '):
                chunk = self.s.recv(65536)
                if not chunk:
                    break
                data += chunk
        except (socket.timeout, OSError):
            pass
        return data

    def cmd(self, c):
        self.s.sendall(c.encode() + b'\n')
        return self.read()


def serial():
    try:
        return open(log, errors='replace').read()
    except OSError:
        return ''


def wait_for(text, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if text in serial():
            return True
        time.sleep(0.25)
    return False


STATE = re.compile(r'STATE (\w+) px=(-?[\d.]+) py=(-?[\d.]+) buttons=(\d+) wheel=(-?[\d.]+),(-?[\d.]+) keys=(\d+) '
                   r'lastkey=(\d+)([du]) events=(\d+) frames=(\d+) flips=(\d+) mode=(\w+) devices=(\d+) fps=([\d.]+) paint=([\d.]+) show=([\d.]+)')


def last_state():
    m = None
    for m in STATE.finditer(serial()):
        pass
    if not m:
        return None
    g = m.groups()
    return dict(why=g[0], px=float(g[1]), py=float(g[2]), buttons=int(g[3]), wh=float(g[4]), wv=float(g[5]),
                keys=int(g[6]), lastkey=int(g[7]), keydown=g[8] == 'd', events=int(g[9]), frames=int(g[10]),
                flips=int(g[11]), mode=g[12], devices=int(g[13]), fps=float(g[14]), paint=float(g[15]), show=float(g[16]))


def settle(prev_events, timeout=15):
    """Wait for a STATE line that has seen more events than prev_events and then stays the same."""
    end = time.time() + timeout
    last = None
    while time.time() < end:
        st = last_state()
        if st and st['events'] > prev_events:
            if last == st:
                return st
            last = st
        time.sleep(0.6)
    return last_state()


# ---- the expected background ---------------------------------------------------

def background():
    stops = [(0.0, (0x0b, 0x12, 0x20)), (0.55, (0x05, 0x07, 0x0c)), (1.0, (0, 0, 0))]
    lut = np.zeros((4096, 3), dtype=np.int32)
    for i in range(4096):
        t = i / 4095
        s = 0 if t < stops[1][0] else 1
        f = (t - stops[s][0]) / (stops[s + 1][0] - stops[s][0])
        lut[i] = [int(stops[s][1][c] + (stops[s + 1][1][c] - stops[s][1][c]) * f + 0.5) for c in range(3)]
    a = math.radians(160)
    dx, dy = math.sin(a), -math.cos(a)
    length = abs(W * dx) + abs(H * dy)
    ys, xs = np.mgrid[0:H, 0:W]
    t = ((xs + 0.5 - W / 2) * dx + (ys + 0.5 - H / 2) * dy) / length + 0.5
    idx = (np.clip(t, 0, 1) * 4095 + 0.5).astype(np.int32)
    return lut[idx]


def hot(px, py):
    return int(px * S), int(py * S)


def shot(m, name):
    m.cmd('screendump %s/%s.ppm' % (out, name))
    time.sleep(1.0)
    im = Image.open('%s/%s.ppm' % (out, name)).convert('RGB')
    im.save('%s/%s.png' % (out, name))
    return np.asarray(im).astype(np.int32)


def cursor_at(img, px, py):
    """White inside the arrow and the dark outline just left of it."""
    hx, hy = hot(px, py)
    ok = True
    inside = (hx + 2 * S, hy + 6 * S)
    edge = (hx - 1, hy + 6 * S)
    if inside[0] < W and inside[1] < H:
        ok &= tuple(img[inside[1], inside[0]]) == (255, 255, 255)
    if edge[0] >= 0 and edge[1] < H:
        ok &= tuple(img[edge[1], edge[0]]) == (16, 16, 16)
    return bool(ok)


def background_ok(img, bg, px, py, old=None):
    """Everything outside the status box and the pointer(s) is the background (within 1 level)."""
    mask = np.ones((H, W), dtype=bool)
    mask[:520, :1300] = False                       # the status box
    for p in [(px, py)] + ([old] if old else []):
        hx, hy = hot(*p)
        mask[max(0, hy - 4 * S):hy + 26 * S, max(0, hx - 4 * S):hx + 18 * S] = False
    diff = np.abs(img - bg).max(axis=2)
    bad = int(((diff > 1) & mask).sum())
    return bad


m = Monitor(mon)

# ---- start-up -------------------------------------------------------------------
if not wait_for('vcomp: input ready', 240):
    result(False, 'vcomp started (no "input ready" line; see serial log)')
    sys.exit(1)
txt = serial()
result('(page flipping)' in txt, 'first picture shown with page flipping (log: %s)' %
       (re.search(r'first picture shown \(([^)]*)\)', txt).group(1) if 'first picture shown' in txt else 'none'))
result(re.search(r'vcomp: display \S+ \(bochs-drm\) %dx%d' % (W, H), txt) is not None, 'display is %dx%d (bochs driver)' % (W, H))
result('first picture shown' in txt and 'page flip failed' not in txt, 'no page-flip failure at start')
st = settle(-1)
result(st is not None and st['devices'] >= 2, 'libinput found devices (%s)' % (st['devices'] if st else 'no STATE line'))
names = re.findall(r'vcomp: input device: (.*) \(', txt)
result(any('Mouse' in n for n in names) and any('Keyboard' in n for n in names), 'mouse and keyboard seen: %s' % '; '.join(names))
bg = background()

# ---- first picture ---------------------------------------------------------------
time.sleep(1.5)
img = shot(m, 'start')
result(img.shape[:2] == (H, W), 'screenshot is %dx%d' % (W, H))
result(abs(st['px'] - LW / 2) < 1 and abs(st['py'] - LH / 2) < 1, 'pointer starts in the centre (%.1f, %.1f)' % (st['px'], st['py']))
result(cursor_at(img, st['px'], st['py']), 'pointer arrow drawn at its place (white inside, dark outline)')
bad = background_ok(img, bg, st['px'], st['py'])
result(bad == 0, 'background outside the box and pointer matches the slant (%d pixels off)' % bad)
result(tuple(img[34, 34]) == (0x14, 0x23, 0x3a), 'status box is drawn')

# ---- mouse -----------------------------------------------------------------------
old = (st['px'], st['py'])
ev = st['events']
m.cmd('mouse_move 120 70')
time.sleep(0.4)
m.cmd('mouse_move 40 -20')
st = settle(ev)
result(st['px'] > old[0] + 50 and st['py'] > old[1] + 10 and st['px'] < old[0] + 400, 'mouse moves the pointer right and down (%.1f, %.1f)' % (st['px'], st['py']))
img = shot(m, 'moved')
result(cursor_at(img, st['px'], st['py']), 'pointer drawn at its new place')
bad = background_ok(img, bg, st['px'], st['py'], old)
result(bad == 0, 'old pointer position is background again (%d pixels off)' % bad)
hx, hy = hot(*old)
result(tuple(img[hy + 6 * S, hx + 2 * S]) != (255, 255, 255), 'no leftover of the old arrow')

ev = st['events']
m.cmd('mouse_button 1')
time.sleep(0.5)
st = settle(ev)
result(st['buttons'] == 1, 'left button down is seen (buttons=%d)' % st['buttons'])
ev = st['events']
m.cmd('mouse_button 0')
time.sleep(0.5)
st = settle(ev)
result(st['buttons'] == 0, 'left button up is seen (buttons=%d)' % st['buttons'])

ev = st['events']
m.cmd('mouse_move 0 0 1')
time.sleep(0.5)
st = settle(ev)
result(st['wv'] != 0, 'wheel turn is seen (scroll %.1f)' % st['wv'])

# ---- keyboard ---------------------------------------------------------------------
ev, k0 = st['events'], st['keys']
m.cmd('sendkey a')
time.sleep(0.5)
st = settle(ev)
result(st['keys'] == k0 + 1 and st['lastkey'] == 30, 'key a arrives as code 30 (keys +%d, last %d)' % (st['keys'] - k0, st['lastkey']))

# ---- edges: the pointer stops at the screen edges ----------------------------------------
ev = st['events']
for _ in range(60):
    m.cmd('mouse_move -127 -127')
st = settle(ev, 30)
result(st['px'] == 0 and st['py'] == 0, 'pointer stops at the top-left corner (%.1f, %.1f)' % (st['px'], st['py']))
img = shot(m, 'corner')
result(cursor_at(img, 0, 0), 'pointer drawn in the corner')
ev = st['events']
for _ in range(80):
    m.cmd('mouse_move 127 127')
st = settle(ev, 30)
result(st['px'] == LW - 1 and st['py'] == LH - 1, 'pointer stops at the bottom-right corner (%.1f, %.1f)' % (st['px'], st['py']))
img = shot(m, 'corner2')
hx, hy = hot(st['px'], st['py'])
result(tuple(img[hy, hx]) != tuple(bg[hy, hx]), 'pointer drawn at the last pixel row and column')

# ---- many small moves, paced like a real mouse: no page-flip trouble ---------------------------------------------
ev, f0 = st['events'], st['flips']
for i in range(150):
    m.cmd('mouse_move %d %d' % (5 if i % 2 else -5, 3 if i % 2 else -3))
    time.sleep(0.02)
st = settle(ev, 30)
result(st['mode'] == 'flip' and st['events'] - ev >= 40 and st['flips'] - f0 >= 20,
       'a steady 150 moves: still page flipping, %d events, %d more frames' % (st['events'] - ev, st['flips'] - f0))
txt = serial()
result('page flip failed' not in txt and 'did not complete' not in txt, 'no page-flip problems in the log')

# ---- speed test: whole-screen frames one after the other ---------------------------------------
ev, f0 = st['events'], st['flips']
m.cmd('sendkey spc')
time.sleep(4)
m.cmd('screendump %s/stress.ppm' % out)
time.sleep(1.5)
simg = np.asarray(Image.open('%s/stress.ppm' % out).convert('RGB')).astype(np.int32)
blue = int((np.abs(simg - np.array([0x4a, 0x7a, 0xc4])).max(axis=2) == 0).sum())
m.cmd('sendkey spc')
st = settle(ev, 20)
result(st['mode'] == 'flip' and st['flips'] - f0 >= 10, 'speed test: whole-screen frames keep flowing (%d frames, last frame paint %.1f ms, show %.1f ms)' % (st['flips'] - f0, st['paint'], st['show']))
result(blue >= 200 * 200 * 0.9, 'speed test: the moving box is on screen (%d blue pixels)' % blue)

# ---- ending ------------------------------------------------------------------------------
m.cmd('sendkey esc')
result(wait_for('vcomp: bye', 30), 'Esc ends the test cleanly')
result(wait_for('READY:done', 30), 'vcomp exited and the guest finished')
txt = serial()
result('vcomp exited with 0' in txt, 'exit status 0')
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
