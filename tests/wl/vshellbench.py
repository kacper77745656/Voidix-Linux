#!/usr/bin/env python3
"""Bench for the desktop shell vshell (milestone 7, step 6): the real vshell runs in the QEMU test machine on top of vcomp, with
a fake vpower and a fake vinit (fakesrv), a fake battery in a fake /sys, sample .app files, and wltest windows as the apps.
Checks what is on the screen (pixel colours at the places the mock-up gives), what the shell does when clicked or typed at
(what the fakes receive, what windows do), and the things that can go wrong (a server that goes away, a second shell).
Usage: BENCH=vshellbench.py tests/wl/run.sh OUTDIR [WxH [SCALE]]   (animations off, ANIMMS=0)"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # python3 -I does not add the script folder
from benchlib import *

C_PILL, C_MENU, C_TILE, C_TILE_OFF, C_LIGHT, C_TEXT2, C_FIELD = 0x12141a, 0x181a20, 0x22252d, 0x1a1c21, 0x8fb4ee, 0x8c93a3, 0x0d0e12
VSH = 'vshell --run /tmp/vsrun'
dn = [0]


def vctl(cmd, timeout=15):
    """Send a line to the shell's socket (the shell runs with --test) and return what it answers."""
    dn[0] += 1
    n = dn[0]
    p = mark()
    guest('echo "CTL<<%d"; %s --ctl "%s" 2>&1; echo ">>CTL%d"' % (n, VSH, cmd, n))
    if not wait_re(r'>>CTL%d' % n, p, timeout):
        return None
    txt = serial()[p:]
    a = txt.index('CTL<<%d' % n)
    b = txt.index('>>CTL%d' % n, a)
    return txt[a:b].splitlines()[1:]


def dump():
    lines = vctl('dump')
    if lines is None:
        return None
    d = dict(items=[], wins=[], cards=[], pinned=[], homerows=[], ctx=[], raw=lines)
    for ln in lines:
        ln = ln.strip()
        m = re.match(r'screen (\d+) (\d+) (\d+)$', ln)
        if m:
            d['screen'] = tuple(int(v) for v in m.groups())
        m = re.match(r'home (\d) quick (\d) ctx (\d) fullscreen (\d) hidden (\d)$', ln)
        if m:
            d.update(zip(('home', 'quick', 'ctx', 'fullscreen', 'hidden'), (int(v) for v in m.groups())))
        m = re.match(r'bar mid (-?\d+) (-?\d+) (\d+) (\d+) right (-?\d+) (-?\d+) (\d+) (\d+)$', ln)
        if m:
            g = [int(v) for v in m.groups()]
            d['mid'], d['right'] = tuple(g[:4]), tuple(g[4:])
        m = re.match(r'item (\d+) kind (\d) app_id (.*?) nwin (\d+) focused (\d) pinned (\d) at (-?\d+) (-?\d+) (\d+) (\d+)$', ln)
        if m:
            g = m.groups()
            d['items'].append(dict(kind=int(g[1]), app=g[2], nwin=int(g[3]), focused=int(g[4]), pinned=int(g[5]), x=int(g[6]), y=int(g[7]), w=int(g[8]), h=int(g[9])))
        m = re.match(r'pinned (\S+)$', ln)
        if m:
            d['pinned'].append(m.group(1))
        m = re.match(r'win (\d+) app (.*?) flags (\d+) title (.*)$', ln)
        if m:
            d['wins'].append(dict(id=int(m.group(1)), app=m.group(2), flags=int(m.group(3)), title=m.group(4)))
        m = re.match(r'homeq \[(.*)\] rows (\d+) sel (\d+) n (\d+)$', ln)
        if m:
            d['query'], d['rows'], d['sel'], d['n'] = m.group(1), int(m.group(2)), int(m.group(3)), int(m.group(4))
        m = re.match(r'homerow (\d+) (.*)$', ln)
        if m:
            d['homerows'].append(m.group(2))
        m = re.match(r'ctxitem (\d+) (.*)$', ln)
        if m:
            d['ctx'].append(m.group(2))
        m = re.match(r'cards (\d+) expanded (\d) level (\d) \[(.*) (-?\d+)/(\d+)\] more (\d)$', ln)
        if m:
            g = m.groups()
            d['ncards'], d['expanded'], d['level'], d['level_text'], d['level_value'], d['level_max'], d['more'] = int(g[0]), int(g[1]), int(g[2]), g[3], int(g[4]), int(g[5]), int(g[6])
        m = re.match(r'card (\d+) (.*?) \| (.*?) \| (.*) shown (\d) at (-?\d+) (-?\d+) h (\d+)$', ln)
        if m:
            g = m.groups()
            d['cards'].append(dict(icon=g[1], title=g[2], detail=g[3], shown=int(g[4]), x=int(g[5]), y=int(g[6]), h=int(g[7])))
        m = re.match(r'power (\d) volume (-?\d+) muted (\d) bright (-?\d+)/(\d+) airplane (\d) wifi (\S+)$', ln)
        if m:
            g = m.groups()
            d['power'], d['volume'], d['muted'], d['bright'], d['steps'], d['airplane'], d['wifi'] = int(g[0]), int(g[1]), int(g[2]), int(g[3]), int(g[4]), int(g[5]), g[6]
        m = re.match(r'clock (.*) (\d\d/\d\d/\d{4}) battery (\d) (\d+)%$', ln)
        if m:
            d['clock'], d['date'], d['battery'], d['pct'] = m.group(1), m.group(2), int(m.group(3)), int(m.group(4))
    return d


def until(cond, timeout=15, what=None):
    """Ask the shell for its state until cond(state) is true; returns the state (or the last one)."""
    end = time.time() + timeout
    d = None
    while time.time() < end:
        d = dump()
        if d is not None and cond(d):
            return d
        time.sleep(0.5)
    return d


def fake(line):
    guest('echo "%s" > /tmp/pw.fifo' % line)


def fakes_said(pattern, pos, timeout=8):
    return wait_re(r'FAKE ' + pattern, pos, timeout)


def rclick(tx, ty):
    st = goto(tx, ty)
    mc.cmd('mouse_button 4')
    time.sleep(0.3)
    mc.cmd('mouse_button 0')
    time.sleep(0.8)
    return st


def item_of(d, app):
    for it in d['items']:
        if it['kind'] == 2 and it['app'] == app:
            return it
    return None


def cx(it):
    return it['x'] + it['w'] // 2


def cy(it):
    return it['y'] + it['h'] // 2


def mid_width(items):
    w = 2 * 9 + sum(i['w'] for i in items) + 4 * (len(items) - 1)
    return w


def bright_in(img, x0, y0, x1, y1):
    return bright_count(img, x0, y0, x1, y1)


def start_app(name, title, app, color='3060c0', w=500, h=300):
    p = mark()
    guest('wltest win %s %d %d %s --secs 2000 --title "%s" --app-id %s > /dev/console 2>&1 &' % (name, w, h, color, title, app))
    return p


# ---- start-up ---------------------------------------------------------------------------------------------------
if not wait_for('READY:socket', 240):
    result(False, 'guest started vcomp and its socket (see serial log)')
    sys.exit(1)
result(wait_for('first picture shown', 30), 'first picture shown')
time.sleep(1)
bg = background()

guest('mkdir -p /tmp/sys/class/power_supply/BAT0 /tmp/state; cd /tmp/sys/class/power_supply/BAT0; '
      'echo Battery > type; echo 87 > capacity; echo Discharging > status; cd /')
guest('fakesrv power /tmp/pw.sock /tmp/pw.fifo > /dev/console 2>&1 &')
guest('fakesrv launch /tmp/vi.sock > /dev/console 2>&1 &')
result(wait_for('FAKE power: listening', 20) and wait_for('FAKE launch: listening', 20), 'the fake vpower and vinit are listening')
p0 = mark()
guest('vshell --test --fonts /usr/share/fonts/inter --apps /usr/share/apps --state /tmp/state --run /tmp/vsrun --sys /tmp/sys '
      '--power /tmp/pw.sock --launch /tmp/vi.sock > /dev/console 2>&1 &')
mt = wait_re(r'vshell: ready (\d+)x(\d+) scale (\d+)', p0, 60)
result(mt is not None and (int(mt.group(1)), int(mt.group(2)), int(mt.group(3))) == (LW, LH, S), 'vshell starts and is told the screen: %dx%d scale %d' % (LW, LH, S))
result('app file mangled.app ignored (no command)' in serial()[p0:], 'an app file without a command is ignored and logged')
result(fakes_said('power: connected', p0, 10) is not None, 'vshell connects to the (fake) vpower')
time.sleep(2)

d = until(lambda d: d.get('power') == 1 and d.get('battery') == 1)
result(d is not None and d['screen'] == (LW, LH, S), 'the shell state can be read: screen %s' % ((d['screen'] if d else None),))
result(d['power'] == 1 and d['volume'] == 40 and d['muted'] == 0 and d['bright'] == 8 and d['steps'] == 16 and d['airplane'] == 0 and d['wifi'] == 'connected',
       'the first state lines from vpower arrive: volume 40, brightness 8 of 16, Wi-Fi connected (%s %s %s/%s %s)' % (d['volume'], d['muted'], d['bright'], d['steps'], d['wifi']))
result(re.match(r'^\d{1,2}:\d\d (AM|PM)$', d['clock']) is not None and re.match(r'^\d\d/\d\d/\d{4}$', d['date']) is not None,
       'clock is 12-hour and the date DD/MM/YYYY: "%s" "%s"' % (d['clock'], d['date']))
result(d['battery'] == 1 and d['pct'] == 87, 'the battery is read from sysfs: %s%%' % d['pct'])
result(len(d['items']) == 1 and d['items'][0]['kind'] == 0 and d['pinned'] == [], 'at first the centre pill has only the home button and nothing is pinned')

# ---- the idle picture -----------------------------------------------------------------------------------------------
st = last_state()
img = shot('idle')
mx, my, mw, mh = d['mid']
rx, ry, rw, rh = d['right']
result((mx, my, mw, mh) == ((LW - mid_width(d['items'])) // 2, LH - 68, mid_width(d['items']), 56) and mid_width(d['items']) == 58,
       'the centre pill is 58x56 (home button, 8+1 padding), centred, 12 above the bottom: %s' % ((mx, my, mw, mh),))
result(ry == LH - 68 and rx + rw == LW - 12 and rh == 56, 'the right pill is 56 high, 12 from the right and bottom edge: %s' % ((rx, ry, rw, rh),))
mid_y = my + 28
result(has(img, mx, mid_y, COL_BORDER, 30) and has(img, mx + mw - 1, mid_y, COL_BORDER, 30) and has(img, mx + 4, mid_y, C_PILL, 4),
       'the centre pill is drawn: border #323642 at both ends of its middle row, fill #12141a inside')
result(has(img, rx, mid_y, COL_BORDER, 30) and has(img, rx + rw - 1, mid_y, COL_BORDER, 30) and has(img, rx + 4, mid_y, C_PILL, 4),
       'the right pill is drawn the same way')
result(not has(img, mx + 1, my + 1, C_PILL, 3) and not has(img, rx + 1, ry + 1, C_PILL, 3), 'the pills are round: their corners show the desktop')
result(bright_in(img, mx + 19, my + 18, mx + 39, my + 38) >= 20 * S, 'the home button shows its icon (%d light pixels)' % bright_in(img, mx + 19, my + 18, mx + 39, my + 38))
result(bright_in(img, rx + rw - 90, ry + 10, rx + rw - 12, ry + 28) >= 15 * S, 'the clock is drawn (%d light pixels)' % bright_in(img, rx + rw - 90, ry + 10, rx + rw - 12, ry + 28))
result(bright_in(img, rx + 9, ry + 11, rx + 9 + 100, ry + 45) >= 60 * S, 'the status group shows icons and the battery text (%d light pixels)' % bright_in(img, rx + 9, ry + 11, rx + 9 + 100, ry + 45))

print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
guest('quit')
time.sleep(5)
sys.exit(1 if res['fail'] else 0)
