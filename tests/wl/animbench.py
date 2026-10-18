#!/usr/bin/env python3
"""Animation bench (milestone 7, step 6): windows fade and move when they open, close, minimise, come back, snap,
maximise and are restored. vcomp runs with long animations (ANIMMS=3000, see run.sh) so that a screenshot taken
a moment after the trigger shows a half-way picture. The half-way pictures are checked loosely (a pixel is
neither the background nor the final colour; the frame is shifted a little), the final pictures exactly (they
must be the plain picture, pixel by pixel). Usage: BENCH=animbench.py ANIMMS=3000 tests/wl/run.sh OUTDIR [WxH [SCALE]]"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # python3 -I does not add the script folder
from benchlib import *

ANIM = 3.0                 # seconds, the same as ANIMMS / 1000


def quick(name):
    """Take the screenshot at once; the file is read afterwards."""
    mc.cmd('screendump %s/%s.ppm' % (out, name))
    end = time.time() + 6
    path = '%s/%s.ppm' % (out, name)
    while time.time() < end:
        try:
            if os.path.getsize(path) >= W * H * 3:
                break
        except OSError:
            pass
        time.sleep(0.1)
    time.sleep(0.2)
    im = Image.open(path).convert('RGB')
    im.save('%s/%s.png' % (out, name))
    return np.asarray(im).astype(np.int32)


def differs_from(img, ref, lx, ly, tol=4):
    return int(np.abs(img[int(ly * S), int(lx * S)] - ref).max()) > tol


def at_bg(img, lx, ly):
    return not differs_from(img, bg[int(ly * S), int(lx * S)], lx, ly)


def at_colour(img, lx, ly, color):
    return not differs_from(img, rgb(color), lx, ly)


def mixed(img, lx, ly, color):
    """Neither the background nor the colour: something in between."""
    return not at_bg(img, lx, ly) and not at_colour(img, lx, ly, color)


def frame_top(img, fx, fy, fw, fh):
    """Top row (logical, rounded down) of the pixels that differ from the background inside the frame's column range."""
    x0, x1 = max(0, fx + 20) * S, min(LW, fx + fw - 20) * S
    y0, y1 = max(0, fy - 40) * S, min(LH, fy + fh + 40) * S
    diff = np.abs(img[y0:y1, x0:x1] - bg[y0:y1, x0:x1]).max(axis=2) > 6
    rows = np.where(diff.any(axis=1))[0]
    return (int(rows.min()) + y0) / S if len(rows) else None


# ---- start-up -------------------------------------------------------------------------------------
if not wait_for('READY:socket', 240):
    result(False, 'guest started vcomp and its socket (see serial log)')
    sys.exit(1)
result(wait_for('first picture shown', 30), 'first picture shown')
time.sleep(1)
bg = background()
st = last_state()
guest('echo "VPID=$VPID" > /dev/console')
time.sleep(0.5)


def frames_now():
    p = mark()
    guest('kill -USR1 $VPID')
    mt = wait_re(r'STATE signal [^\n]*frames=(\d+)', p, 10)
    return int(mt.group(1)) if mt else None


# ---- a window opens ------------------------------------------------------------------------------
AW, AH, ACOL = 600, 300, 0xc03030
p0 = mark()
guest('wltest win A %d %d c03030 --secs 2000 --title "Alpha window" > /dev/console 2>&1 &' % (AW, AH))
wait_re(r'vcomp: window mapped at', p0, 30)
time.sleep(0.5)
img = quick('open-mid')
pos = window_pos('Alpha window')
ax, ay = pos[0], pos[1]
frame = (ax - BORDER, ay - TITLE_H - BORDER, AW + 2 * BORDER, AH + TITLE_H + 2 * BORDER)
fx, fy, fw, fh = frame
sx, sy = ax + 100, ay + 100                            # a point inside the picture, away from the markers and the pointer
result(mixed(img, sx, sy, ACOL), 'opening: half-way the window is a mix of the background and itself (pixel %s)' % (img[int(sy * S), int(sx * S)],))
ft = frame_top(img, fx, fy, fw, fh)
result(ft is not None and fy + 1 <= ft <= fy + 12, 'opening: the window rises into place (its top is %s, will be %d)' % (ft, fy))
time.sleep(ANIM + 1)
st = last_state()
img = shot('open-end')
want = [Win(ax, ay, AW, AH, ACOL, None, 'f', True)]
bad = differs(img, compose(bg, want), st)
result(bad == 0, 'opening: after the animation the window is exactly the plain picture (%d pixels off)' % bad)

f0 = frames_now()
time.sleep(2.5)
f1 = frames_now()
result(f0 is not None and f1 is not None and f1 - f0 <= 1, 'nothing moves, nothing is drawn: %s frames in 2.5 s' % (None if f0 is None or f1 is None else f1 - f0))

# ---- snap to the right half ------------------------------------------------------------------------
p = mark()
mc.cmd('sendkey meta_l-right')
time.sleep(0.6)
img = quick('snap-mid')
oldx, oldy = fx + 30, fy + 150                         # inside the old window, left of the right half
newx, newy = 1000 * LW // 1440, 100 * LH // 900         # inside the right half, outside the old window
result(mixed(img, oldx, oldy, ACOL), 'snapping: the old look fades out where it was (pixel %s)' % (img[int(oldy * S), int(oldx * S)],))
result(differs_from(img, bg[int(newy * S), int(newx * S)], newx, newy) and not at_colour(img, newx, newy, ACOL), 'snapping: the new look is fading in (pixel %s)' % (img[int(newy * S), int(newx * S)],))
time.sleep(ANIM + 1)
d = wm('Alpha window', p)
st = last_state()
img = shot('snap-end')
bad = differs(img, compose(bg, [as_win(d, ACOL, True)]), st)
result(d is not None and d['state'] == 'right' and bad == 0, 'snapping: at the end only the snapped window is there, exactly (%d pixels off, %s)' % (bad, d['state'] if d else None))

# ---- maximise ----------------------------------------------------------------------------------------
p = mark()
mc.cmd('sendkey meta_l-up')
time.sleep(0.6)
img = quick('max-mid')
nx, ny = 100 * LW // 1440, 700 * LH // 900             # inside the maximised window, outside the right half
result(mixed(img, nx, ny, ACOL), 'maximising: the new window fades in (pixel %s)' % (img[int(ny * S), int(nx * S)],))
time.sleep(ANIM + 1)
d = wm('Alpha window', p)
st = last_state()
img = shot('max-end')
bad = differs(img, compose(bg, [as_win(d, ACOL, True)]), st)
result(d is not None and d['state'] == 'maximized' and bad == 0, 'maximising: at the end the maximised window is exactly the plain picture (%d pixels off)' % bad)

# ---- restore (from maximised) ----------------------------------------------------------------------------
p = mark()
mc.cmd('sendkey meta_l-down')
time.sleep(0.6)
img = quick('restore-mid')
result(mixed(img, nx, ny, ACOL), 'restoring: the maximised look fades out (pixel %s)' % (img[int(ny * S), int(nx * S)],))
time.sleep(ANIM + 1)
d = wm('Alpha window', p)
st = last_state()
img = shot('restore-end')
bad = differs(img, compose(bg, [as_win(d, ACOL, True)]), st)
result(d is not None and d['state'] == 'floating' and bad == 0, 'restoring: at the end only the floating window is there, exactly (%d pixels off)' % bad)
rx, ry = d['x'], d['y']
fx, fy, fw, fh = rx - BORDER, ry - TITLE_H - BORDER, AW + 2 * BORDER, AH + TITLE_H + 2 * BORDER
sx, sy = rx + 100, ry + 100

# ---- minimise -----------------------------------------------------------------------------------------------
p = mark()
mc.cmd('sendkey meta_l-down')
time.sleep(1.5)
img = quick('min-mid')
d = wm('Alpha window', p)
result(mixed(img, sx, sy, ACOL), 'minimising: half-way a fading picture of the window is still there (pixel %s)' % (img[int(sy * S), int(sx * S)],))
time.sleep(ANIM + 0.5)
st = last_state()
img = shot('min-end')
bad = differs(img, compose(bg, []), st)
result(d is not None and ',minimized' in d['state'] and bad == 0, 'minimising: at the end only the background is left, exactly (%d pixels off)' % bad)

# ---- come back with Alt+Tab ---------------------------------------------------------------------------------------
p = mark()
qmp.keys(True, 'alt'); time.sleep(0.3); qmp.keys(True, 'tab'); time.sleep(0.2); qmp.keys(False, 'tab'); time.sleep(0.5)
qmp.keys(False, 'alt')
time.sleep(0.8)
img = quick('back-mid')
result(mixed(img, sx, sy, ACOL), 'coming back: the window fades in (pixel %s)' % (img[int(sy * S), int(sx * S)],))
time.sleep(ANIM + 1)
d = wm('Alpha window', p)
st = last_state()
img = shot('back-end')
bad = differs(img, compose(bg, [as_win(d, ACOL, True)]), st)
result(d is not None and d['state'] == 'floating' and bad == 0, 'coming back: at the end the window is exactly the plain picture (%d pixels off)' % bad)

# ---- close (Alt+F4) ---------------------------------------------------------------------------------------------
p = mark()
key('alt-f4', 0.01)
time.sleep(1.5)
img = quick('close-mid')
result(mixed(img, sx, sy, ACOL), 'closing: half-way a fading picture of the window is still there (pixel %s)' % (img[int(sy * S), int(sx * S)],))
time.sleep(ANIM + 0.5)
st = last_state()
img = shot('close-end')
bad = differs(img, compose(bg, []), st)
result(bad == 0 and 'CLIENT A: bye' in serial()[p:], 'closing: the app ended and at the end only the background is left, exactly (%d pixels off)' % bad)

# ---- a window closed in the middle of opening, then another one still works ---------------------------------------
p = mark()
guest('wltest win B %d %d 30c030 --secs 2000 --title "Bravo window" > /dev/console 2>&1 &' % (AW, AH))
wait_re(r'vcomp: window mapped at', p, 30)
time.sleep(0.5)
key('alt-f4', 0.01)
time.sleep(ANIM + 2)
st = last_state()
img = shot('quick-close-end')
bad = differs(img, compose(bg, []), st)
result(bad == 0, 'closing in the middle of opening leaves only the background (%d pixels off)' % bad)

p = mark()
guest('wltest win C %d %d 3050ff --secs 2000 --title "Charlie window" > /dev/console 2>&1 &' % (AW, AH))
wait_re(r'vcomp: window mapped at', p, 30)
time.sleep(ANIM + 1.5)
pc = window_pos('Charlie window')
st = last_state()
img = shot('after-end')
bad = differs(img, compose(bg, [Win(pc[0], pc[1], AW, AH, 0x3050ff, None, 'f', True)]), st)
result(bad == 0, 'a window opened after all that is drawn exactly (%d pixels off)' % bad)

# ---- end ------------------------------------------------------------------------------------------------------------
key('alt-f4', 0.01)
time.sleep(ANIM + 1)
key('esc', 1)
result(wait_for('vcomp: bye', 30), 'Esc ends vcomp now that no app has the keyboard')
guest('quit')
result(wait_for('READY:done', 30), 'the guest finished')
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
