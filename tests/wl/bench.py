#!/usr/bin/env python3
"""Host side of the Wayland bench (milestone 7, step 4). Starts the test client
wltest inside the guest (commands go over the second serial line), moves the
QEMU mouse and presses keys through the monitor, reads what vcomp and the
clients print on the first serial line, and compares screenshots with the
pictures the test windows must show.
Usage: python3 -I tests/wl/bench.py SERIAL_LOG MONITOR_SOCKET CONTROL_SOCKET OUTDIR WIDTHxHEIGHT SCALE
Prints RESULT PASS|FAIL lines and a summary; exit status 0 when nothing failed."""
import math, re, socket, sys, time
import numpy as np
from PIL import Image

log, mon, ctlpath, out, size, scale = sys.argv[1:7]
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
        time.sleep(0.6)
    return last_state()


mc = Monitor(mon)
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


def compose(bg, windows, extra=()):
    """windows: bottom to top, each (x, y, lw, lh, color, box_x); extra: solid rectangles (x, y, lw, lh, color), logical."""
    img = bg.copy()
    for (x, y, lw, lh, color, box_x) in windows:
        pic = win_picture(lw, lh, color, box_x)
        x0, y0 = x * S, y * S
        x1, y1 = min(W, x0 + pic.shape[1]), min(H, y0 + pic.shape[0])
        if x1 > x0 and y1 > y0:
            img[y0:y1, x0:x1] = pic[:y1 - y0, :x1 - x0]
    for (x, y, lw, lh, color) in extra:
        img[y * S:(y + lh) * S, x * S:(x + lw) * S] = rgb(color)
    return img


def shot(name):
    mc.cmd('screendump %s/%s.ppm' % (out, name))
    time.sleep(1.2)
    im = Image.open('%s/%s.ppm' % (out, name)).convert('RGB')
    im.save('%s/%s.png' % (out, name))
    return np.asarray(im).astype(np.int32)


def differs(img, expected, st):
    """Number of pixels that differ by more than one level, outside the pointer."""
    mask = np.ones((H, W), dtype=bool)
    hx, hy = int(st['px'] * S), int(st['py'] * S)
    mask[max(0, hy - 4 * S):hy + 26 * S, max(0, hx - 4 * S):hx + 18 * S] = False
    diff = np.abs(img - expected).max(axis=2)
    return int(((diff > 1) & mask).sum())


def bbox_of(img, color):
    m = (np.abs(img - rgb(color)).max(axis=2) == 0)
    if not m.any():
        return None
    ys, xs = np.where(m)
    return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def window_pos(title):
    for mt in re.finditer(r'vcomp: window mapped at (-?\d+),(-?\d+) size (\d+)x(\d+) title "([^"]*)"', serial()):
        if mt.group(5) == title:
            return int(mt.group(1)), int(mt.group(2)), int(mt.group(3)), int(mt.group(4))
    return None


# ---- start-up ----------------------------------------------------------------------------
if not wait_for('READY:socket', 240):
    result(False, 'guest started vcomp and its socket (see serial log)')
    sys.exit(1)
result(wait_for('vcomp: Wayland socket wayland-0', 30), 'vcomp opened the Wayland socket wayland-0')
result(wait_for('first picture shown', 30), 'first picture shown')
time.sleep(1)
bg = background()
st = last_state()

# ---- window A: protocol start-up, picture, animation with frame callbacks ----------------------
p0 = mark()
guest('wltest win A 400 300 c03030 --secs 300 --anim > /dev/console 2>&1 &')
result(wait_re(r'CLIENT A: mapped-request', p0, 30) is not None, 'client A connected and sent its first picture')
result(wait_re(r'vcomp: window mapped at', p0, 20) is not None, 'vcomp mapped window A')
txt = serial()[p0:]
for what, pat in [('all the globals are offered', r'CLIENT A: globals ok'),
                  ('wl_output tells scale %d' % S, r'CLIENT A: output scale %d' % S),
                  ('wl_output tells the mode %dx%d' % (W, H), r'CLIENT A: output mode %dx%d' % (W, H)),
                  ('first configure has no size (the app chooses)', r'CLIENT A: configure 0x0 states=\n'),
                  ('configure bounds are the logical screen %dx%d' % (LW, LH), r'CLIENT A: bounds %dx%d' % (LW, LH)),
                  ('window capabilities are announced', r'CLIENT A: wm_capabilities count=2'),
                  ('A gets the keyboard (no keymap, raw codes)', r'CLIENT A: keymap format=0'),
                  ('key repeat info is sent', r'CLIENT A: repeat rate=25 delay=600'),
                  ('keyboard enter', r'CLIENT A: keyboard enter'),
                  ('activated state follows the focus', r'CLIENT A: configure 0x0 states=activated')]:
    result(re.search(pat, txt) is not None, what)
posA = window_pos('A')
ex = ((LW - 400) // 2, (LH - 300) // 2)
result(posA is not None and posA[:2] == ex and posA[2:] == (400, 300), 'window A is in the middle: %s (expected %s)' % (posA[:2] if posA else None, ex))
m = wait_re(r'CLIENT A: ANIM frames=(\d+) ms=(\d+) last_x=(\d+)', p0, 40)
result(m is not None and int(m.group(1)) == 60, 'frame callbacks: 60 frames came')
fr_ms = int(m.group(2)) if m else 0
result(m is not None and 300 <= fr_ms <= 8000, 'frames are paced by the display (%d ms for 60 frames)' % fr_ms)
box_x = int(m.group(3)) if m else None
time.sleep(1)
st = last_state()
img = shot('A')
bad = differs(img, compose(bg, [posA + (0xc03030, box_x)]), st)
result(bad == 0, 'window A on screen matches its picture, the box moved cleanly by damage only (%d pixels off)' % bad)
result(re.search(r'CLIENT A: pointer enter %.1f %.1f' % (st['px'] - posA[0], st['py'] - posA[1]), serial()) is not None,
       'pointer enter at the right place inside A (%.1f, %.1f)' % (st['px'] - posA[0], st['py'] - posA[1]))

# ---- pointer, buttons, wheel, keys reach the focused window ------------------------------------
p1 = mark()
ev = st['events']
mc.cmd('mouse_move 30 20')
st = settle(ev)
mt = None
for mt in re.finditer(r'CLIENT A: pointer motion (-?[\d.]+) (-?[\d.]+)', serial()[p1:]):
    pass
result(mt is not None and abs(float(mt.group(1)) - (st['px'] - posA[0])) <= 1 and abs(float(mt.group(2)) - (st['py'] - posA[1])) <= 1,
       'pointer motion reaches A in window coordinates (%s)' % (mt.groups() if mt else None,))
p1 = mark()
mc.cmd('mouse_button 1'); time.sleep(0.4); mc.cmd('mouse_button 0'); time.sleep(0.6)
result(wait_re(r'CLIENT A: pointer button 272 down', p1, 5) is not None and wait_re(r'CLIENT A: pointer button 272 up', p1, 5) is not None,
       'left button down and up reach A')
p1 = mark()
mc.cmd('mouse_move 0 0 1'); time.sleep(1)
result(re.search(r'CLIENT A: pointer axis 0 -?\d', serial()[p1:]) is not None and re.search(r'CLIENT A: pointer axis_discrete 0 -?\d', serial()[p1:]) is not None,
       'wheel turn reaches A as scroll and as a discrete step')
p1 = mark()
key('a')
result(re.search(r'CLIENT A: key 30 down', serial()[p1:]) is not None and re.search(r'CLIENT A: key 30 up', serial()[p1:]) is not None, 'key a reaches A as code 30')
p1 = mark()
key('shift-b')
t1 = serial()[p1:]
result('CLIENT A: key 48 down' in t1 and re.search(r'CLIENT A: modifiers depressed=1 ', t1) is not None and re.search(r'CLIENT A: modifiers depressed=0 ', t1) is not None,
       'shift is reported as a modifier while held')
p1 = mark()
key('esc')
result('CLIENT A: key 1 down' in serial()[p1:] and 'vcomp: bye' not in serial(), 'Esc goes to the app that has the keyboard and does not end vcomp')

# ---- window B (an app that knows nothing about scale), stacking, focus, raising -----------------
p2 = mark()
guest('wltest win B 500 350 30c030 --secs 300 --scale1 > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "B"', p2, 30) is not None, 'window B appeared')
time.sleep(1.5)
posB = window_pos('B')
exB = ((LW - 500) // 2 + 40, (LH - 350) // 2 + 40)
result(posB is not None and posB[:2] == exB, 'window B is placed one step down and right: %s (expected %s)' % (posB[:2] if posB else None, exB))
t2 = serial()[p2:]
result('CLIENT B: keyboard enter' in t2 and 'CLIENT A: keyboard leave' in t2, 'the keyboard focus moved to the new window')
st = last_state()
img = shot('AB')
bad = differs(img, compose(bg, [posA + (0xc03030, box_x), posB + (0x30c030, None)]), st)
result(bad == 0, 'B is on top of A; B (scale 1) is enlarged correctly (%d pixels off)' % bad)

p3 = mark()
click(700, 307)                            # a spot of A that B does not cover
t3 = serial()[p3:]
result('CLIENT A: keyboard enter' in t3 and 'CLIENT B: keyboard leave' in t3, 'clicking A gives it the keyboard focus')
st = last_state()
img = shot('BA')
bad = differs(img, compose(bg, [posB + (0x30c030, None), posA + (0xc03030, box_x)]), st)
result(bad == 0, 'clicking A brought it to the top (%d pixels off)' % bad)

# ---- clipboard: only the focused app may set and read it -----------------------------------------
p4 = mark()
key('c')
result('CLIENT A: clipboard set' in serial()[p4:], 'A copies')
p5 = mark()
click(960, 640)                            # a spot of B that A does not cover
t5 = serial()[p5:]
result('CLIENT B: keyboard enter' in t5, 'clicking B gives it the focus')
result('CLIENT B: clipboard offered (text)' in t5, 'B is offered the clipboard when it gets the focus')
result('CLIENT A: clipboard empty' in t5, 'A, which lost the focus, is told the clipboard is empty')
p6 = mark()
key('v', 1.5)
t6 = serial()[p6:]
result('CLIENT B: clipboard text "voidix-clipboard-test"' in t6, 'B pastes what A copied')
sends_before = count(r'CLIENT A: clipboard send requested')
p7 = mark()
guest('wltest win C 200 150 3030c0 --secs 300 --snoop 12 > /dev/console 2>&1 &')
result(wait_re(r'CLIENT C: clipboard offered \(text\)', p7, 30) is not None, 'C gets the clipboard offer when its window opens (it has the focus)')
t_c = time.time()
click(960, 640)                            # back to B: C loses the focus
result(wait_re(r'CLIENT C: clipboard empty', p7, 10) is not None, 'C, no longer focused, is told the clipboard is empty')
result(wait_re(r'CLIENT C: SNOOP', p7, 40) is not None, 'C tried to read its old clipboard offer from the background')
result('CLIENT C: SNOOP got nothing' in serial()[p7:] and count(r'CLIENT A: clipboard send requested') == sends_before,
       'the background app got nothing and the owner was never asked')

# ---- popup with a grab -----------------------------------------------------------------------------------
click(700, 307)                            # A on top again, with the focus
p8 = mark()
key('p', 1.5)
t8 = serial()[p8:]
posA = window_pos('A')
result('CLIENT A: popup requested' in t8 and re.search(r'CLIENT A: popup configure 10,30 120x80', t8) is not None, 'popup is placed under the anchor rectangle (configure 10,30 120x80)')
result('CLIENT A: popup committed' in t8, 'popup picture committed')
time.sleep(1)
st = last_state()
img = shot('popup')
bb = bbox_of(img, 0xff8800)
ex_bb = ((posA[0] + 10) * S, (posA[1] + 30) * S, (posA[0] + 130) * S, (posA[1] + 110) * S)
result(bb == ex_bb, 'popup is on screen at %s (expected %s)' % (bb, ex_bb))
p9 = mark()
click(100, 100)                            # on the background: outside every window
result(wait_re(r'CLIENT A: popup done', p9, 10) is not None, 'a click outside dismisses the popup')
time.sleep(0.5)
img = shot('popup-gone')
result(bbox_of(img, 0xff8800) is None, 'popup is gone from the screen')
st = last_state()
bad = differs(img, compose(bg, [window_pos('C') + (0x3030c0, None), window_pos('B') + (0x30c030, None), posA + (0xc03030, box_x)]), st)
result(bad == 0, 'the screen is exactly the three windows again (%d pixels off)' % bad)

# ---- maximise and restore -------------------------------------------------------------------------------------
p10 = mark()
key('m', 1.5)
t10 = serial()[p10:]
result(re.search(r'CLIENT A: configure %dx%d states=maximized,activated' % (LW, LH), t10) is not None, 'maximise: configure with the full screen size and the maximized state')
time.sleep(1)
st = last_state()
img = shot('maximized')
bad = differs(img, compose(bg, [(0, 0, LW, LH, 0xc03030, None)]), st)
result(bad == 0, 'A now fills the whole screen (%d pixels off)' % bad)
p11 = mark()
key('m', 1.5)
result(re.search(r'CLIENT A: configure 400x300 states=activated', serial()[p11:]) is not None, 'restore: configure with the old size')

# ---- bad clients ----------------------------------------------------------------------------------------------------
cases = [('buffer-before-configure', 3), ('bad-serial', 4), ('wrong-scale', None), ('huge-buffer', None), ('role-twice', 2), ('destroy-order', 6), ('shrink-memory', None)]
for case, code in cases:
    pc = mark()
    guest('wltest abuse %s > /dev/console 2>&1 &' % case)
    mt = wait_re(r'CLIENT %s: ABUSE %s: (refused, error (\d+) on ([\w?]+)|NOT REFUSED[^\n]*)' % (case, case), pc, 40)
    ok = mt is not None and mt.group(1).startswith('refused') and (code is None or int(mt.group(2)) == code)
    result(ok, 'bad client "%s" is refused (%s)' % (case, mt.group(1) if mt else 'no answer'))
    time.sleep(0.5)
st1 = last_state()
time.sleep(1.5)
st2 = last_state()
result(st2 is not None and st1 is not None, 'vcomp still running after the bad clients')
txt = serial()
result(not re.search(r'Segmentation|Bus error|Aborted|stack smashing|buffer overflow detected|Killed|vcomp: bye', txt), 'vcomp did not crash (no crash message in the log)')
pd = mark()
guest('wltest win D 200 150 c0c030 --secs 6 > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "D"', pd, 30) is not None, 'a good client still works after all of that')
result(wait_re(r'CLIENT D: bye', pd, 30) is not None, 'client D left on its own')
time.sleep(1.5)
t_d = serial()[pd:]
result('CLIENT A: keyboard enter' in t_d, 'when D closed, the keyboard focus went to the window below (A)')

# ---- closing windows ----------------------------------------------------------------------------------------------------
pq = mark()
key('q', 1.5)
result('CLIENT A: bye' in serial()[pq:], 'A quits with the Q key; its window goes away')
time.sleep(1)
st = last_state()
img = shot('after-A')
posB, posC = window_pos('B'), window_pos('C')
bad = differs(img, compose(bg, [posC + (0x3030c0, None), posB + (0x30c030, None)]), st)
result(bad == 0, 'after A closed, C and B are drawn and the area of A is background (%d pixels off)' % bad)
for _ in range(2):
    key('q', 1.5)
time.sleep(1)
result('CLIENT B: bye' in serial() and 'CLIENT C: bye' in serial(), 'B and C quit too')
st = last_state()
img = shot('empty')
bad = differs(img, bg, st)
result(bad == 0, 'with no windows left the screen is the plain background (%d pixels off)' % bad)

# ---- ending -----------------------------------------------------------------------------------------------------------------
key('esc', 1)
result(wait_for('vcomp: bye', 30), 'Esc ends vcomp now that no app has the keyboard')
guest('quit')
result(wait_for('READY:done', 30), 'the guest finished')
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
