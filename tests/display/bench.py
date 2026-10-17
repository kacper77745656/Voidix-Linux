#!/usr/bin/env python3
"""Host side of the display bench (milestone 7, step 2). Talks to QEMU
through its monitor socket and follows the guest's serial log:
  READY:shot    -> take a screenshot, compare it with the known pattern
  READY:events  -> move the mouse, press its button, press keys
  READY:done    -> check what the guest counted
Usage: python3 -I tests/display/bench.py SERIAL_LOG MONITOR_SOCKET OUTDIR WIDTHxHEIGHT
Prints RESULT PASS|FAIL lines and a summary; exit status 0 when nothing failed."""
import re, socket, sys, time
import numpy as np
from PIL import Image

log, mon, out, size = sys.argv[1:5]
W, H = (int(v) for v in size.split('x'))
res = {'pass': 0, 'fail': 0}


def result(ok, name):
    res['pass' if ok else 'fail'] += 1
    print('RESULT %s %s' % ('PASS' if ok else 'FAIL', name), flush=True)


def pattern(w, h):
    """The same picture as pixel() in drm-test.c, as an h x w x 3 array."""
    bars = np.array([(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
                     (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)], dtype=np.uint8)
    im = np.zeros((h, w, 3), dtype=np.uint8)
    xs = np.arange(w)
    for y in range(h):
        band = y * 4 // h
        if band == 0:
            im[y] = bars[xs * 8 // w]
        elif band == 1:
            im[y] = (xs * 255 // (w - 1))[:, None]
        elif band == 2:
            im[y, :, 1] = xs * 255 // (w - 1)
        else:
            im[y, :, 2] = (y - h * 3 // 4) * 255 // (h - h * 3 // 4 - 1)
    for y in range(h):
        right, bottom = xs >= w - 2 - 64, y >= h - 2 - 64
        if y < 2 + 64:
            im[y, :2 + 64] = (255, 0, 0)
            im[y, w - 2 - 64:] = (0, 255, 0)
        if bottom:
            im[y, :2 + 64] = (0, 0, 255)
            im[y, w - 2 - 64:] = (255, 255, 255)
    im[:2] = 255
    im[h - 2:] = 255
    im[:, :2] = 255
    im[:, w - 2:] = 255
    return im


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


m = Monitor(mon)

# ---- screen ---------------------------------------------------------------
if not wait_for('READY:shot', 240):
    result(False, 'guest drew the pattern (no READY:shot; see serial log)')
    sys.exit(1)
txt = serial()
mm = re.search(r'PATTERN (\d+)x(\d+)', txt)
result(bool(mm) and (int(mm.group(1)), int(mm.group(2))) == (W, H), 'screen mode is %dx%d (guest says %s)' % (W, H, mm.group(0) if mm else 'nothing'))
time.sleep(1)
m.cmd('screendump %s/screen.ppm' % out)
time.sleep(1)
shot = Image.open('%s/screen.ppm' % out).convert('RGB')
shot.save('%s/screen.png' % out)
result(shot.size == (W, H), 'screenshot is %dx%d (got %dx%d)' % (W, H, *shot.size))
if shot.size == (W, H):
    got, want = np.asarray(shot), pattern(W, H)
    bad = np.any(got != want, axis=2)
    n = int(bad.sum())
    result(n == 0, 'screenshot matches the known pattern pixel for pixel (%d of %d pixels differ)' % (n, W * H))
    if n:
        ys, xs = np.nonzero(bad)
        print('first difference at x=%d y=%d: got %s want %s' % (xs[0], ys[0], got[ys[0], xs[0]], want[ys[0], xs[0]]))
        Image.fromarray((bad * 255).astype(np.uint8)).save('%s/diff.png' % out)

# ---- keyboard and mouse -----------------------------------------------------
if not wait_for('READY:events', 60):
    result(False, 'guest is listening for input events')
    sys.exit(1)
time.sleep(1.5)
m.cmd('mouse_move 30 20')
time.sleep(0.4)
m.cmd('mouse_move -10 5')
time.sleep(0.4)
m.cmd('mouse_button 1')
time.sleep(0.4)
m.cmd('mouse_button 0')
time.sleep(0.4)
for k in ('a', 'b', 'ret'):
    m.cmd('sendkey ' + k)
    time.sleep(0.4)
m.cmd('sendkey esc')
if not wait_for('READY:done', 60):
    result(False, 'guest finished counting events')
    sys.exit(1)
txt = serial()
devs = re.findall(r'^DEVICE (\S+) (.*)$', txt, re.M)
result(any('Mouse' in n for _, n in devs), 'the kernel has a mouse (devices: %s)' % '; '.join(n for _, n in devs))
result(any('Keyboard' in n for _, n in devs), 'the kernel has a keyboard')
s = re.search(r'^SUM relx=(-?\d+) rely=(-?\d+) left_press=(\d+) left_release=(\d+) wheel=(-?\d+) keys=(\S*)', txt, re.M)
result(bool(s), 'guest printed its event counts')
if s:
    relx, rely, pr, rl, wheel, keys = int(s.group(1)), int(s.group(2)), int(s.group(3)), int(s.group(4)), int(s.group(5)), s.group(6)
    result((relx, rely) == (20, 25), 'mouse moved by (20, 25) in total (guest counted %d, %d)' % (relx, rely))
    result((pr, rl) == (1, 1), 'left button: one press and one release (guest counted %d, %d)' % (pr, rl))
    result(keys == '30,48,28', 'keys a, b, Enter arrive as raw codes 30,48,28 (guest counted %s)' % keys)
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
