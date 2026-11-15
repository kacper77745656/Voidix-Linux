#!/usr/bin/env python3
"""Bench for vcomp's side of the desktop shell protocol (milestone 7, step 6), with the stand-in shell shelltest:
panels (drawing, layers, transparent corners, pointer), the window list, the reserved strip, the Windows key,
the keyboard grab, full screen, a second shell being refused, and the shell going away.
Usage: BENCH=shellbench.py tests/wl/run.sh OUTDIR [WxH [SCALE]]   (animations off, ANIMMS=0)"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # python3 -I does not add the script folder
from benchlib import *

FIFO = '/tmp/sh.cmd'


def say(line):
    guest('echo "%s" > %s' % (line, FIFO))


def said(pattern, pos, timeout=8):
    return wait_re(r'SHELL: ' + pattern, pos, timeout)


def count_said(pattern, pos):
    return count(r'SHELL: ' + pattern, pos)


def window_events(title, pos):
    """The (id, flags) of every window event for this title after position pos."""
    return [(int(m.group(1)), int(m.group(2))) for m in re.finditer(r'SHELL: window (\d+) app="[^"]*" title="%s" flags=(\d+)' % re.escape(title), serial()[pos:])]


def add_panel(exp, care, x, y, w, h, color, r):
    """Paint a panel into an expected picture; its rounded corners are not compared."""
    exp_img, care_mask = exp, care
    x0, y0, x1, y1 = x * S, y * S, (x + w) * S, (y + h) * S
    exp_img[max(0, y0):min(H, y1), max(0, x0):min(W, x1)] = rgb(color)
    R = r * S
    for cx, cy in ((x0, y0), (x1 - R, y0), (x0, y1 - R), (x1 - R, y1 - R)):
        care_mask[max(0, cy):max(0, cy + R), max(0, cx):max(0, cx + R)] = False


def screen(name, windows, panels_on):
    st = last_state()
    img = shot(name)
    exp, care = compose(bg, windows)
    for pn in panels_on:
        add_panel(exp, care, *pn)
    return img, differs(img, (exp, care), st), st


# ---- start-up --------------------------------------------------------------------------------------
if not wait_for('READY:socket', 240):
    result(False, 'guest started vcomp and its socket (see serial log)')
    sys.exit(1)
result(wait_for('first picture shown', 30), 'first picture shown')
time.sleep(1)
bg = background()
st = last_state()

# A program that is not the trusted user cannot take the shell role, not even when nobody has it yet.
pu = mark()
guest('chmod 777 /run/wl/wayland-0; mkfifo -m 666 /tmp/sh0.cmd; shelltest /tmp/sh0.cmd --uid 1000 > /dev/console 2>&1 &')
result(said(r'PROTOCOL ERROR voidix_shell code 3', pu, 20) is not None, 'a program running as another user is thrown out when it binds voidix_shell (not_allowed)')
result(wait_re(r'vcomp: process \d+ \(user 1000\) tried to be the desktop shell: refused', pu, 5) is not None, 'and vcomp says who tried')

p0 = mark()
guest('mkfifo %s; shelltest %s > /dev/console 2>&1 &' % (FIFO, FIFO))
result(said(r'output %dx%d scale %d' % (LW, LH, S), p0, 30) is not None, 'the shell binds voidix_shell and is told the screen: %dx%d scale %d' % (LW, LH, S))
result(said('ready', p0, 10) is not None, 'the stand-in shell is running')

# ---- a window appears in the shell's list --------------------------------------------------------------------
AW, AH, ACOL = 600, 300, 0xc03030
p1 = mark()
guest('wltest win A %d %d c03030 --secs 2000 --title "Alpha window" > /dev/console 2>&1 &' % (AW, AH))
mt = said(r'window (\d+) app="([^"]*)" title="Alpha window" flags=(\d+)', p1, 30)
idA = int(mt.group(1)) if mt else None
result(mt is not None and int(mt.group(3)) & 2 and not int(mt.group(3)) & 1, 'the shell hears about the new window: id %s, app "%s", active, not minimised' % (idA, mt.group(2) if mt else None))
time.sleep(1.5)
pos = window_pos('Alpha window')
A = Win(pos[0], pos[1], AW, AH, ACOL, None, 'f', True)

# ---- panels: made but not shown -------------------------------------------------------------------------------
P_MENU = (500, 450, 360, 300, 0x181a20, 16)
P_BAR = (520, 600, 400, 56, 0x12141a, 28)
P_TOAST = (1100, 12, 300, 56, 0x4a7ac4, 14)
P_TOAST2 = (1150, 30, 200, 56, 0x3050ff, 14)
p2 = mark()
for name, layer, geo in (('menu', 1, P_MENU), ('bar', 0, P_BAR), ('toast', 2, P_TOAST), ('toast2', 2, P_TOAST2)):
    say('panel %s %d %d %d %06x %d %d %d' % (name, layer, geo[2], geo[3], geo[4], geo[0], geo[1], geo[5]))
    time.sleep(0.5)
result(count_said('made ', p2) == 4, 'four panels were made (menu, bar, toast, toast2)')
time.sleep(1)
img, bad, st = screen('panels-hidden', [A], [])
result(bad == 0, 'panels that were not shown are not drawn (%d pixels off)' % bad)

# ---- shown: above the window, by layer, then by age -----------------------------------------------------------------
for name in ('menu', 'bar', 'toast', 'toast2'):
    say('show %s fade' % name)
time.sleep(1.5)
img, bad, st = screen('panels-shown', [A], [P_BAR, P_MENU, P_TOAST, P_TOAST2])
result(bad == 0, 'shown panels are drawn above the window, bar under menu (layers, though the menu was made first), toast2 over toast (%d pixels off)' % bad)
mx, my = P_MENU[0], P_MENU[1]
result(not has(img, mx + 1, my + 1, P_MENU[4], 3) and not has(img, mx + 2, my + 2, P_MENU[4], 3), 'the rounded corner of a panel is transparent (the window shows through)')

# ---- the pointer ----------------------------------------------------------------------------------------------------
p3 = mark()
goto(700, 700)
result(said(r'ptr enter menu ', p3, 6) is not None, 'the pointer over a visible pixel of the menu goes to the menu')
p3 = mark()
goto(895, 628)
result(said(r'ptr enter bar ', p3, 6) is not None, 'moving on to the part of the bar the menu does not cover goes to the bar')
p3 = mark()
goto(700, 700)
click(700, 700)
result(said(r'ptr button 272 1', p3, 6) is not None and said(r'ptr button 272 0', p3, 6) is not None, 'clicks reach the panel')
p3 = mark()
goto(mx + 1, my + 1)
time.sleep(0.5)
result(said(r'ptr leave menu', p3, 6) is not None and count_said(r'ptr enter', p3) == 0, 'over the transparent corner the pointer goes through to what is behind the panel')

# ---- reserved strip -----------------------------------------------------------------------------------------------
p4 = mark()
say('reserve 80')
time.sleep(0.5)
mc.cmd('sendkey meta_l-up')
time.sleep(2.5)
d = wm('Alpha window', p4)
result(d is not None and d['state'] == 'maximized' and (d['x'], d['y'], d['w'], d['h']) == (0, TITLE_H, LW, LH - 80 - TITLE_H),
       'maximising stops above the reserved 80 pixels: %s' % (d,))
img, bad, st = screen('maximised-reserved', [as_win(d, ACOL, True)] if d else [A], [P_BAR, P_MENU, P_TOAST, P_TOAST2])
result(bad == 0, 'the maximised window is drawn above the strip, panels over it (%d pixels off)' % bad)
p4 = mark()
say('reserve 0')
time.sleep(2.5)
d = wm('Alpha window', p4)
result(d is not None and d['h'] == LH - TITLE_H, 'giving the strip back makes the maximised window taller again: %s' % (d,))
mc.cmd('sendkey meta_l-down')
time.sleep(1.5)

# ---- the Windows key ----------------------------------------------------------------------------------------------------
p5 = mark()
mc.cmd('sendkey meta_l')
time.sleep(1)
result(count_said('super', p5) == 1, 'the Windows key pressed and let go on its own is passed to the shell')
mc.cmd('sendkey meta_l-right')
time.sleep(1.5)
result(count_said('super', p5) == 1, 'Windows + an arrow is not (and still snaps the window)')
mc.cmd('sendkey meta_l-left')
time.sleep(1.5)
pos = window_pos('Alpha window')
d = wm('Alpha window', p5)
A = as_win(d, ACOL, True)

# ---- the keyboard grab ----------------------------------------------------------------------------------------------------
p6 = mark()
guest('wltest win B %d %d 30c030 --secs 2000 --title "Bravo window" > /dev/console 2>&1 &' % (AW, AH))
wait_re(r'vcomp: window mapped at[^\n]*Bravo', p6, 30)
time.sleep(2)
mB = said(r'window (\d+) app="[^"]*" title="Bravo window"', p6, 10)
idB = int(mB.group(1)) if mB else None
dA, dB = wm('Alpha window', p6), wm('Bravo window', p6)
p7 = mark()
say('grab menu')
time.sleep(1)
result(said('kb enter menu', p7, 6) is not None, 'a panel can take the keyboard')
mc.cmd('sendkey a')
time.sleep(1)
result(said(r'key 30 1', p7, 6) is not None and 'CLIENT B: key 30' not in serial()[p7:], 'a key then goes to the panel, not to the window that was active')
p8 = mark()
xa, ya = pos[0] + 5, pos[1] + 20                       # a spot of the Alpha window that Bravo does not cover
click(xa, ya)
time.sleep(1)
result(said(r'dismissed menu', p8, 6) is not None, 'a click outside the shell tells the grabbing panel it was dismissed')
result(not any(f & 2 for _, f in window_events('Alpha window', p8)) and 'CLIENT A: keyboard enter' not in serial()[p8:], 'and the click does not go to the window under it (it is not raised or given the keyboard)')
p9 = mark()
say('ungrab menu')
time.sleep(1)
mc.cmd('sendkey b')
time.sleep(1)
# since 2026-11-15 the grab ends with `dismissed` itself (the stuck-grab fault, tests/shell/click-outside.sh): the keyboard is
# back with the active window from p8 on, and the `ungrab` after it changes nothing
result('kb leave menu' in serial()[p8:] and 'CLIENT B: keyboard enter' in serial()[p8:], 'the dismissal ends the grab: the keyboard is back with the window that was active')
result('CLIENT B: key 48 down' in serial()[p9:], 'and keys go to that window again')
p10 = mark()
click(xa, ya)
time.sleep(1)
result(any(f & 2 for _, f in window_events('Alpha window', p10)) or 'CLIENT A: keyboard enter' in serial()[p10:], 'without the grab the same click focuses the window under it')

# ---- full screen --------------------------------------------------------------------------------------------------------------
p11 = mark()
mc.cmd('sendkey f')
time.sleep(2)
result(said(r'fullscreen 1', p11, 8) is not None, 'a full-screen window is reported to the shell')
mc.cmd('sendkey f')
time.sleep(2)
result(said(r'fullscreen 0', p11, 8) is not None, 'and so is leaving full screen')

# ---- the shell moves windows ---------------------------------------------------------------------------------------------------
p12 = mark()
say('minimize %d' % idA)
mt = said(r'window %d app="[^"]*" title="Alpha window" flags=(\d+)' % idA, p12, 8)
result(mt is not None and int(mt.group(1)) & 1, 'the shell can minimise a window and is told it is minimised (flags %s)' % (mt.group(1) if mt else None))
p12 = mark()
say('activate %d' % idA)
mt = said(r'window %d app="[^"]*" title="Alpha window" flags=(\d+)' % idA, p12, 8)
result(mt is not None and int(mt.group(1)) & 2 and not int(mt.group(1)) & 1, 'it can bring it back with the keyboard focus (flags %s)' % (mt.group(1) if mt else None))
p12 = mark()
say('hide bar fade')
say('hide toast2 fade')
time.sleep(1.5)
img, bad, st = screen('hidden-again', [as_win(wm('Bravo window'), 0x30c030, False), as_win(wm('Alpha window'), ACOL, True)], [P_MENU, P_TOAST])
result(bad == 0, 'hidden panels are gone, the others stay (%d pixels off)' % bad)
say('destroy toast')
time.sleep(1)
img, bad, st = screen('destroyed', [as_win(wm('Bravo window'), 0x30c030, False), as_win(wm('Alpha window'), ACOL, True)], [P_MENU])
result(bad == 0, 'a destroyed panel is gone (%d pixels off)' % bad)

# ---- a second shell is refused --------------------------------------------------------------------------------------------------
p13 = mark()
guest('mkfifo /tmp/sh2.cmd; shelltest /tmp/sh2.cmd > /dev/console 2>&1 &')
result(said(r'PROTOCOL ERROR voidix_shell code 0', p13, 15) is not None, 'a second program cannot take the shell role (protocol error in_use)')

# ---- the shell goes away ----------------------------------------------------------------------------------------------------------
say('reserve 80')
time.sleep(0.5)
mc.cmd('sendkey meta_l-up')
time.sleep(2.5)
d = wm('Alpha window')
result(d is not None and d['state'] == 'maximized' and d['h'] == LH - 80 - TITLE_H, 'the strip is reserved again (maximised height %s)' % (d['h'] if d else None))
p14 = mark()
say('quit')
result(said('bye', p14, 10) is not None, 'the shell ended')
time.sleep(3)
d = wm('Alpha window', p14)
result(d is not None and d['h'] == LH - TITLE_H, 'when the shell is gone the maximised window gets the whole screen again: %s' % (d,))
time.sleep(1)
img, bad, st = screen('no-panels', [as_win(wm('Bravo window'), 0x30c030, False), as_win(wm('Alpha window'), ACOL, True)], [])
result(bad == 0, 'the panels went with the shell (%d pixels off)' % bad)

# ---- the end ---------------------------------------------------------------------------------------------------------------------------
for _ in range(6):
    if 'CLIENT A: bye' in serial() and 'CLIENT B: bye' in serial():
        break
    key('alt-f4', 1.5)
key('esc', 1)
result(wait_for('vcomp: bye', 30), 'Esc ends vcomp now that no app has the keyboard')
guest('quit')
result(wait_for('READY:done', 30), 'the guest finished')
print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
sys.exit(1 if res['fail'] else 0)
