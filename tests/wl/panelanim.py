#!/usr/bin/env python3
"""Animation bench for the panels of the desktop shell (milestone 7, step 6), with the stand-in shell shelltest.
vcomp runs with long animations (ANIMMS=3000) so that a screenshot taken a moment after a trigger shows a half-way
picture. Half-way pictures are checked loosely (a pixel is neither the background nor the panel colour; the panel
is lower or further left than its final place), final pictures exactly (the plain picture, pixel by pixel).
Usage: BENCH=panelanim.py ANIMMS=3000 tests/wl/run.sh OUTDIR [WxH [SCALE]]"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # python3 -I does not add the script folder
from benchlib import *

ANIM = 3.0                 # seconds, the same as ANIMMS / 1000
FIFO = '/tmp/sh.cmd'
PX, PY, PW, PH, PCOL, PR = 500, 300, 360, 200, 0x3050ff, 16      # the panel under test (menu layer)


def say(line):
    guest('echo "%s" > %s' % (line, FIFO))


def said(pattern, pos, timeout=8):
    return wait_re(r'SHELL: ' + pattern, pos, timeout)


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


def add_panel(exp, care, x, y, w, h, color, r):
    """Paint a panel into an expected picture; its rounded corners are not compared."""
    x0, y0, x1, y1 = x * S, y * S, (x + w) * S, (y + h) * S
    exp[max(0, y0):min(H, y1), max(0, x0):min(W, x1)] = rgb(color)
    R = r * S
    for cx, cy in ((x0, y0), (x1 - R, y0), (x0, y1 - R), (x1 - R, y1 - R)):
        care[max(0, cy):max(0, cy + R), max(0, cx):max(0, cx + R)] = False


def screen(name, panels_on):
    st = last_state()
    img = shot(name)
    exp, care = compose(bg, [])
    for pn in panels_on:
        add_panel(exp, care, *pn)
    return img, differs(img, (exp, care), st)


def centre(img):
    return img[int((PY + PH // 2) * S), int((PX + PW // 2) * S)]


def mixed_centre(img):
    c = centre(img)
    b = bg[int((PY + PH // 2) * S), int((PX + PW // 2) * S)]
    return int(np.abs(c - b).max()) > 6 and int(np.abs(c - rgb(PCOL)).max()) > 6


def top_edge(img, x=PX, y=PY, w=PW, h=PH):
    """First row (logical) that differs from the background inside the panel's columns (not the corners)."""
    x0, x1 = (x + 24) * S, (x + w - 24) * S
    y0, y1 = max(0, y - 40) * S, min(LH, y + h + 40) * S
    diff = np.abs(img[y0:y1, x0:x1] - bg[y0:y1, x0:x1]).max(axis=2) > 6
    rows = np.where(diff.any(axis=1))[0]
    return (int(rows.min()) + y0) / S if len(rows) else None


def left_edge(img, y=PY, h=PH):
    """First column (logical) that differs from the background in the middle rows of the panel."""
    y0, y1 = (y + 40) * S, (y + h - 40) * S
    diff = np.abs(img[y0:y1, :] - bg[y0:y1, :]).max(axis=2) > 6
    cols = np.where(diff.any(axis=0))[0]
    return int(cols.min()) / S if len(cols) else None


# ---- start-up -------------------------------------------------------------------------------------
if not wait_for('READY:socket', 240):
    result(False, 'guest started vcomp and its socket (see serial log)')
    sys.exit(1)
result(wait_for('first picture shown', 30), 'first picture shown')
time.sleep(1)
bg = background()


def frames_now():
    p = mark()
    guest('kill -USR1 $VPID')
    mt = wait_re(r'STATE signal [^\n]*frames=(\d+)', p, 10)
    return int(mt.group(1)) if mt else None


guest('echo "VPID=$VPID" > /dev/console')
p0 = mark()
guest('mkfifo %s; shelltest %s > /dev/console 2>&1 &' % (FIFO, FIFO))
result(said('ready', p0, 30) is not None, 'the stand-in shell is running')
say('panel p 1 %d %d %06x %d %d %d' % (PW, PH, PCOL, PX, PY, PR))
result(said('made p', p0, 10) is not None, 'a panel was made')
time.sleep(1)
img, bad = screen('not-shown', [])
result(bad == 0, 'a panel that is not shown is not drawn (%d pixels off)' % bad)

# ---- show with fade --------------------------------------------------------------------------------------------
say('show p fade')
time.sleep(1.2)
img = quick('show-mid')
result(mixed_centre(img), 'showing: half-way the panel is a fading mix of the background and its colour (pixel %s)' % (centre(img),))
time.sleep(ANIM + 0.5)
img, bad = screen('show-end', [(PX, PY, PW, PH, PCOL, PR)])
result(bad == 0, 'showing: at the end the panel is exactly the plain picture (%d pixels off)' % bad)

# ---- hide with fade --------------------------------------------------------------------------------------------
say('hide p fade')
time.sleep(1.2)
img = quick('hide-mid')
result(mixed_centre(img), 'hiding: half-way the panel is still there, fading (pixel %s)' % (centre(img),))
time.sleep(ANIM + 0.5)
img, bad = screen('hide-end', [])
result(bad == 0, 'hiding: at the end nothing of the panel is left, the area is repainted (%d pixels off)' % bad)

# ---- show with rise: comes up from below ---------------------------------------------------------------------------
say('show p rise')
time.sleep(0.2)
img = quick('rise-mid')
top = top_edge(img)
result(top is not None and PY + 3 <= top <= PY + 13 and mixed_centre(img), 'rising: just after the start the panel is lower than its place (top edge %s, final %d)' % (top, PY))
time.sleep(ANIM + 0.5)
img, bad = screen('rise-end', [(PX, PY, PW, PH, PCOL, PR)])
result(bad == 0 and top_edge(img) == PY, 'rising: at the end the panel is in its place, exactly (%d pixels off)' % bad)

# ---- hide with rise: goes down again -------------------------------------------------------------------------------
say('hide p rise')
time.sleep(2.2)
img = quick('fall-mid')
top = top_edge(img)
result(top is not None and top >= PY + 4 and mixed_centre(img), 'going down: near the end of hiding the panel is lower than its place and faint (top edge %s)' % (top,))
time.sleep(ANIM)
img, bad = screen('fall-end', [])
result(bad == 0, 'going down: at the end nothing of the panel is left (%d pixels off)' % bad)

# ---- show with drop: comes from above ---------------------------------------------------------------------------------
say('show p drop')
time.sleep(0.2)
img = quick('drop-mid')
top = top_edge(img)
result(top is not None and PY - 13 <= top <= PY - 3 and mixed_centre(img), 'dropping: just after the start the panel is higher than its place (top edge %s, final %d)' % (top, PY))
time.sleep(ANIM + 0.5)
img, bad = screen('drop-end', [(PX, PY, PW, PH, PCOL, PR)])
result(bad == 0, 'dropping: at the end the panel is in its place, exactly (%d pixels off)' % bad)

# ---- move with animation ------------------------------------------------------------------------------------------------
say('move p 800 %d 1' % PY)
time.sleep(1.0)
img = quick('move-mid')
le = left_edge(img)
result(le is not None and PX + 40 < le < 800 - 15, 'moving: a second after the start the panel is on its way, at full colour (left edge %s, from %d to 800)' % (le, PX))
time.sleep(ANIM)
img, bad = screen('move-end', [(800, PY, PW, PH, PCOL, PR)])
result(bad == 0, 'moving: at the end the panel is at the new place, exactly (%d pixels off)' % bad)
say('move p %d %d 0' % (PX, PY))
time.sleep(0.8)
img, bad = screen('move-back', [(PX, PY, PW, PH, PCOL, PR)])
result(bad == 0, 'moving without animation: the panel is at the old place at once (%d pixels off)' % bad)

# ---- hide, then show again in the middle -----------------------------------------------------------------------------
say('hide p fade')
time.sleep(1.2)
say('show p fade')
time.sleep(ANIM + 0.8)
img, bad = screen('hide-show', [(PX, PY, PW, PH, PCOL, PR)])
result(bad == 0, 'hiding and then showing in the middle ends with the panel fully there (%d pixels off)' % bad)

# ---- show, then hide in the middle -----------------------------------------------------------------------------------
say('hide p fade')
time.sleep(ANIM + 0.8)
say('show p fade')
time.sleep(1.2)
say('hide p fade')
time.sleep(ANIM + 0.8)
img, bad = screen('show-hide', [])
result(bad == 0, 'showing and then hiding in the middle ends with nothing left (%d pixels off)' % bad)

# ---- destroyed in the middle of showing ---------------------------------------------------------------------------------
say('show p fade')
time.sleep(1.0)
say('destroy p')
time.sleep(ANIM + 0.8)
img, bad = screen('destroy-mid-show', [])
result(bad == 0, 'a panel destroyed while it is appearing leaves nothing behind (%d pixels off)' % bad)

# ---- quiet when nothing moves ----------------------------------------------------------------------------------------
f1 = frames_now()
time.sleep(2.5)
f2 = frames_now()
result(f1 is not None and f2 is not None and f2 - f1 <= 1, 'vcomp draws no frames while nothing moves (%s -> %s)' % (f1, f2))

# ---- end ------------------------------------------------------------------------------------------------------------------
say('quit')
time.sleep(1)
key('esc', 1)
result(wait_for('vcomp: bye', 30), 'Esc ends vcomp')
guest('quit')
result(wait_for('READY:done', 30), 'the guest finished')
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
