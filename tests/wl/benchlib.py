#!/usr/bin/env python3
"""Shared parts of the Wayland benches (milestone 7): connecting to the QEMU monitor, the QMP socket and the
guest's control line, reading the serial log and vcomp's STATE lines, moving the pointer, taking screenshots
and building the pictures the windows must show. Used by bench.py (windows), animbench.py (animations) and
the shell benches. Reads the command line of the bench that imports it:
  SERIAL_LOG MONITOR_SOCKET CONTROL_SOCKET OUTDIR WIDTHxHEIGHT SCALE QMP_SOCKET"""
import json, math, re, socket, sys, time
import numpy as np
from PIL import Image

log, mon, ctlpath, out, size, scale, qmppath = sys.argv[1:8]
W, H = (int(v) for v in size.split('x'))
S = int(scale)
LW, LH = W // S, H // S
res = {'pass': 0, 'fail': 0}


def result(ok, name):
    res['pass' if ok else 'fail'] += 1
    print('RESULT %s %s' % ('PASS' if ok else 'FAIL', name), flush=True)


def connect(path, tries=300):
    for _ in range(tries):
        s = socket.socket(socket.AF_UNIX)
        try:
            s.connect(path)
            return s
        except OSError:
            s.close()
            time.sleep(0.2)
    raise RuntimeError('cannot reach %s' % path)


class Monitor:
    def __init__(self, path):
        self.s = connect(path)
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


class Qmp:
    """QEMU's machine protocol, used only to press and release single keys (the monitor cannot hold a key and look at the screen meanwhile)."""
    def __init__(self, path):
        self.s = connect(path)
        self.s.settimeout(5)
        self.f = self.s.makefile('rb')
        self.f.readline()                                   # the greeting
        self.cmd({'execute': 'qmp_capabilities'})

    def cmd(self, c):
        self.s.sendall(json.dumps(c).encode() + b'\n')
        while True:
            line = self.f.readline()
            if not line:
                return None
            r = json.loads(line)
            if 'return' in r or 'error' in r:
                return r

    def keys(self, down, *names):
        evs = [{'type': 'key', 'data': {'down': down, 'key': {'type': 'qcode', 'data': n}}} for n in names]
        return self.cmd({'execute': 'input-send-event', 'arguments': {'events': evs}})


def serial():
    try:
        return open(log, errors='replace').read()
    except OSError:
        return ''


def mark():
    return len(serial())


def wait_re(pattern, pos=0, timeout=20):
    """Wait for a regular expression in the serial log after position pos; returns the match or None."""
    end = time.time() + timeout
    rx = re.compile(pattern)
    while time.time() < end:
        mt = rx.search(serial(), pos)
        if mt:
            return mt
        time.sleep(0.25)
    return None


def wait_for(text, timeout, pos=0):
    return wait_re(re.escape(text), pos, timeout) is not None


def count(pattern, pos=0):
    return len(re.findall(pattern, serial()[pos:]))


STATE = re.compile(r'STATE (\w+) px=(-?[\d.]+) py=(-?[\d.]+) buttons=(\d+) wheel=(-?[\d.]+),(-?[\d.]+) keys=(\d+) '
                   r'lastkey=(\d+)([du]) events=(\d+) frames=(\d+) flips=(\d+) mode=(\w+) devices=(\d+) fps=([\d.]+) paint=([\d.]+) show=([\d.]+)')


def last_state():
    m = None
    for m in STATE.finditer(serial()):
        pass
    if not m:
        return None
    g = m.groups()
    return dict(px=float(g[1]), py=float(g[2]), buttons=int(g[3]), events=int(g[9]), frames=int(g[10]), flips=int(g[11]), mode=g[12])


def settle(prev_events, timeout=10):
    end = time.time() + timeout
    last = None
    while time.time() < end:
        st = last_state()
        if st and st['events'] > prev_events:
            if last == st:
                return st
            last = st
        time.sleep(0.25)
    return last_state()


mc = Monitor(mon)
qmp = Qmp(qmppath)
ctl = connect(ctlpath)


def guest(cmd):
    ctl.sendall(cmd.encode() + b'\n')


def key(name, wait=0.7):
    mc.cmd('sendkey %s' % name)
    time.sleep(wait)


def goto(tx, ty):
    """Move the pointer to a logical position, reading where it is from vcomp's STATE lines."""
    st = last_state()
    for _ in range(30):
        dx, dy = tx - st['px'], ty - st['py']
        if abs(dx) <= 2 and abs(dy) <= 2:
            return st
        sx = int(max(-40, min(40, dx))) or (1 if dx > 0 else -1)
        sy = int(max(-40, min(40, dy))) or (1 if dy > 0 else -1)
        ev = st['events']
        mc.cmd('mouse_move %d %d' % (sx if abs(dx) > 2 else 0, sy if abs(dy) > 2 else 0))
        st = settle(ev, 6) or st
    return st


def click(tx, ty):
    st = goto(tx, ty)
    mc.cmd('mouse_button 1')
    time.sleep(0.3)
    mc.cmd('mouse_button 0')
    time.sleep(0.8)
    return st


# ---- expected pictures ------------------------------------------------------------------

TITLE_H, BORDER, RADIUS, BTN_W = 32, 1, 10, 40
COL_BORDER, COL_TITLE_FOCUS, COL_TITLE_IDLE = 0x323642, 0x151e30, 0x12161f
COL_TEXT, COL_SELECT, COL_ACCENT, COL_PANEL = 0xe8eaf0, 0x1f3a5f, 0x4a7ac4, 0x12141a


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


def rgb(v):
    return np.array([(v >> 16) & 255, (v >> 8) & 255, v & 255], dtype=np.int32)


def win_picture(lw, lh, color, box_x=None):
    """What wltest draws, in logical pixels: the colour, a white 20x20 marker top left, a yellow one bottom right,
    and (while animating) a blue 16x16 box at box_x."""
    im = np.zeros((lh, lw, 3), dtype=np.int32)
    im[:, :] = rgb(color)
    im[:20, :20] = rgb(0xffffff)
    im[lh - 20:, lw - 20:] = rgb(0xffff00)
    if box_x is not None:
        by = lh // 2 - 8
        im[by:by + 16, box_x:box_x + 16] = rgb(0x3050ff)
    return np.repeat(np.repeat(im, S, axis=0), S, axis=1)


KINDS = {'f': (BORDER, TITLE_H, RADIUS), 's': (BORDER, TITLE_H, 0), 'm': (0, TITLE_H, 0), 'u': (0, 0, 0)}
STATE_KIND = {'floating': 'f', 'left': 's', 'right': 's', 'maximized': 'm', 'fullscreen': 'u'}


def Win(x, y, w, h, color, box=None, kind='f', focus=False):
    """A window as the bench expects to see it: content corner and size (logical), picture colour, frame kind
    (f floating, s snapped, m maximised, u full screen) and whether it has the focus."""
    return dict(x=x, y=y, w=w, h=h, color=color, box=box, kind=kind, focus=focus)


def frame_of(wd):
    b, t, r = KINDS[wd['kind']]
    return b, t, r, wd['x'] - b, wd['y'] - t - b, wd['w'] + 2 * b, wd['h'] + t + 2 * b


def compose(bg, windows, outlines=(), nocare=()):
    """Expected screen and a mask of the pixels that are compared. Not compared: the rounded corners, the
    title text and the three buttons (checked on their own), the pointer, and the rectangles in nocare (physical)."""
    img = bg.copy()
    care = np.ones((H, W), dtype=bool)

    def fill(lx, ly, lw, lh, color):
        x0, y0 = max(0, lx * S), max(0, ly * S)
        x1, y1 = min(W, (lx + lw) * S), min(H, (ly + lh) * S)
        if x1 > x0 and y1 > y0:
            img[y0:y1, x0:x1] = rgb(color)

    for wd in windows:
        b, t, r, fx, fy, fw, fh = frame_of(wd)
        fill(fx, fy, fw, fh, COL_BORDER)
        if t:
            fill(fx + b, fy + b, fw - 2 * b, t, COL_TITLE_FOCUS if wd['focus'] else COL_TITLE_IDLE)
        pic = win_picture(wd['w'], wd['h'], wd['color'], wd['box'])
        x0, y0 = wd['x'] * S, wd['y'] * S
        x1, y1 = min(W, x0 + pic.shape[1]), min(H, y0 + pic.shape[0])
        if x1 > x0 and y1 > y0:
            img[y0:y1, x0:x1] = pic[:y1 - y0, :x1 - x0]
        care[max(0, fy * S):max(0, (fy + fh) * S), max(0, fx * S):max(0, (fx + fw) * S)] = True
        if r:
            R = r * S
            for cx, cy in ((fx * S, fy * S), ((fx + fw) * S - R, fy * S), (fx * S, (fy + fh) * S - R), ((fx + fw) * S - R, (fy + fh) * S - R)):
                care[max(0, cy):max(0, cy + R), max(0, cx):max(0, cx + R)] = False
        if t:
            tx0, tx1 = (fx + b + 8) * S, (fx + fw - b - 3 * BTN_W) * S
            care[max(0, (fy + b + 6) * S):max(0, (fy + b + 26) * S), max(0, tx0):max(0, tx1)] = False
            care[max(0, (fy + b) * S):max(0, (fy + b + TITLE_H) * S), max(0, tx1):max(0, (fx + fw - b) * S)] = False
    for (ox, oy, ow, oh, color) in outlines:               # a one-pixel-wide (logical) outline, not filled
        for (x0, y0, x1, y1) in ((ox, oy, ox + ow, oy + 1), (ox, oy + oh - 1, ox + ow, oy + oh), (ox, oy, ox + 1, oy + oh), (ox + ow - 1, oy, ox + ow, oy + oh)):
            img[y0 * S:y1 * S, x0 * S:x1 * S] = rgb(color)
    for (x0, y0, x1, y1) in nocare:
        care[max(0, y0):y1, max(0, x0):x1] = False
    return img, care


def shot(name):
    mc.cmd('screendump %s/%s.ppm' % (out, name))
    time.sleep(1.2)
    im = Image.open('%s/%s.ppm' % (out, name)).convert('RGB')
    im.save('%s/%s.png' % (out, name))
    return np.asarray(im).astype(np.int32)


def differs(img, expected, st):
    """Number of compared pixels that differ by more than one level, outside the pointer."""
    exp, care = expected
    care = care.copy()
    hx, hy = int(st['px'] * S), int(st['py'] * S)
    care[max(0, hy - 18 * S):hy + 30 * S, max(0, hx - 18 * S):hx + 20 * S] = False
    diff = np.abs(img - exp).max(axis=2)
    return int(((diff > 1) & care).sum())


def bbox_of(img, color):
    m = (np.abs(img - rgb(color)).max(axis=2) == 0)
    if not m.any():
        return None
    ys, xs = np.where(m)
    return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def px(img, lx, ly):
    return img[int(ly * S), int(lx * S)]


def has(img, lx, ly, color, tol=2):
    return int(np.abs(px(img, lx, ly) - rgb(color)).max()) <= tol


def bright_count(img, x0, y0, x1, y1):
    """How many pixels of a logical rectangle are light (title text on the dark title bar)."""
    reg = img[y0 * S:y1 * S, x0 * S:x1 * S]
    return int((reg.min(axis=2) > 150).sum())


def placed(n, w, h):
    """Where vcomp puts the content of the n-th floating window (0, 1, ...): in the middle, 40 pixels more each time."""
    fw, fh = w + 2 * BORDER, h + TITLE_H + 2 * BORDER
    step = n % 8 * 40
    fx, fy = (LW - fw) // 2 + step, (LH - fh) // 2 + step
    fx, fy = max(0, min(fx, LW - fw)), max(0, min(fy, LH - fh))
    return fx + BORDER, fy + TITLE_H + BORDER


MAPPED = re.compile(r'vcomp: window mapped at (-?\d+),(-?\d+) size (\d+)x(\d+) title "([^"]*)"')
WMLINE = re.compile(r'vcomp: wm (\w+) "([^"]*)" at (-?\d+),(-?\d+) size (\d+)x(\d+) state=([\w,]+) active=(\d)')


def window_pos(title):
    for mt in MAPPED.finditer(serial()):
        if mt.group(5) == title:
            return int(mt.group(1)), int(mt.group(2)), int(mt.group(3)), int(mt.group(4))
    return None


def wm(title, pos=0):
    """The last window-management line vcomp printed for this window: where it is, how big, its state."""
    last = None
    for mt in WMLINE.finditer(serial()[pos:]):
        if mt.group(2) == title:
            last = mt
    if not last:
        return None
    g = last.groups()
    return dict(why=g[0], x=int(g[2]), y=int(g[3]), w=int(g[4]), h=int(g[5]), state=g[6], active=g[7] == '1')


def kind_of(d):
    return STATE_KIND[d['state'].split(',')[0]]


def as_win(d, color, focus=False, box=None):
    return Win(d['x'], d['y'], d['w'], d['h'], color, box, kind_of(d), focus)


def frame_xywh(d):
    b, t, r, fx, fy, fw, fh = frame_of(as_win(d, 0))
    return fx, fy, fw, fh


def hold(down):
    mc.cmd('mouse_button 1' if down else 'mouse_button 0')


def push(dx, dy, times=40):
    """Shove the pointer against a screen edge until it stops there (the pointer position comes from vcomp's STATE lines)."""
    extra = 0
    for _ in range(times):
        st = last_state()
        at_edge = (dx < 0 and st['px'] <= 0.5) or (dx > 0 and st['px'] >= LW - 1.5) or (dy < 0 and st['py'] <= 0.5) or (dy > 0 and st['py'] >= LH - 1.5)
        if at_edge:
            extra += 1
            if extra > 2:
                break
        mc.cmd('mouse_move %d %d' % (dx, dy))
        time.sleep(0.1)
    time.sleep(0.8)


def drag(x0, y0, x1, y1, release=True):
    """Press at (x0, y0), move to (x1, y1), release. Returns the pointer positions at press and at the end."""
    a = goto(x0, y0)
    hold(True)
    time.sleep(0.3)
    b = goto(x1, y1)
    time.sleep(0.4)
    if release:
        hold(False)
        time.sleep(0.9)
    return a, b


def sprite_box(img, st):
    """Bounding box (physical) of the light pixels of the pointer picture around the pointer."""
    hx, hy = int(st['px'] * S), int(st['py'] * S)
    x0, y0 = max(0, hx - 24 * S), max(0, hy - 24 * S)
    reg = img[y0:hy + 24 * S, x0:hx + 24 * S]
    m = reg.min(axis=2) >= 240
    if not m.any():
        return None
    ys, xs = np.where(m)
    return (int(xs.min()) + x0 - hx, int(ys.min()) + y0 - hy, int(xs.max()) + 1 + x0 - hx, int(ys.max()) + 1 + y0 - hy)
