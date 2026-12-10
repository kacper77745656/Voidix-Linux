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
            d.update(zip(('home_open', 'quick_open', 'ctx_open', 'fullscreen', 'hidden'), (int(v) for v in m.groups())))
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
        m = re.match(r'saver (\d)$', ln)
        if m:
            d['saver'] = int(m.group(1))
        m = re.match(r'mic (\d)$', ln)
        if m:
            d['mic'] = int(m.group(1))
        m = re.match(r'(ctx|home|quick)rect (-?\d+) (-?\d+) (\d+) (\d+)$', ln)
        if m:
            d[m.group(1) + 'rect'] = tuple(int(v) for v in m.groups()[1:])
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
        try:
            ok = d is not None and cond(d)
        except (KeyError, IndexError, TypeError):
            ok = False
        if ok:
            return d
        time.sleep(0.5)
    return d


def fake(line):
    guest('echo "%s" > /tmp/pw.fifo' % line)


def fakes_said(pattern, pos, timeout=8):
    return wait_re(r'(?m)FAKE ' + pattern.replace('$', r'\r?$'), pos, timeout)


def rclick(tx, ty):
    st = goto(tx, ty)
    mc.cmd('mouse_button 2')                                # QEMU: 1 left, 2 right, 4 middle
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


def ink(img, x0, y0, x1, y1, bgcol):
    """How many pixels of a logical rectangle differ clearly from the background colour (text, icons)."""
    reg = img[int(y0 * S):int(y1 * S), int(x0 * S):int(x1 * S)]
    return int((np.abs(reg - rgb(bgcol)).max(axis=2) > 30).sum())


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


# ---- windows show up in the centre pill ------------------------------------------------------------------------
p1 = start_app('FA', 'Files A', 'files')
d = until(lambda d: item_of(d, 'files') is not None, 60)
fi = item_of(d, 'files')
result(fi is not None and fi['nwin'] == 1 and fi['focused'] == 1 and not fi['pinned'] and [i['kind'] for i in d['items']] == [0, 1, 2],
       'a window of the app "files" adds one item after a divider, focused: %s' % ([(i['kind'], i['app'], i['nwin'], i['focused']) for i in d['items']],))
time.sleep(1.5)
goto(200, 200)
time.sleep(0.5)
img = shot('files-one')
mx, my, mw, mh = d['mid']
result(mw == 18 + 40 + 9 + 40 + 8 and mx == (LW - mw) // 2, 'the centre pill grew to %d wide and stays centred' % mw)
result(has(img, cx(fi), fi['y'] + 3, 0x1f3a5f, 6) and has(img, cx(fi), fi['y'] + 35, C_LIGHT, 20),
       'the focused app has the #1f3a5f fill and the 14x3 light bar under its icon')
result(bright_in(img, fi['x'] + 10, fi['y'] + 10, fi['x'] + 30, fi['y'] + 30) >= 20 * S, 'the Files icon (a drawing of vkit) is shown (%d light pixels)' % bright_in(img, fi['x'] + 10, fi['y'] + 10, fi['x'] + 30, fi['y'] + 30))

p1 = start_app('FB', 'Files B', 'files', '30a060')
d = until(lambda d: (item_of(d, 'files') or {}).get('nwin') == 2, 60)
fi = item_of(d, 'files')
result(fi is not None and fi['nwin'] == 2 and len(d['items']) == 3, 'a second window of the same app is still one item, with window count 2')
time.sleep(1.5)
goto(200, 200)
time.sleep(0.5)
img = shot('files-two')
result(has(img, fi['x'] + 27, fi['y'] + 8, 0x4a7ac4, 8), 'the item shows a small blue count badge for several windows')

p1 = start_app('BR', 'Browser A', 'browser', 'c06030')
d = until(lambda d: item_of(d, 'browser') is not None, 60)
fi, br = item_of(d, 'files'), item_of(d, 'browser')
result(br is not None and [i['app'] for i in d['items'] if i['kind'] == 2] == ['files', 'browser'] and br['focused'] == 1 and fi['focused'] == 0,
       'a window of another app adds an item after the first one (oldest first) and takes the focus')
time.sleep(1.5)
goto(200, 200)
time.sleep(0.5)
img = shot('files-browser')
result(has(img, cx(fi), fi['y'] + 35, C_TEXT2, 12) and not has(img, cx(fi), fi['y'] + 3, 0x1f3a5f, 6) and has(img, cx(br), br['y'] + 35, C_LIGHT, 20),
       'a running app that is not focused has a small grey dot, the focused one the light bar')
mx, my, mw, mh = d['mid']
result(mw == 18 + 40 + 9 + 40 + 40 + 12, 'the pill is now %d wide' % mw)

p2 = mark()
click(cx(fi), cy(fi))
d = until(lambda d: any(w['app'] == 'files' and w['flags'] & 2 for w in d['wins']))
act = [w for w in d['wins'] if w['flags'] & 2]
result(len(act) == 1 and act[0]['app'] == 'files' and act[0]['title'] == 'Files B', 'clicking an app that is not in front brings its most recent window to the front: %s' % ([(w['title'], w['flags']) for w in d['wins']],))
click(cx(fi), cy(fi))
d = until(lambda d: any(w['title'] == 'Files B' and w['flags'] & 1 for w in d['wins']))
fb = [w for w in d['wins'] if w['title'] == 'Files B']
fa = [w for w in d['wins'] if w['title'] == 'Files A']
result(fb and fb[0]['flags'] & 1 and fa and not fa[0]['flags'] & 1, 'clicking the focused app minimises only its front window (B minimised, A not)')
click(cx(fi), cy(fi))
d = until(lambda d: any(w['title'] == 'Files B' and not w['flags'] & 1 and w['flags'] & 2 for w in d['wins']))
fb = [w for w in d['wins'] if w['title'] == 'Files B']
result(fb and fb[0]['flags'] & 2 and not fb[0]['flags'] & 1, 'clicking it again (it is no longer in front) brings the minimised window back')


# ---- the home menu ------------------------------------------------------------------------------------------------------------
APPS = ['Broken app', 'Browser', 'Files', 'Notes', 'Paint', 'Settings', 'Terminal']
HX = (LW - 360) // 2


def home_geom(rows):
    hh = 167 + rows * 40
    return HX, LH - 80 - hh, hh


def close_all():
    vctl('closeall')
    time.sleep(0.8)


def row_y(hy, r):
    return hy + 69 + r * 40


def open_home():
    mc.cmd('sendkey meta_l')
    return until(lambda d: d.get('home_open') == 1, 15)


goto(200, 200)
d = open_home()
hx, hy, hh = home_geom(7)
result(d.get('home_open') == 1 and d['homerows'] == APPS and d['query'] == '' and d['sel'] == 0 and d['rows'] == 7,
       'the Windows key opens the home menu: all 7 apps in alphabetical order, the broken app file left out: %s' % (d['homerows'],))
result(d.get('homerect') == (hx, hy, 360, hh), 'the menu is 360x%d, centred, its bottom 80 above the screen edge: %s' % (hh, d.get('homerect')))
time.sleep(1.2)
img = shot('home-open')
result(has(img, hx + 100, hy + 8, C_MENU, 3) and has(img, hx, hy + 200, COL_BORDER, 30) and has(img, hx + 100, hy + hh - 1, COL_BORDER, 30),
       'the menu has the #181a20 fill and the #323642 border')
result(has(img, hx + 17 + 100, hy + 17, COL_ACCENT, 12) and has(img, hx + 17 + 300, hy + 30, C_FIELD, 3), 'the search field has the blue border and the dark #0d0e12 fill')
result(has(img, hx + 300, row_y(hy, 0) + 20, 0x1f3a5f, 3) and has(img, hx + 300, row_y(hy, 1) + 20, C_MENU, 3), 'the first row is selected (#1f3a5f), the second is not')
result(bright_in(img, hx + 29, row_y(hy, 2) + 10, hx + 49, row_y(hy, 2) + 30) >= 20 * S, 'the app rows show icons (Files: %d light pixels)' % bright_in(img, hx + 29, row_y(hy, 2) + 10, hx + 49, row_y(hy, 2) + 30))
pr = row_y(hy, 4) + 10
result(has(img, hx + 29 + 3, pr + 10, 0xe08030, 50) and has(img, hx + 29 + 10, pr + 10, 0x2040c0, 60), 'an app with a PNG icon shows the picture, scaled (orange ring, blue middle)')
nr = row_y(hy, 3) + 10
result(bright_in(img, hx + 29, nr, hx + 49, nr + 20) >= 8 * S, 'an app without an icon gets a letter tile (%d light pixels)' % bright_in(img, hx + 29, nr, hx + 49, nr + 20))
bty = hy + 69 + 280 + 12 + 1 + 12
result(all(has(img, hx + 17 + int(i * 83.5) + 6, bty + 28, C_TILE, 4) for i in range(4)) and bright_in(img, hx + 17, bty, hx + 343, bty + 56) >= 60 * S,
       'the four power buttons (#22252d) with icons and labels are in the footer')

key('f', 0.8)
key('i', 0.8)
d = until(lambda d: d.get('query') == 'fi')
result(d.get('query') == 'fi' and d['homerows'] == ['Files'] and d['rows'] == 1, 'typing "fi" searches: only Files is left, the menu shrinks to one row')
hx, hy, hh = home_geom(1)
result(d.get('homerect') == (hx, hy, 360, hh), 'the shrunken menu keeps its bottom edge: %s' % (d.get('homerect'),))
key('backspace', 0.8)
key('backspace', 0.8)
d = until(lambda d: d.get('query') == '' and d.get('n') == 7)
result(d.get('query') == '' and d['n'] == 7, 'Backspace takes the letters back and all apps are back')
hx, hy, hh = home_geom(7)
goto(hx + 100, row_y(hy, 3) + 20)
d = until(lambda d: d.get('sel') == 3)
result(d.get('sel') == 3, 'moving the pointer over a row selects it')
key('down', 0.8)
d = until(lambda d: d.get('sel') == 4)
result(d.get('sel') == 4, 'the Down key moves the selection')
key('end', 0.8)
d = until(lambda d: d.get('sel') == 6)
key('home', 0.8)
d2 = until(lambda d: d.get('sel') == 0)
result(d.get('sel') == 6 and d2.get('sel') == 0, 'End and Home go to the last and first app')
key('end', 0.8)
p4 = mark()
key('ret', 1.0)
result(fakes_said(r'launch: launch terminal', p4, 10) is not None, 'Enter starts the selected app: vinit gets "launch terminal"')
d = until(lambda d: d.get('home_open') == 0)
result(d.get('home_open') == 0, 'and the menu closes')

d = open_home()
key('z', 0.8)
key('z', 0.8)
d = until(lambda d: d.get('query') == 'zz')
result(d.get('n') == 0 and d['rows'] == 1, 'a search without result shows one row ("No apps found")')
time.sleep(0.8)
img = shot('home-none')
hy1 = home_geom(1)[1]
result(ink(img, hx + 29, hy1 + 69, hx + 200, hy1 + 109, C_MENU) >= 30 * S, 'the empty row says "No apps found" (%d pixels of text)' % ink(img, hx + 29, hy1 + 69, hx + 200, hy1 + 109, C_MENU))
key('esc', 1.0)
d = until(lambda d: d.get('home_open') == 0)
result(d.get('home_open') == 0, 'Esc closes the menu')
d = open_home()
result(d.get('query') == '', 'the search starts empty each time the menu opens (%r)' % (d.get('query'),))
mc.cmd('sendkey meta_l')
d = until(lambda d: d.get('home_open') == 0)
result(d.get('home_open') == 0, 'the Windows key again closes it')

fi0 = dump()['items'][0]
goto(cx(fi0), cy(fi0))
hold(True)                                   # the pill acts the moment the button is pressed (maintainer, 2026-10-18)
d = until(lambda d: d.get('home_open') == 1)
result(d.get('home_open') == 1, 'the home button opens the menu on press, before the button is let go')
hold(False)
time.sleep(0.5)
result(dump().get('home_open') == 1, 'and letting go does nothing more (the menu stays open)')
time.sleep(1)
goto(200, 200)
img = shot('home-lit')
result(has(img, cx(fi0), fi0['y'] + 3, 0x1f3a5f, 6), 'the home button is lit while the menu is open')
click(cx(fi0), cy(fi0))
d = until(lambda d: d.get('home_open') == 0)
result(d.get('home_open') == 0, 'the home button closes it again')

d = open_home()
hx, hy, hh = home_geom(7)
p4 = mark()
click(hx + 100, row_y(hy, 5) + 20)
result(fakes_said(r'launch: launch settings', p4, 10) is not None, 'clicking a row starts that app (Settings)')
d = until(lambda d: d.get('home_open') == 0)
result(d.get('home_open') == 0, 'and closes the menu')

d = open_home()
click(200, 200)
d = until(lambda d: d.get('home_open') == 0)
result(d.get('home_open') == 0, 'a click outside the shell closes the menu')

d = open_home()
key('b', 0.8)
key('r', 0.8)
key('o', 0.8)
p4 = mark()
key('ret', 1.0)
result(fakes_said(r'launch: launch broken', p4, 10) is not None, 'Enter on "Broken app" asks vinit to start it')
d = until(lambda d: d.get('ncards', 0) >= 1)
result(d.get('ncards') == 1 and 'Broken app' in d['cards'][0]['title'], 'vinit says no: a card "%s" appears' % (d['cards'][0]['title'] if d.get('cards') else None))
time.sleep(1)
goto(200, 200)
time.sleep(0.5)
img = shot('card-error')
c0 = d['cards'][0]
cxl = LW - 12 - 300
result(c0['x'] == cxl and c0['y'] == 12 and has(img, cxl + 150, c0['y'] + 4, C_PILL, 4) and has(img, cxl, c0['y'] + c0['h'] // 2, COL_BORDER, 30),
       'the card is 300 wide at the top right, 12 from the edges: %s' % ((c0['x'], c0['y'], c0['h']),))
# close it with its x
click(cxl + 300 - 1 - 12 - 12, c0['y'] + 15 + 12)
d = until(lambda d: d.get('ncards') == 0)
result(d.get('ncards') == 0, 'the x on the card closes it')


# ---- right-click menu on an app in the pill; pinning ---------------------------------------------------------------------
def ctx_click(d, idx):
    """Click the idx-th row (counting separators) of the open right-click menu."""
    if 'ctxrect' not in d:
        return
    x, y, w, h = d['ctxrect']
    yy = y + 1 + 6
    for i, label in enumerate(d['ctx']):
        hgt = 9 if label == '-' else 34
        if i == idx:
            click(x + 100, yy + hgt // 2)
            return
        yy += hgt


d = dump()
fi, br = item_of(d, 'files'), item_of(d, 'browser')
rclick(cx(fi), cy(fi))
d = until(lambda d: d.get('ctx_open') == 1)
want = ['Files A', 'Files B', '-', 'New window', 'Pin to bar', '-', 'Close window']
result(d.get('ctx_open') == 1 and d['ctx'] == want, 'right-click on an app with two windows: both windows, New window, Pin to bar, Close window: %s' % (d['ctx'],))
x, y, w, h = d.get('ctxrect', (0, 0, 0, 0))
result(w == 224 and h == 5 * 34 + 2 * 9 + 14, 'the menu is 224 wide and %d high (5 rows of 34, 2 separators, padding): %s' % (5 * 34 + 2 * 9 + 14, (w, h)))
result(y + h == LH - 80 and abs((x + w // 2) - cx(fi)) <= 1, 'the menu sits 12 above the pill and is centred on the app: %s' % ((x, y, w, h),))
time.sleep(1)
img = shot('ctx-pill')
result(has(img, x + 100, y + 3, C_MENU, 3) and has(img, x, y + h // 2, COL_BORDER, 30) and bright_in(img, x + 12, y + 7, x + 200, y + 7 + 34) >= 20 * S,
       'the menu is drawn (#181a20, border, the window titles as text)')
ctx_click(d, 0)
d = until(lambda d: d.get('ctx_open') == 0)
act = [w for w in d['wins'] if w['flags'] & 2]
result(d.get('ctx_open') == 0 and len(act) == 1 and act[0]['title'] == 'Files A', 'clicking a window in the list brings that window to the front: %s' % ([(w['title'], w['flags']) for w in d['wins']],))
rclick(cx(fi), cy(fi))
d = until(lambda d: d.get('ctx_open') == 1)
p5 = mark()
ctx_click(d, 3)
result(fakes_said(r'launch: launch files', p5, 10) is not None, '"New window" asks vinit to start the app again ("launch files")')
rclick(cx(fi), cy(fi))
d = until(lambda d: d.get('ctx_open') == 1)
ctx_click(d, 4)
d = until(lambda d: d['pinned'] == ['files'])
result(d['pinned'] == ['files'], 'Pin to bar pins the app: %s' % (d['pinned'],))
guest('echo "PINFILE<<"; cat /tmp/state/pinned; echo ">>PINFILE"')
mt = wait_re(r'PINFILE<<\s*([^>]*)>>PINFILE', 0, 10)
result(mt is not None and mt.group(1).split() == ['files'], 'the pin is saved in the state folder: %s' % (mt.group(1).split() if mt else None))
fi, br = item_of(d, 'files'), item_of(d, 'browser')
result([i['kind'] for i in d['items']] == [0, 1, 2, 1, 2] and fi['pinned'] == 1 and br['pinned'] == 0 and d['mid'][2] == 18 + 40 + 9 + 40 + 9 + 40 + 16,
       'the pinned app moves into its own group, a divider before the other open apps (pill %d wide)' % d['mid'][2])
rclick(cx(fi), cy(fi))
d = until(lambda d: d.get('ctx_open') == 1)
result('Unpin from bar' in d['ctx'] and 'Pin to bar' not in d['ctx'], 'the menu of a pinned app offers Unpin from bar')
key('esc', 1.0)
d = until(lambda d: d.get('ctx_open') == 0)
result(d.get('ctx_open') == 0, 'Esc closes the menu')

rclick(cx(br), cy(br))
d = until(lambda d: d.get('ctx_open') == 1)
result(d['ctx'] == ['New window', 'Pin to bar', '-', 'Close window'], 'the menu of an app with one window has no window list: %s' % (d['ctx'],))
p5 = mark()
ctx_click(d, 3)
result(wait_re(r'CLIENT BR: close requested', p5, 15) is not None, 'Close window asks the window to close (as the title bar button does)')
d = until(lambda d: item_of(d, 'browser') is None)
result(item_of(d, 'browser') is None and [i['kind'] for i in d['items']] == [0, 1, 2], 'the closed app leaves the pill')

rclick(cx(item_of(d, 'files')), cy(item_of(d, 'files')))
d = until(lambda d: d.get('ctx_open') == 1)
click(200, 200)
d = until(lambda d: d.get('ctx_open') == 0)
result(d.get('ctx_open') == 0, 'a click outside the shell closes the menu')
rclick(cx(item_of(d, 'files')), cy(item_of(d, 'files')))
d = until(lambda d: d.get('ctx_open') == 1)
h0 = d['items'][0]
click(cx(h0), cy(h0))
d = until(lambda d: d.get('ctx_open') == 0)
time.sleep(1)
d = dump()
result(d.get('ctx_open') == 0 and d.get('home_open') == 0, 'a click on something else of the shell only closes the menu (the click is not passed on)')

# the menu of a row of the home menu
d = open_home()
hx, hy, hh = home_geom(7)
st = rclick(hx + 100, row_y(hy, 6) + 20)
d = until(lambda d: d.get('ctx_open') == 1)
result(d['ctx'] == ['Pin to bar'], 'right-click on a row of the home menu offers Pin to bar: %s' % (d['ctx'],))
x, y, w, h = d['ctxrect']
# goto() leaves the pointer within 2 px of the target, so the menu is compared with where the pointer really was
result(abs(x - st['px']) <= 1 and abs(y - st['py']) <= 1, 'it opens at the pointer: menu %s, pointer (%d, %d)' % ((x, y), st['px'], st['py']))
key('esc', 1.0)
d = until(lambda d: d.get('ctx_open') == 0)
result(d.get('ctx_open') == 0 and d.get('home_open') == 1, 'Esc closes only the small menu; the home menu stays')
key('x', 0.8)
d = until(lambda d: d.get('query') == 'x')
result(d.get('query') == 'x', 'and typing goes on in the home menu')
key('backspace', 0.8)
rclick(hx + 100, row_y(hy, 6) + 20)
d = until(lambda d: d.get('ctx_open') == 1)
ctx_click(d, 0)
d = until(lambda d: 'terminal' in d['pinned'])
result(d['pinned'] == ['files', 'terminal'] and d.get('home_open') == 1, 'pinning from the home menu works and leaves it open: %s' % (d['pinned'],))
close_all()

# the power buttons
for i, (label, word) in enumerate((('Lock', 'lock'), ('Sleep', 'sleep'), ('Restart', 'reboot'), ('Shut down', 'poweroff'))):
    d = open_home()
    hx, hy, hh = home_geom(7)
    p5 = mark()
    click(hx + 17 + int(i * 83.5) + 37, hy + 69 + 280 + 12 + 1 + 12 + 28)
    result(fakes_said(r'power: %s$' % word, p5, 10) is not None, 'the %s button sends "%s" to vpower' % (label, word))
    d = until(lambda d: d.get('home_open') == 0)
    result(d.get('home_open') == 0, 'and closes the menu')

# ---- the quick panel ----------------------------------------------------------------------------------------------------------
d = dump()
rx, ry, rw, rh = d['right']
gx = rx + 9 + 40
goto(gx, ry + 28)
hold(True)                                   # the status group also acts on press
d = until(lambda d: d.get('quick_open') == 1)
result(d.get('quick_open') == 1, 'the status group opens the quick panel on press, before the button is let go')
hold(False)
time.sleep(0.5)
result(dump().get('quick_open') == 1, 'and letting go does nothing more (the panel stays open)')
QX, QY = LW - 12 - 360, LH - 80 - 346             # (2026-12-10) 40 taller: the keyboard light row under the brightness
result(d.get('quickrect') == (QX, QY, 360, 346), 'clicking the status group opens the quick panel: 360x346, right 12, bottom 80 above the edge: %s' % (d.get('quickrect'),))
goto(200, 200)
time.sleep(1.2)
img = shot('quick-open')
result(has(img, QX + 100, QY + 8, C_MENU, 3) and has(img, QX, QY + 100, COL_BORDER, 30), 'the panel has the #181a20 fill and the border')
result(has(img, QX + 27, QY + 95, 0x1f3a5f, 4) and has(img, QX + 140, QY + 95, C_TILE, 4) and has(img, QX + 250, QY + 95, C_TILE_OFF, 4),
       'Wi-Fi is lit (connected), Flight mode is off, Bluetooth is dimmed (#1f3a5f, #22252d, #1a1c21)')
result(has(img, QX + 47 + 60, QY + 229, 0x4a7ac4, 8) and has(img, QX + 47 + 200, QY + 229, COL_BORDER, 8), 'the brightness slider is half full (8 of 16 steps)')
result(has(img, QX + 47 + 60, QY + 269, COL_BORDER, 8), 'the keyboard light slider has no fill (the fake vpower has no keyboard light)')
result(has(img, QX + 47 + 60, QY + 309, 0x4a7ac4, 8) and has(img, QX + 47 + 200, QY + 309, COL_BORDER, 8), 'the volume slider is at 40')
result(ink(img, QX + 17 + 298, QY + 209, QX + 17 + 326, QY + 249, C_MENU) >= 5 * S and ink(img, QX + 17 + 298, QY + 289, QX + 17 + 326, QY + 329, C_MENU) >= 5 * S, 'the values (50 and 40) are written at the right')
result(ink(img, QX + 29, QY + 55, QX + 100, QY + 87, 0x1f3a5f) >= 30 * S, 'the Wi-Fi tile says Wi-Fi and the network name')
result(has(img, rx + 9 + 60, ry + 10, 0x1f3a5f, 6), 'the status group is lit while the panel is open')

p6 = mark()
click(QX + 17 + 50, QY + 17 + 40)
result(fakes_said(r'power: wifi off$', p6, 10) is not None, 'the Wi-Fi tile sends "wifi off"')
fake('push wifi off -')
d = until(lambda d: d.get('wifi') == 'off')
result(d.get('wifi') == 'off', 'vpower says Wi-Fi is off and the shell shows it')
p6 = mark()
click(QX + 17 + 50, QY + 17 + 40)
result(fakes_said(r'power: wifi on$', p6, 10) is not None, 'clicking again sends "wifi on"')
fake('push wifi connected Home-5G')
p6 = mark()
click(QX + 178, QY + 57)
result(fakes_said(r'power: airplane 1$', p6, 10) is not None, 'the Flight mode tile sends "airplane 1"')
fake('push airplane 1')
d = until(lambda d: d.get('airplane') == 1)
result(d.get('airplane') == 1, 'vpower says flight mode is on and the shell shows it')
p6 = mark()
click(QX + 250, QY + 57)
time.sleep(1.5)
result(count(r'FAKE power: ', p6) == 0, 'the Bluetooth tile does nothing')
img = shot('quick-saver-off')
result(has(img, QX + 17 + 10, QY + 17 + 92 + 40, C_TILE, 4) and ink(img, QX + 17 + 12, QY + 17 + 92 + 10, QX + 17 + 40, QY + 17 + 92 + 40, C_TILE) >= 8 * S,
       'the second row has the Saver tile, off (#22252d) with its battery icon, and nothing else')
p6 = mark()
click(QX + 17 + 50, QY + 17 + 92 + 40)
result(fakes_said(r'power: powersaver 1$', p6, 10) is not None, 'the Saver tile sends "powersaver 1"')
fake('push powersaver 1')
d = until(lambda d: d.get('saver') == 1)
result(d.get('saver') == 1, 'vpower says Power Saver is on and the shell shows it')
goto(200, 200)
time.sleep(1)
img = shot('quick-saver-on')
result(has(img, QX + 17 + 10, QY + 17 + 92 + 40, 0x1f3a5f, 4), 'the Saver tile is lit (#1f3a5f) when it is on')
p6 = mark()
click(QX + 17 + 50, QY + 17 + 92 + 40)
result(fakes_said(r'power: powersaver 0$', p6, 10) is not None, 'clicking again sends "powersaver 0"')
fake('push powersaver 0')
p6 = mark()
click(QX + 178, QY + 17 + 92 + 40)
result(fakes_said(r'power: mic 1$', p6, 10) is not None, 'the Mic tile sends "mic 1"')
fake('push mic 1')
d = until(lambda d: d.get('mic') == 1)
result(d.get('mic') == 1, 'vpower says the microphone is on and the shell shows it')
goto(200, 200)
time.sleep(1)
img = shot('quick-mic-on')
result(has(img, QX + 128 + 10, QY + 17 + 92 + 40, 0x1f3a5f, 4), 'the Mic tile is lit (#1f3a5f) when the microphone is on')
p6 = mark()
click(QX + 178, QY + 17 + 92 + 40)
result(fakes_said(r'power: mic 0$', p6, 10) is not None, 'clicking again sends "mic 0"')
fake('push mic 0')
p6 = mark()
click(QX + 250, QY + 17 + 92 + 40)
time.sleep(1.5)
result(count(r'FAKE power: ', p6) == 0, 'the empty place in the second row does nothing')
p6 = mark()
click(QX + 47 + 192, QY + 209 + 20)
mt = fakes_said(r'power: brightness (\d+)$', p6, 10)
result(mt is not None and abs(int(mt.group(1)) - 12) <= 1, 'a click on the brightness slider at 75%% sends the step: %s' % (mt.group(0) if mt else None))
p6 = mark()
drag(QX + 47 + 64, QY + 209 + 20, QX + 47 + 300, QY + 209 + 20)
time.sleep(1)
steps = [int(v) for v in re.findall(r'FAKE power: brightness (\d+)', serial()[p6:])]
result(len(steps) >= 2 and steps[-1] == 16 and steps[0] <= 6, 'dragging the knob sends the steps on the way and ends at the maximum 16: %s' % (steps[:3] + ['...'] + steps[-2:],))
p6 = mark()
click(QX + 47 + 64, QY + 289 + 20)
mt = fakes_said(r'power: volume (\d+)$', p6, 10)
result(mt is not None and abs(int(mt.group(1)) - 25) <= 1, 'a click on the volume slider at 25%% sends "volume N": %s' % (mt.group(0) if mt else None))
p6 = mark()
click(QX + 17 + 9, QY + 289 + 20)
result(fakes_said(r'power: mute 1$', p6, 10) is not None, 'a click on the speaker icon sends "mute 1"')
fake('push volume 80 1')
d = until(lambda d: d.get('volume') == 80 and d.get('muted') == 1)
result(d.get('volume') == 80 and d.get('muted') == 1, 'vpower says: volume 80, muted')
goto(200, 200)
time.sleep(1)
img = shot('quick-muted')
result(has(img, QX + 47 + 60, QY + 269, COL_BORDER, 8), 'a muted volume slider shows empty')
key('esc', 1.0)
d = until(lambda d: d.get('quick_open') == 0)
result(d.get('quick_open') == 0, 'Esc closes the panel')
click(gx, ry + 28)
d = until(lambda d: d.get('quick_open') == 1)
click(200, 200)
d = until(lambda d: d.get('quick_open') == 0)
result(d.get('quick_open') == 0, 'a click outside the shell closes it too')
fake('push volume 40 0')
fake('push airplane 0')

# ---- the level bar -------------------------------------------------------------------------------------------------------------
guest('i=0; while [ $i -lt 14 ]; do echo "push osd Volume|55|100" > /tmp/pw.fifo; sleep 0.5; i=$((i+1)); done &')
d = until(lambda d: d.get('level') == 1)
result(d.get('level') == 1 and d['level_text'] == 'Volume' and (d['level_value'], d['level_max']) == (55, 100), 'vpower asks for the level bar: "Volume" 55 of 100: %s' % ((d.get('level_text'), d.get('level_value')),))
LXL = LW - 12 - 300
time.sleep(1)
img = shot('level-bar')
result(has(img, LXL + 150, 16, C_PILL, 4) and has(img, LXL, 12 + 28, COL_BORDER, 30) and has(img, LXL + 100, 12, COL_BORDER, 30), 'the level bar is 300 wide at the top right, 12 from the edges, same family as the pills')
result(has(img, LXL + 17 + 100, 12 + 42, 0x4a7ac4, 8) and has(img, LXL + 17 + 200, 12 + 42, COL_BORDER, 8), 'its track is filled to 55 percent')
result(ink(img, LXL + 17, 12 + 8, LXL + 17 + 200, 12 + 30, C_PILL) >= 40 * S and ink(img, LXL + 250, 12 + 8, LXL + 285, 12 + 30, C_PILL) >= 8 * S, 'icon, label and value are drawn')
d = until(lambda d: d.get('level') == 0, 30)
result(d.get('level') == 0, 'the level bar goes away about a second and a half after the last change')
fake('push osd Brightness|8|16')
d = until(lambda d: d.get('level') == 1)
result(d.get('level') == 1 and d['level_text'] == 'Brightness' and (d['level_value'], d['level_max']) == (8, 16), 'brightness shows as "Brightness" 8 of 16')
d = until(lambda d: d.get('level') == 0, 20)

# ---- notification cards ----------------------------------------------------------------------------------------------------------
def notify(text):
    guest('%s --notify "%s" > /dev/console 2>&1' % (VSH, text))
    time.sleep(1.2)


notify('battery|Battery low|12 percent left. Plug in the charger soon.')
notify('app|Card two|Short one')
notify('app|Card three|' + 'A much longer text that has to be broken over several lines because it cannot fit in a single line of the card. ' * 2)
notify('app|Card four|Fourth')
d = until(lambda d: d.get('ncards') == 4)
cs = d['cards']
result(d['ncards'] == 4 and [c['title'] for c in cs] == ['Card four', 'Card three', 'Card two', 'Battery low'] and all(c['shown'] for c in cs), 'four notifications make four cards, the newest on top: %s' % ([c['title'] for c in cs],))
result(cs[0]['y'] == 12 and all(cs[i + 1]['y'] == cs[i]['y'] + cs[i]['h'] + 8 for i in range(3)) and all(c['x'] == LXL for c in cs), 'cards are 8 apart, the first 12 from the top: %s' % ([c['y'] for c in cs],))
result(cs[1]['h'] > cs[0]['h'] and cs[1]['h'] == cs[0]['h'] + 32, 'a long text is wrapped to three lines (card %d high against %d for one line)' % (cs[1]['h'], cs[0]['h']))
time.sleep(1)
img = shot('cards-four')
result(all(has(img, LXL + 150, c['y'] + 4, C_PILL, 4) and has(img, LXL, c['y'] + c['h'] // 2, COL_BORDER, 30) for c in cs), 'every card is drawn with the pill fill and border')
result(all(ink(img, LXL + 49, c['y'] + 15, LXL + 250, c['y'] + 34, C_PILL) >= 20 * S for c in cs) and all(ink(img, LXL + 262, c['y'] + 15, LXL + 288, c['y'] + 40, C_PILL) >= 6 * S for c in cs), 'titles and the x of every card are drawn')
result(ink(img, LXL + 17, cs[3]['y'] + 15, LXL + 37, cs[3]['y'] + 35, C_PILL) >= 30 * S, 'the battery card shows the battery icon')
notify('app|Card five|Fifth')
d = until(lambda d: d.get('ncards') == 5)
cs = d['cards']
result(cs[0]['title'] == 'Card five' and cs[0]['shown'] and not cs[4]['shown'] and d['more'] == 1 and cs[1]['y'] == cs[0]['y'] + cs[0]['h'] + 8,
       'a fifth card shows only four: the oldest is folded into a "+ 1 more" bar')
moreY = cs[3]['y'] + cs[3]['h'] + 8
time.sleep(1)
img = shot('cards-more')
result(has(img, LXL + 20, moreY + 20, C_PILL, 4) and has(img, LXL, moreY + 20, COL_BORDER, 30) and has(img, LXL + 150, moreY + 39, COL_BORDER, 30) and ink(img, LXL + 120, moreY + 12, LXL + 180, moreY + 28, C_PILL) >= 15 * S,
       'the "+ 1 more" bar is 40 high under the cards, with its text')
click(LXL + 20, moreY + 20)
d = until(lambda d: d.get('expanded') == 1)
result(d.get('expanded') == 1 and all(c['shown'] for c in d['cards']) and d['more'] == 0, 'clicking the bar expands all five cards')
cs = d['cards']
click(LXL + 300 - 1 - 12 - 12, cs[0]['y'] + 15 + 12)
d = until(lambda d: d.get('ncards') == 4)
cs = d['cards']
result(d['ncards'] == 4 and cs[0]['title'] == 'Card four' and cs[0]['y'] == 12, 'the x closes only that card; the others move up (first one at y %d)' % cs[0]['y'])
for _ in range(4):
    d = dump()
    if not d['ncards']:
        break
    c0 = d['cards'][0]
    click(LXL + 300 - 1 - 12 - 12, c0['y'] + 15 + 12)
    time.sleep(0.8)
d = until(lambda d: d.get('ncards') == 0)
result(d.get('ncards') == 0, 'all cards can be closed with their x; nothing stays that was not closed')

# the level bar pushes the cards down and they come back up
notify('app|Card under|Under the level bar')
guest('i=0; while [ $i -lt 10 ]; do echo "push osd Volume|30|100" > /tmp/pw.fifo; sleep 0.5; i=$((i+1)); done &')
d = until(lambda d: d.get('level') == 1 and d['cards'][0]['y'] == 12 + 56 + 8)
result(d.get('level') == 1 and d['cards'][0]['y'] == 76, 'while the level bar is shown the cards sit under it (y %s)' % (d['cards'][0]['y'] if d.get('cards') else None))
d = until(lambda d: d.get('level') == 0 and d['cards'][0]['y'] == 12, 30)
result(d['cards'][0]['y'] == 12, 'and move back up when it goes away')
c0 = d['cards'][0]
click(LXL + 300 - 1 - 12 - 12, c0['y'] + 15 + 12)
d = until(lambda d: d.get('ncards') == 0)

# ---- full screen -------------------------------------------------------------------------------------------------------------------
start_app('FS', 'Full', 'settings', '3060c0', 400, 300)
d = until(lambda d: any(w['title'] == 'Full' and w['flags'] & 2 for w in d['wins']), 60)
time.sleep(1.5)
key('f', 2.0)
d = until(lambda d: d.get('fullscreen') == 1)
result(d.get('fullscreen') == 1 and d.get('hidden') == 1, 'a full-screen window hides the pills')
time.sleep(1)
img = shot('fullscreen')
result(has(img, LW // 2, LH - 40, 0x3060c0, 4) and has(img, rx + 20, ry + 28, 0x3060c0, 4), 'the screen shows only the window, no pill on it')
key('f', 2.0)
d = until(lambda d: d.get('fullscreen') == 0)
result(d.get('fullscreen') == 0 and d.get('hidden') == 0, 'when the window leaves full screen the pills are back')
time.sleep(1)
img = shot('fullscreen-back')
mx, my, mw, mh = d['mid']
result(has(img, mx, my + 28, COL_BORDER, 30) and has(img, mx + 4, my + 28, C_PILL, 4), 'and drawn again')
key('q', 1.5)

# ---- when things go wrong ----------------------------------------------------------------------------------------------------------
p7 = mark()
fake('drop')
result(fakes_said(r'power: connected', p7, 30) is not None, 'when vpower drops the shell, the shell connects again by itself')
d = until(lambda d: d.get('power') == 1 and d.get('volume') == 40)
result(d.get('power') == 1 and d.get('volume') == 40, 'and takes the new state (volume back to 40)')
fake('quit')
d = until(lambda d: d.get('power') == 0, 15)
result(d.get('power') == 0, 'when vpower is gone the shell knows')
click(gx, ry + 28)
d = until(lambda d: d.get('quick_open') == 1)
click(QX + 178, QY + 57)
click(QX + 47 + 100, QY + 209 + 20)
d = dump()
result(d is not None, 'clicks on the panel without vpower do nothing bad (the shell still answers)')
key('esc', 1.0)
guest('fakesrv power /tmp/pw.sock /tmp/pw.fifo > /dev/console 2>&1 &')
p7 = mark()
result(fakes_said(r'power: connected', p7, 30) is not None, 'a restarted vpower is found again within a few seconds')

p7 = mark()
guest('vshell --test --fonts /usr/share/fonts/inter --apps /usr/share/apps --state /tmp/state --run /tmp/vsrun2 --sys /tmp/sys --power /tmp/pw.sock --launch /tmp/vi.sock > /dev/console 2>&1; echo "SECOND EXIT=$?" > /dev/console')
mt = wait_re(r'SECOND EXIT=(\d+)', p7, 30)
result(mt is not None and mt.group(1) != '0', 'a second shell is refused and ends (exit %s)' % (mt.group(1) if mt else None))
d = dump()
result(d is not None and d['screen'] == (LW, LH, S), 'the first shell is not bothered by it')

p7 = mark()
guest('killall vshell; sleep 2; pidof vshell || echo "VSHELL GONE"')
result(wait_for('VSHELL GONE', 20, p7), 'SIGTERM ends the shell')
time.sleep(1)
img = shot('no-shell')
result(not has(img, mx + 4, my + 28, C_PILL, 3) and not has(img, mx, my + 28, COL_BORDER, 30), 'the pills went with the shell')

print('RESULT SUMMARY pass=%d fail=%d' % (res['pass'], res['fail']))
guest('quit')
time.sleep(5)
sys.exit(1 if res['fail'] else 0)
