#!/usr/bin/env python3
"""Host side of the Wayland bench (milestone 7, steps 4 and 5). Starts the test client
wltest inside the guest (commands go over the second serial line), moves the
QEMU mouse and presses keys through the monitor, reads what vcomp and the
clients print on the first serial line, and compares screenshots with the
pictures the test windows must show, frames included. The helpers are in benchlib.py.
Usage: python3 -I tests/wl/bench.py SERIAL_LOG MONITOR_SOCKET CONTROL_SOCKET OUTDIR WIDTHxHEIGHT SCALE QMP_SOCKET
Prints RESULT PASS|FAIL lines and a summary; exit status 0 when nothing failed."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # python3 -I does not add the script folder
from benchlib import *

# ---- start-up ----------------------------------------------------------------------------
if not wait_for('READY:socket', 240):
    result(False, 'guest started vcomp and its socket (see serial log)')
    sys.exit(1)
result(wait_for('vcomp: Wayland socket wayland-0', 30), 'vcomp opened the Wayland socket wayland-0')
result(wait_for('first picture shown', 30), 'first picture shown')
time.sleep(1)
bg = background()
st = last_state()

# pointer acceleration is off (maintainer, 2026-10-18): the flat profile is set on the mouse
result('pointer acceleration off (flat profile)' in serial(), 'vcomp sets the flat acceleration profile on the pointer device')

# ---- window A: protocol start-up, picture, animation with frame callbacks, the frame ------------------
AW, AH = 600, 300
p0 = mark()
guest('wltest win A %d %d c03030 --secs 2000 --anim --title "Alpha window" > /dev/console 2>&1 &' % (AW, AH))
result(wait_re(r'CLIENT A: mapped-request', p0, 30) is not None, 'client A connected and sent its first picture')
result(wait_re(r'vcomp: window mapped at', p0, 20) is not None, 'vcomp mapped window A')
txt = serial()[p0:]
for what, pat in [('all the globals are offered', r'CLIENT A: globals ok'),
                  ('wl_output tells scale %d' % S, r'CLIENT A: output scale %d' % S),
                  ('wl_output tells the mode %dx%d' % (W, H), r'CLIENT A: output mode %dx%d' % (W, H)),
                  ('first configure has no size (the app chooses)', r'CLIENT A: configure 0x0 states=\n'),
                  ('configure bounds leave room for the frame (%dx%d)' % (LW - 2, LH - TITLE_H - 2), r'CLIENT A: bounds %dx%d' % (LW - 2, LH - TITLE_H - 2)),
                  ('window capabilities are announced (maximize, fullscreen, minimize)', r'CLIENT A: wm_capabilities count=3'),
                  ('the server draws the title bar (decoration protocol says server_side)', r'CLIENT A: decoration mode server_side'),
                  ('A gets the keyboard (no keymap, raw codes)', r'CLIENT A: keymap format=0'),
                  ('key repeat info is sent', r'CLIENT A: repeat rate=25 delay=600'),
                  ('keyboard enter', r'CLIENT A: keyboard enter'),
                  ('activated state follows the focus', r'CLIENT A: configure 0x0 states=activated')]:
    result(re.search(pat, txt) is not None, what)
posA = window_pos('Alpha window')
ex = placed(0, AW, AH)
result(posA is not None and posA[:2] == ex and posA[2:] == (AW, AH), 'window A is in the middle: %s (expected %s)' % (posA[:2] if posA else None, ex))
m = wait_re(r'CLIENT A: ANIM frames=(\d+) ms=(\d+) last_x=(\d+)', p0, 40)
result(m is not None and int(m.group(1)) == 60, 'frame callbacks: 60 frames came')
fr_ms = int(m.group(2)) if m else 0
result(m is not None and 300 <= fr_ms <= 8000, 'frames are paced by the display (%d ms for 60 frames)' % fr_ms)
box_x = int(m.group(3)) if m else None
time.sleep(1)
st = last_state()
img = shot('A')
winA = Win(posA[0], posA[1], AW, AH, 0xc03030, box_x, 'f', True)
bad = differs(img, compose(bg, [winA]), st)
result(bad == 0, 'window A on screen matches its picture inside its frame, the box moved cleanly by damage only (%d pixels off)' % bad)
b_, t_, r_, fx, fy, fw, fh = frame_of(winA)
result(has(img, fx + fw // 2, fy, COL_BORDER) and has(img, fx, fy + fh // 2, COL_BORDER) and has(img, fx + fw - 1, fy + fh // 2, COL_BORDER) and has(img, fx + fw // 2, fy + fh - 1, COL_BORDER),
       'the 1 pixel border of the frame is on all four sides (#323642)')
result(bool(np.abs(px(img, fx, fy) - bg[fy * S, fx * S]).max() <= 1), 'the corner of the frame is rounded: its outermost pixel is still desktop background')
result(has(img, fx + 14, fy + 3, COL_TITLE_FOCUS), 'the focused title bar is #151e30')
txt_px = bright_count(img, fx + 12, fy + 8, fx + 140, fy + 26)
result(txt_px >= 20, 'the title "Alpha window" is drawn in Inter (%d light pixels)' % txt_px)
right = fx + fw - 1
syms = [bright_count(img, right - k * BTN_W, fy + 1, right - (k - 1) * BTN_W, fy + 1 + TITLE_H) for k in (3, 2, 1)]
result(all(n >= 8 * S for n in syms), 'the three buttons show their symbols: minimise line, maximise square, close cross (light pixels %s)' % (syms,))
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
BW, BH = 300, 250
p2 = mark()
guest('wltest win B %d %d 30c030 --secs 2000 --scale1 --title "Bravo window" > /dev/console 2>&1 &' % (BW, BH))
result(wait_re(r'vcomp: window mapped at .* title "Bravo window"', p2, 30) is not None, 'window B appeared')
time.sleep(1.5)
posB = window_pos('Bravo window')
exB = placed(1, BW, BH)
result(posB is not None and posB[:2] == exB, 'window B is placed one step down and right: %s (expected %s)' % (posB[:2] if posB else None, exB))
t2 = serial()[p2:]
result('CLIENT B: keyboard enter' in t2 and 'CLIENT A: keyboard leave' in t2, 'the keyboard focus moved to the new window')
st = last_state()
img = shot('AB')
winB = Win(posB[0], posB[1], BW, BH, 0x30c030, None, 'f', True)
winA.update(focus=False)
bad = differs(img, compose(bg, [winA, winB]), st)
result(bad == 0, 'B is on top of A; B (scale 1) is enlarged correctly; A\'s title bar is the unfocused colour (%d pixels off)' % bad)
fxA, fyA = frame_of(winA)[3], frame_of(winA)[4]
fxB, fyB = frame_of(winB)[3], frame_of(winB)[4]
result(has(img, fxA + 14, fyA + 3, COL_TITLE_IDLE) and has(img, fxB + 14, fyB + 3, COL_TITLE_FOCUS), 'only the window with the focus has the lighter title bar')

p3 = mark()
click(posA[0] + 80, posA[1] + 150)         # a spot of A's picture that B does not cover
t3 = serial()[p3:]
result('CLIENT A: keyboard enter' in t3 and 'CLIENT B: keyboard leave' in t3, 'clicking in A gives it the keyboard focus')
st = last_state()
img = shot('BA')
winA.update(focus=True)
winB.update(focus=False)
bad = differs(img, compose(bg, [winB, winA]), st)
result(bad == 0, 'clicking A brought it to the top (%d pixels off)' % bad)

# ---- clipboard: only the focused app may set and read it -----------------------------------------
p4 = mark()
key('c')
result('CLIENT A: clipboard set' in serial()[p4:], 'A copies')
p5 = mark()
spotB = (posB[0] + 30, posB[1] + BH - 5)       # a spot of B's picture that neither A nor C (nor their grab margins) cover: B sticks out below A, C sits to the right
click(*spotB)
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
guest('wltest win C 200 150 3030c0 --secs 2000 --snoop 12 --title "Charlie window" > /dev/console 2>&1 &')
result(wait_re(r'CLIENT C: clipboard offered \(text\)', p7, 30) is not None, 'C gets the clipboard offer when its window opens (it has the focus)')
click(*spotB)                               # back to B: C loses the focus
result(wait_re(r'CLIENT C: clipboard empty', p7, 10) is not None, 'C, no longer focused, is told the clipboard is empty')
result(wait_re(r'CLIENT C: SNOOP', p7, 40) is not None, 'C tried to read its old clipboard offer from the background')
result('CLIENT C: SNOOP got nothing' in serial()[p7:] and count(r'CLIENT A: clipboard send requested') == sends_before,
       'the background app got nothing and the owner was never asked')

# ---- popup with a grab -----------------------------------------------------------------------------------
click(posA[0] + 80, posA[1] + 150)         # A on top again, with the focus
p8 = mark()
key('p', 1.5)
t8 = serial()[p8:]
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
posC = window_pos('Charlie window')
winC = Win(posC[0], posC[1], 200, 150, 0x3030c0, None, 'f', False)
winA.update(focus=True)
bad = differs(img, compose(bg, [winC, winB, winA]), st)
result(bad == 0, 'the screen is exactly the three windows again (%d pixels off)' % bad)

# ---- maximise (the app asks) and restore ----------------------------------------------------------------------
p10 = mark()
click(posA[0] + 80, posA[1] + 150)
key('m', 1.5)
t10 = serial()[p10:]
result(re.search(r'CLIENT A: configure %dx%d states=maximized,activated' % (LW, LH - TITLE_H), t10) is not None,
       'maximise: configure with the screen minus the title bar (%dx%d) and the maximized state' % (LW, LH - TITLE_H))
time.sleep(1)
st = last_state()
img = shot('maximized')
bad = differs(img, compose(bg, [Win(0, TITLE_H, LW, LH - TITLE_H, 0xc03030, None, 'm', True)]), st)
result(bad == 0, 'A now fills the screen below a full-width title bar, with no border (%d pixels off)' % bad)
p11 = mark()
key('m', 1.5)
result(re.search(r'CLIENT A: configure %dx%d states=activated' % (AW, AH), serial()[p11:]) is not None, 'restore: configure with the old size')
mA = wm('Alpha window')
result(mA is not None and (mA['x'], mA['y']) == tuple(posA[:2]) and mA['state'] == 'floating', 'restore: A is back in its old place %s (%s)' % (posA[:2], mA))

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
guest('wltest win D 200 150 c0c030 --secs 6 --title "Delta window" > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "Delta window"', pd, 30) is not None, 'a good client still works after all of that')
result(wait_re(r'CLIENT D: bye', pd, 30) is not None, 'client D left on its own')
time.sleep(1.5)
t_d = serial()[pd:]
result('CLIENT A: keyboard enter' in t_d, 'when D closed, the keyboard focus went to the window below (A)')

# ---- closing: the Q key of the app, the client's own quit -----------------------------------------------------------------
pq = mark()
key('q', 1.5)
result('CLIENT A: bye' in serial()[pq:], 'A quits with the Q key; its window goes away')
time.sleep(1)
st = last_state()
img = shot('after-A')
winB.update(focus=True)
bad = differs(img, compose(bg, [winC, winB]), st)
result(bad == 0, 'after A closed, C and B are drawn and the area of A (frame and all) is background (%d pixels off)' % bad)
result('CLIENT B: keyboard enter' in serial()[pq:], 'B, the window below A, got the keyboard')

# ======================== window management (step 5) ====================================================================
# B (top, focus) hides C. B's frame: see wm('Bravo window').
mB = wm('Bravo window')
fxB, fyB, fwB, fhB = frame_xywh(mB)
title_y = fyB + 1 + TITLE_H // 2
right_ = fxB + fwB - 1
btn_min, btn_max, btn_cls = (right_ - (k * BTN_W - BTN_W // 2) for k in (3, 2, 1))

# -- buttons: hover, press, press-and-slide-away ------------------------------------------------------------------------
goto(btn_max, title_y)
time.sleep(0.8)
img = shot('hover-max')
result(has(img, btn_max - 17, fyB + 4, COL_SELECT) and not has(img, btn_min - 17, fyB + 4, COL_SELECT), 'hovering the maximise button lights only that button (#1f3a5f)')
result(not has(img, btn_cls - 17, fyB + 4, 0xc03030, 20), 'the close button gets no red')
# The title-bar buttons act the moment they are pressed (maintainer, 2026-10-18); letting go does nothing more.
goto(btn_max, title_y)
hold(True)
time.sleep(0.6)
mB2 = wm('Bravo window')
result(mB2 is not None and mB2['state'] == 'maximized', 'pressing the maximise button maximises at once, before it is let go: %s' % (mB2['state'] if mB2 else None))
hold(False)
time.sleep(0.8)
mB2 = wm('Bravo window')
result(mB2 is not None and mB2['state'] == 'maximized', 'letting go does nothing more (it is still maximised)')
goto(400, TITLE_H // 2)
for b_ in ('1', '0', '1', '0'):             # back with a double click on the title bar (pauses between the steps, or QEMU merges them)
    mc.cmd('mouse_button ' + b_)
    time.sleep(0.12)
time.sleep(1.5)
mB2 = wm('Bravo window')
result(mB2 is not None and mB2['state'] == 'floating' and (mB2['x'], mB2['y']) == (mB['x'], mB['y']), 'and the window is back where it was: %s' % (mB2,))

# -- maximise / restore with the button and with a double click ---------------------------------------------------------
pmx = mark()
click(btn_max, title_y)
mB2 = wm('Bravo window')
result(mB2 is not None and mB2['state'] == 'maximized' and (mB2['x'], mB2['y'], mB2['w'], mB2['h']) == (0, TITLE_H, LW, LH - TITLE_H),
       'the maximise button fills the screen below the title bar: %s' % (mB2,))
result(re.search(r'CLIENT B: configure %dx%d states=maximized,activated' % (LW, LH - TITLE_H), serial()[pmx:]) is not None, 'B was told its new size and the maximized state')
time.sleep(0.5)
st = last_state()
img = shot('B-max')
bad = differs(img, compose(bg, [Win(0, TITLE_H, LW, LH - TITLE_H, 0x30c030, None, 'm', True)]), st)
result(bad == 0, 'B maximised looks right (%d pixels off)' % bad)
px_ = 400
goto(px_, TITLE_H // 2)
for b_ in ('1', '0', '1', '0'):             # a double click on the title bar (a pause between the steps, or QEMU merges them into one click)
    mc.cmd('mouse_button ' + b_)
    time.sleep(0.12)
time.sleep(1.5)
mB2 = wm('Bravo window')
result(mB2 is not None and mB2['state'] == 'floating' and (mB2['x'], mB2['y'], mB2['w'], mB2['h']) == (mB['x'], mB['y'], BW, BH),
       'a double click on the title bar restores the window to its old place and size: %s' % (mB2,))

# -- moving by the title bar -----------------------------------------------------------------------------------------------
pmv = mark()
a, b = drag(fxB + 60, title_y, fxB + 60 - 150, title_y - 120)
mB2 = wm('Bravo window', pmv)
ddx, ddy = round(b['px'] - a['px']), round(b['py'] - a['py'])
result(mB2 is not None and abs(mB2['x'] - (mB['x'] + ddx)) <= 1 and abs(mB2['y'] - (mB['y'] + ddy)) <= 1 and mB2['state'] == 'floating',
       'dragging the title bar moves the window by the pointer\'s movement (%d,%d): now %s' % (ddx, ddy, (mB2['x'], mB2['y']) if mB2 else None))
time.sleep(1)
st = last_state()
img = shot('B-moved')
mB2 = wm('Bravo window')
winB = as_win(mB2, 0x30c030, True)
bad = differs(img, compose(bg, [winC, winB]), st)
result(bad == 0, 'the moved window and the uncovered area are drawn right (%d pixels off)' % bad)
mB = mB2
fxB, fyB, fwB, fhB = frame_xywh(mB)

# -- click on another window: focus, raise, colours -----------------------------------------------------------------------
mC = wm('Charlie window') or dict(x=posC[0], y=posC[1], w=200, h=150, state='floating')
pcl = mark()
click(mC['x'] + 150, mC['y'] + 120)
result('CLIENT C: keyboard enter' in serial()[pcl:] and 'CLIENT B: keyboard leave' in serial()[pcl:], 'clicking C gives it the focus')
time.sleep(0.5)
st = last_state()
img = shot('C-front')
winB.update(focus=False)
winC = Win(mC['x'], mC['y'], 200, 150, 0x3030c0, None, 'f', True)
bad = differs(img, compose(bg, [winB, winC]), st)
result(bad == 0, 'C is on top now and has the lighter title bar, B the darker (%d pixels off)' % bad)

# -- resizing from the bottom right corner -------------------------------------------------------------------------------
fxC, fyC, fwC, fhC = frame_xywh(dict(mC, state='floating'))
pr = mark()
a, b = drag(fxC + fwC + 3, fyC + fhC + 3, fxC + fwC + 3 + 120, fyC + fhC + 3 + 80)
mC2 = wm('Charlie window', pr)
ddx, ddy = round(b['px'] - a['px']), round(b['py'] - a['py'])
result(mC2 is not None and abs(mC2['w'] - (200 + ddx)) <= 1 and abs(mC2['h'] - (150 + ddy)) <= 1 and (mC2['x'], mC2['y']) == (mC['x'], mC['y']),
       'dragging the bottom right corner resizes the window by the pointer\'s movement (%d,%d): now %s' % (ddx, ddy, (mC2['w'], mC2['h']) if mC2 else None))
tr = serial()[pr:]
result(re.search(r'CLIENT C: configure \d+x\d+ states=activated,resizing', tr) is not None, 'C was told it is being resized while the pointer was down')
cf = re.findall(r'CLIENT C: configure (\d+)x(\d+) states=([\w,]*)', tr)
result(bool(cf) and 'resizing' not in cf[-1][2] and mC2 is not None and (int(cf[-1][0]), int(cf[-1][1])) == (mC2['w'], mC2['h']),
       'the last configure has the final size and no "resizing" state (%s)' % (cf[-1] if cf else None,))
time.sleep(0.8)
st = last_state()
img = shot('C-resized')
mC2 = wm('Charlie window')
winC = as_win(mC2, 0x3030c0, True)
bad = differs(img, compose(bg, [winB, winC]), st)
result(bad == 0, 'the resized window\'s picture and frame are drawn at the new size (%d pixels off)' % bad)

# -- resizing from the left edge: the right edge stays ------------------------------------------------------------------
mC = mC2
fxC, fyC, fwC, fhC = frame_xywh(mC)
pr = mark()
a, b = drag(fxC - 3, fyC + fhC // 2, fxC - 3 - 60, fyC + fhC // 2)
mC2 = wm('Charlie window', pr)
ddx = round(b['px'] - a['px'])
result(mC2 is not None and abs(mC2['w'] - (mC['w'] - ddx)) <= 1 and mC2['x'] + mC2['w'] == mC['x'] + mC['w'],
       'dragging the left edge widens the window and the right edge stays where it was (now %s)' % (((mC2['x'], mC2['w']) if mC2 else None),))

# -- sizes the app limits: --min and --max ---------------------------------------------------------------------------
pe = mark()
guest('wltest win E 500 300 c08030 --secs 2000 --min 300 200 --max 700 500 --title "Echo window" > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "Echo window"', pe, 30) is not None, 'window E (with a smallest and a largest size) appeared')
time.sleep(1.5)
mE = wm('Echo window') or dict(zip(('x', 'y', 'w', 'h'), window_pos('Echo window')), state='floating')
fxE, fyE, fwE, fhE = frame_xywh(dict(mE, state='floating'))
pr = mark()
a, b = drag(fxE + fwE + 3, fyE + fhE + 3, fxE + fwE + 3 - 400, fyE + fhE + 3 - 260)
mE2 = wm('Echo window', pr)
result(mE2 is not None and (mE2['w'], mE2['h']) == (300, 200), 'shrinking E far stops at its smallest size 300x200 (%s)' % (((mE2['w'], mE2['h']) if mE2 else None),))
fxE, fyE, fwE, fhE = frame_xywh(mE2)
pr = mark()
a, b = drag(fxE + fwE + 3, fyE + fhE + 3, fxE + fwE + 3 + 500, fyE + fhE + 3 + 400)
mE2 = wm('Echo window', pr)
result(mE2 is not None and (mE2['w'], mE2['h']) == (700, 500), 'enlarging E far stops at its largest size 700x500 (%s)' % (((mE2['w'], mE2['h']) if mE2 else None),))

# -- the title bar cannot be dragged off the screen -------------------------------------------------------------------------
fxE, fyE, fwE, fhE = frame_xywh(mE2)
a, b = drag(fxE + 100, fyE + 6, 1439, 899)
mE3 = wm('Echo window')
result(mE3 is not None and mE3['y'] <= LH - TITLE_H - 8 + TITLE_H + BORDER, 'dragging a window to the bottom of the screen keeps its title bar visible (content y %s)' % (mE3['y'] if mE3 else None))
# bring E back up and make it small again for the later steps
fxE, fyE, fwE, fhE = frame_xywh(mE3)
a, b = drag(fxE + 100, fyE + 10, 700, 120)
mE = wm('Echo window')
fxE, fyE, fwE, fhE = frame_xywh(mE)
a, b = drag(fxE + fwE + 3, fyE + fhE + 3, fxE + fwE + 3 - 400, fyE + fhE + 3 - 300)
mE = wm('Echo window')

# -- pointer shapes over the edges --------------------------------------------------------------------------------------------
fxE, fyE, fwE, fhE = frame_xywh(mE)
shapes = {}
for name, (tx, ty) in {'arrow': (1000, 800), 'ew': (fxE + fwE + 3, fyE + fhE // 2), 'ns': (fxE + fwE // 2, fyE + fhE + 3),
                       'nwse': (fxE + fwE + 3, fyE + fhE + 3), 'nesw': (fxE - 3, fyE + fhE + 3)}.items():
    goto(tx, ty)
    time.sleep(0.8)
    st = last_state()
    im = shot('cursor-' + name)
    shapes[name] = (sprite_box(im, st), im[int(st['py'] * S) - 20 * S:int(st['py'] * S) + 20 * S, int(st['px'] * S) - 20 * S:int(st['px'] * S) + 20 * S].copy())
bx = {k: v[0] for k, v in shapes.items()}
result(all(bx.values()), 'the pointer picture is found for every shape: %s' % bx)
if all(bx.values()):
    w_ = {k: v[2] - v[0] for k, v in bx.items()}
    h_ = {k: v[3] - v[1] for k, v in bx.items()}
    c_ = {k: ((v[0] + v[2]) / 2, (v[1] + v[3]) / 2) for k, v in bx.items()}
    result(bx['arrow'][0] >= -2 * S and bx['arrow'][1] >= -2 * S, 'over the desktop the pointer is the arrow, its tip at the pointer')
    result(w_['ew'] > h_['ew'] and abs(c_['ew'][0]) <= 3 * S and abs(c_['ew'][1]) <= 3 * S, 'over a side edge: a left-right double arrow centred on the pointer')
    result(h_['ns'] > w_['ns'] and abs(c_['ns'][0]) <= 3 * S and abs(c_['ns'][1]) <= 3 * S, 'over the top or bottom edge: an up-down double arrow centred on the pointer')
    result(abs(w_['nwse'] - h_['nwse']) <= 4 * S and abs(c_['nwse'][0]) <= 3 * S and abs(c_['nwse'][1]) <= 3 * S, 'over the bottom right corner: a diagonal double arrow')
    names = list(shapes)
    same = [(a_, b_) for i, a_ in enumerate(names) for b_ in names[i + 1:] if np.array_equal(shapes[a_][1], shapes[b_][1])]
    result(not same, 'all five pointer pictures are different from each other (equal pairs: %s)' % (same,))
    m1 = (shapes['nwse'][1].min(axis=2) >= 240)[:, ::-1]           # the light pixels of the pointer, one mirrored left to right
    m2 = (shapes['nesw'][1].min(axis=2) >= 240)
    off_ = int((m1 != m2).sum())
    result(off_ <= max(20, int(m2.sum()) // 10), 'the two diagonal arrows are mirror images of each other (%d of %d light pixels differ)' % (off_, int(m2.sum())))
goto(1000, 800)

# -- snapping: the preview outline, then left, right, top ---------------------------------------------------------------------
mC = wm('Charlie window')
pre_snap = (mC['w'], mC['h'])
fxC, fyC, fwC, fhC = frame_xywh(mC)
psn = mark()
goto(fxC + 60, fyC + 1 + TITLE_H // 2)
hold(True)
time.sleep(0.3)
goto(fxC + 60 - 30, fyC + 200)
push(-60, 0)
st = last_state()
img = shot('snap-preview-left')
result(has(img, 4, 450, COL_ACCENT) and has(img, LW // 2 - 5, 450, COL_ACCENT) and has(img, 300, 4, COL_ACCENT) and not has(img, 3, 450, COL_ACCENT) and not has(img, 20, 450, COL_ACCENT),
       'dragging a title bar against the left edge shows a thin accent-blue outline of the left half')
hold(False)
time.sleep(1.5)
mC = wm('Charlie window', psn)
result(mC is not None and mC['state'] == 'left' and (mC['x'], mC['y'], mC['w'], mC['h']) == (1, TITLE_H + 1, LW // 2 - 2, LH - TITLE_H - 2),
       'letting go there snaps the window to the left half: %s' % (mC,))
result(re.search(r'CLIENT C: configure %dx%d states=activated,tiled_left' % (LW // 2 - 2, LH - TITLE_H - 2), serial()[psn:]) is not None, 'C was told its half size and the tiled_left state')
st = last_state()
img = shot('snap-left')
mE = wm('Echo window')
bad = differs(img, compose(bg, [winB, as_win(mE, 0xc08030, False), as_win(mC, 0x3030c0, True)]), st)
result(bad == 0, 'the left half looks right: square corners, picture and frame (%d pixels off)' % bad)
result(not has(img, 4, 450, COL_ACCENT), 'the outline is gone after the drop')

mB = wm('Bravo window')
click(mB['x'] + mB['w'] - 10, mB['y'] + mB['h'] - 30)      # B is under C (the left half now): click the part that sticks out, B comes to the top
fxB, fyB, fwB, fhB = frame_xywh(mB)
psn = mark()
goto(fxB + 60, fyB + 1 + TITLE_H // 2)
hold(True)
time.sleep(0.3)
goto(fxB + 300, fyB + 200)
push(100, 0)
img = shot('snap-preview-right')
result(has(img, LW // 2 + 4, 450, COL_ACCENT) and has(img, LW - 5, 450, COL_ACCENT), 'against the right edge the outline shows the right half')
hold(False)
time.sleep(1.5)
mB = wm('Bravo window', psn)
result(mB is not None and mB['state'] == 'right' and (mB['x'], mB['y'], mB['w'], mB['h']) == (LW // 2 + 1, TITLE_H + 1, LW // 2 - 2, LH - TITLE_H - 2), 'dropping there snaps to the right half: %s' % (mB,))
st = last_state()
img = shot('snap-both')
bad = differs(img, compose(bg, [as_win(wm('Charlie window'), 0x3030c0, False), as_win(mB, 0x30c030, True)]), st)
result(bad == 0, 'two windows side by side fill the screen (%d pixels off)' % bad)

# a snapped window dragged away gets its old size back, under the pointer
mC = wm('Charlie window')
fxC, fyC, fwC, fhC = frame_xywh(mC)
psn = mark()
a, b = drag(fxC + fwC // 2, fyC + 1 + TITLE_H // 2, 600, 400)
mC2 = wm('Charlie window', psn)
result(mC2 is not None and mC2['state'] == 'floating' and (mC2['w'], mC2['h']) == pre_snap,
       'dragging a snapped window away gets its old size back %s: %s' % (pre_snap, mC2,))
result(mC2 is not None and mC2['x'] <= b['px'] <= mC2['x'] + mC2['w'] and mC2['y'] - TITLE_H <= b['py'] <= mC2['y'], 'and the window is under the pointer (by its title bar)')
time.sleep(0.8)

# the top edge maximises
mC = wm('Charlie window')
fxC, fyC, fwC, fhC = frame_xywh(mC)
psn = mark()
goto(fxC + 60, fyC + 1 + TITLE_H // 2)
hold(True)
time.sleep(0.3)
goto(fxC + 60, 300)
push(0, -60)
img = shot('snap-preview-top')
result(has(img, 4, 4, COL_ACCENT) and has(img, LW - 5, LH - 5, COL_ACCENT), 'against the top edge the outline covers the whole screen')
hold(False)
time.sleep(1.5)
mC = wm('Charlie window', psn)
result(mC is not None and mC['state'] == 'maximized' and (mC['x'], mC['y']) == (0, TITLE_H), 'dropping there maximises: %s' % (mC,))

# -- keyboard: Windows key + arrows ---------------------------------------------------------------------------------------------
def winkey(k, expect_state, label, minimized=False):
    p = mark()
    key('meta_l-%s' % k, 1.4)
    d = wm('Charlie window', p)
    ok = d is not None and d['state'].split(',')[0] == expect_state and (',minimized' in d['state']) == minimized
    result(ok, 'Windows+%s: %s (%s)' % (k, label, d['state'] if d else None))
    return d


winkey('down', 'floating', 'from maximised back to the old size')
winkey('left', 'left', 'to the left half')
winkey('right', 'floating', 'from the left half back to floating (like Windows 11)')
winkey('right', 'right', 'to the right half')
winkey('up', 'maximized', 'maximises')
winkey('down', 'floating', 'restores')
winkey('down', 'floating', 'minimises the restored window', minimized=True)
st = last_state()
img = shot('C-minimized')
dC = wm('Charlie window')
bad = differs(img, compose(bg, [as_win(wm('Echo window'), 0xc08030, False), as_win(wm('Bravo window'), 0x30c030, True)]), st)
result(bad == 0 and 'minimized' in dC['state'], 'a minimised window is gone from the screen and the one below has the focus (%d pixels off)' % bad)

# -- Alt+Tab ------------------------------------------------------------------------------------------------------------------------------
click(mE['x'] + 60, mE['y'] + 60)                      # E becomes the most recently used
pat = mark()
qmp.keys(True, 'alt'); time.sleep(0.3); qmp.keys(True, 'tab'); time.sleep(0.2); qmp.keys(False, 'tab')       # hold Alt, tap Tab
time.sleep(1.5)
st = last_state()
img = shot('alt-tab')
panel_w, panel_h = 3 * 200 + 2 * 4 + 16, 72
pxl, pyl = (LW - panel_w) // 2, (LH - panel_h) // 2
result(has(img, pxl + 3, pyl + panel_h // 2, COL_PANEL) or has(img, pxl + 9, pyl + 4, COL_PANEL), 'Alt+Tab shows a window list in the middle of the screen (panel #12141a)')
result(has(img, pxl + 8 + 1 * 204 + 150, pyl + 14, COL_SELECT) and not has(img, pxl + 8 + 150, pyl + 14, COL_SELECT), 'the second window (the one used before) is highlighted (#1f3a5f)')
light = bright_count(img, pxl + 8 + 204 + 56, pyl + 22, pxl + 8 + 204 + 190, pyl + 50)      # the title of the highlighted entry (light text; the others are the secondary grey)
result(light >= 20, 'window titles are written in the list (%d light pixels)' % light)
qmp.keys(False, 'alt')                                 # let go of Alt
time.sleep(2.0)
act = [m_ for m_ in WMLINE.finditer(serial()[pat:]) if m_.group(1) == 'activate']
result(bool(act) and act[-1].group(2) != 'Echo window' and act[-1].group(8) == '1', 'letting go of Alt switches to the highlighted window (%s)' % (act[-1].group(2) if act else None))
who = act[-1].group(2) if act else None
cl = {'Charlie window': 'C', 'Bravo window': 'B'}.get(who)
result(cl is not None and ('CLIENT %s: keyboard enter' % cl) in serial()[pat:], 'and that window got the keyboard')
pat = mark()
qmp.keys(True, 'alt'); time.sleep(0.3); qmp.keys(True, 'shift'); time.sleep(0.2)
qmp.keys(True, 'tab'); time.sleep(0.2); qmp.keys(False, 'tab')       # backwards: the last entry in the list, the minimised window
time.sleep(1.5)
img = shot('alt-tab-back')
result(has(img, pxl + 8 + 2 * 204 + 150, pyl + 14, COL_SELECT) and not has(img, pxl + 8 + 1 * 204 + 150, pyl + 14, COL_SELECT), 'Shift+Alt+Tab highlights the last window (the minimised one) instead')
qmp.keys(False, 'shift', 'alt')
time.sleep(2.0)
act = [m_ for m_ in WMLINE.finditer(serial()[pat:]) if m_.group(1) == 'activate']
result(bool(act) and act[-1].group(2) == 'Charlie window' and 'minimized' not in act[-1].group(7), 'releasing brings the minimised window back: %s' % ((act[-1].group(2, 7) if act else None),))
time.sleep(0.5)
st = last_state()
img = shot('C-back')

# -- the app asks: minimise, full screen, move, resize --------------------------------------------------------------------
pn = mark()
key('n', 1.5)
result('CLIENT C: asking to be minimised' in serial()[pn:] and 'minimized' in (wm('Charlie window', pn) or {'state': ''})['state'], 'an app can ask to be minimised (xdg_toplevel.set_minimized)')
click(mE['x'] + 60, mE['y'] + 60)
pf = mark()
key('f', 1.5)
result(re.search(r'CLIENT E: configure %dx%d states=fullscreen,activated' % (LW, LH), serial()[pf:]) is not None, 'full screen request: configure with the whole screen')
st = last_state()
img = shot('E-fullscreen')
bad = differs(img, compose(bg, [Win(0, 0, LW, LH, 0xc08030, None, 'u', True)]), st)
result(bad == 0, 'a full-screen window has no title bar or border (%d pixels off)' % bad)
key('f', 1.5)
dE = wm('Echo window')
result(dE is not None and dE['state'] == 'floating' and (dE['w'], dE['h']) == (mE['w'], mE['h']), 'and leaving full screen restores the old size: %s' % (dE,))
mE = dE
pmv = mark()
goto(mE['x'] + 150, mE['y'] + 100)
hold(True)
time.sleep(0.3)
key('d', 0.8)
a = last_state()
goto(a['px'] + 90, a['py'] + 70)
time.sleep(0.5)
hold(False)
time.sleep(1)
dE = wm('Echo window', pmv)
b = last_state()
result('CLIENT E: asking for a move' in serial()[pmv:] and dE is not None and abs(dE['x'] - (mE['x'] + round(b['px'] - a['px']))) <= 1,
       'an app can start a move with the pointer button held (xdg_toplevel.move): window moved to %s' % (((dE['x'], dE['y']) if dE else None),))
mE = dE
pmv = mark()
goto(mE['x'] + 150, mE['y'] + 100)
hold(True)
time.sleep(0.3)
key('r', 0.8)
a = last_state()
goto(a['px'] + 50, a['py'] + 40)
time.sleep(0.5)
hold(False)
time.sleep(1)
dE = wm('Echo window', pmv)
b = last_state()
result('CLIENT E: asking for a resize' in serial()[pmv:] and dE is not None and dE['w'] > mE['w'], 'an app can start a resize (xdg_toplevel.resize): size now %s' % (((dE['w'], dE['h']) if dE else None),))

# -- an app asking for client-side decoration is still given a title bar ------------------------------------------------------------
pf = mark()
guest('wltest win F 300 200 8030c0 --secs 2000 --csd --title "Foxtrot window" > /dev/console 2>&1 &')
result(wait_re(r'CLIENT F: decoration mode server_side', pf, 30) is not None, 'an app that asks for its own title bar is told the compositor draws it')
time.sleep(1.5)
mF = wm('Foxtrot window') or dict(zip(('x', 'y', 'w', 'h'), window_pos('Foxtrot window')), state='floating')
st = last_state()
img = shot('F-csd')
fxF, fyF, fwF, fhF = frame_xywh(dict(mF, state='floating'))
result(has(img, fxF + 14, fyF + 3, COL_TITLE_FOCUS) and bright_count(img, fxF + 12, fyF + 8, fxF + 140, fyF + 26) >= 20, 'and the title bar with the title is there')
pg = mark()
guest('wltest win G 300 200 30c0c0 --secs 2000 --nodeco --title "Golf window" > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "Golf window"', pg, 30) is not None, 'an app that does not know the decoration protocol also gets a window')
time.sleep(1.5)
mG = wm('Golf window') or dict(zip(('x', 'y', 'w', 'h'), window_pos('Golf window')), state='floating')
img = shot('G-nodeco')
fxG, fyG, fwG, fhG = frame_xywh(dict(mG, state='floating'))
result(has(img, fxG + 14, fyG + 3, COL_TITLE_FOCUS) and bright_count(img, fxG + 12, fyG + 8, fxG + 140, fyG + 26) >= 20, 'with a title bar too')

# -- an app that does not answer: marked in its title bar; closing it ends it -----------------------------------------------------------
ph = mark()
guest('wltest win H 480 220 c06020 --secs 2000 --title "Hotel window" --no-pong 25 > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "Hotel window"', ph, 30) is not None, 'a window of an app that will not answer pings is mapped')
time.sleep(0.6)
mH = wm('Hotel window') or dict(zip(('x', 'y', 'w', 'h'), window_pos('Hotel window')), state='floating')
fxH, fyH, fwH, fhH = frame_xywh(dict(mH, state='floating'))
img = shot('H-answering')
before = bright_count(img, fxH + 12, fyH + 8, fxH + fwH - 3 * BTN_W - 12, fyH + 26)
result(before >= 20, 'before the first ping goes unanswered the title is plain (%d bright pixels)' % before)
result(wait_re(r'vcomp: an app does not answer \(process \d+\): not responding', ph, 30) is not None, 'vcomp notices that the app does not answer its pings')
time.sleep(0.8)
img = shot('H-stuck')
after = bright_count(img, fxH + 12, fyH + 8, fxH + fwH - 3 * BTN_W - 12, fyH + 26)
result(after > before * 1.5, 'its title bar now says "(not responding)" before the title (%d -> %d bright pixels)' % (before, after))
pe = mark()
click(fxH + fwH - 1 - BTN_W // 2 - 1, fyH + 1 + TITLE_H // 2)
result(wait_re(r'vcomp: ending the app "[^"]*" \(process \d+\): it did not answer', pe, 10) is not None, 'the close button on it ends the app')
time.sleep(1.5)
result('CLIENT H: close requested' not in serial()[pe:] and 'CLIENT H: bye' not in serial()[pe:], 'the app was not asked nicely (it could not have answered) and did not say goodbye')
img = shot('H-gone')
result(not has(img, fxH + 14, fyH + 3, COL_TITLE_FOCUS) and not has(img, fxH + 14, fyH + 3, COL_TITLE_IDLE), 'its window is gone from the screen')

# an app that is slow but wakes up again: the mark goes away
pi_ = mark()
guest('wltest win I 480 220 2080c0 --secs 2000 --title "India window" --no-pong 4 > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "India window"', pi_, 30) is not None, 'a window of an app that is stuck for a few seconds is mapped')
result(wait_re(r'vcomp: an app does not answer', pi_, 30) is not None, 'it is marked while it does not answer')
result(wait_re(r'vcomp: the app answers again', pi_, 30) is not None, 'and the mark goes away when it answers again')
time.sleep(0.5)
result('vcomp: ending the app' not in serial()[pi_:], 'nothing ended it meanwhile')
mI = wm('India window') or dict(zip(('x', 'y', 'w', 'h'), window_pos('India window')), state='floating')
fxI, fyI, fwI, fhI = frame_xywh(dict(mI, state='floating'))
pc_ = mark()
click(fxI + fwI - 1 - BTN_W // 2 - 1, fyI + 1 + TITLE_H // 2)
result(wait_re(r'CLIENT I: close requested', pc_, 10) is not None and wait_re(r'CLIENT I: bye', pc_, 10) is not None, 'the close button on an app that answers again asks nicely, as before')

# Alt+F4 on a window that does not answer ends the app as well
pj = mark()
guest('wltest win J 480 220 20c080 --secs 2000 --title "Juliet window" --no-pong 60 > /dev/console 2>&1 &')
result(wait_re(r'vcomp: window mapped at .* title "Juliet window"', pj, 30) is not None, 'another window of an app that will not answer is mapped')
result(wait_re(r'vcomp: an app does not answer', pj, 30) is not None, 'it is marked')
key('alt-f4', 1.5)
result(wait_re(r'vcomp: ending the app', pj, 10) is not None, 'Alt+F4 ends it too')
time.sleep(1.0)

# -- closing: the close button, Alt+F4 ------------------------------------------------------------------------------------------------------
pc = mark()
mG = wm('Golf window')
fxG, fyG, fwG, fhG = frame_xywh(dict(mG, state='floating'))
click(fxG + fwG - 1 - BTN_W // 2 - 1, fyG + 1 + TITLE_H // 2)
result(wait_re(r'CLIENT G: close requested', pc, 10) is not None and wait_re(r'CLIENT G: bye', pc, 10) is not None, 'the close button asks the app to close and the window goes away')
pc = mark()
key('alt-f4', 1.5)
who = [n for n in 'FEC' if ('CLIENT %s: close requested' % n) in serial()[pc:]]
result(bool(who) and wait_re(r'CLIENT %s: bye' % who[0], pc, 10) is not None, 'Alt+F4 closes the window that has the focus (%s)' % (who[0] if who else None))

# ---- the rest of the windows: Alt+F4 until none is left -------------------------------------------------------------------------
for _ in range(10):
    if all(('CLIENT %s: bye' % n) in serial() for n in 'BCEF'):
        break
    key('alt-f4', 1.5)
time.sleep(2)
if 'CLIENT C: bye' not in serial():                    # only C is left and it is minimised: nothing has the focus. Alt+Tab (a list of one) brings it back
    pb = mark()
    qmp.keys(True, 'alt'); time.sleep(0.3); qmp.keys(True, 'tab'); time.sleep(0.2); qmp.keys(False, 'tab'); time.sleep(0.5); qmp.keys(False, 'alt')
    time.sleep(1.5)
    dC = wm('Charlie window', pb)
    result(dC is not None and 'minimized' not in dC['state'] and dC['active'], 'Alt+Tab with a single minimised window left brings it back with the focus: %s' % (dC,))
    key('alt-f4', 1.5)
left = [n for n in 'BCEFG' if ('CLIENT %s: bye' % n) not in serial()]
result(not left, 'every window was closed with Alt+F4 or its close button (still open: %s)' % (left,))
time.sleep(1)
st = last_state()
img = shot('empty')
bad = differs(img, (bg, np.ones((H, W), dtype=bool)), st)
result(bad == 0, 'with no windows left the screen is the plain background (%d pixels off)' % bad)

# ---- ending -----------------------------------------------------------------------------------------------------------------
key('esc', 1)
result(wait_for('vcomp: bye', 30), 'Esc ends vcomp now that no app has the keyboard')
guest('quit')
result(wait_for('READY:done', 30), 'the guest finished')
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
