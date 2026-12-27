#!/usr/bin/env python3
"""The shell never stands still for the battery. A laptop's controller takes a tenth of a second to answer (here: as long as this test
wants, a FIFO stands in for it). The real vshell in the headless compositor, natively.

Usage: python3 -I tests/shell/battery.py [WORK/plain] [VSHELL]     (built by tools/voidix/bhh.sh)
"""
import os, shutil, signal, subprocess, sys, tempfile, threading, time

B = sys.argv[1] if len(sys.argv) > 1 else os.environ.get('B', os.path.expanduser('~/vwork/plain'))
VSHELL = sys.argv[2] if len(sys.argv) > 2 else B + '/desktop/vshell/vshell'
T = tempfile.mkdtemp(prefix='shell-battery-')
bad = 0


def check(name, ok, detail=''):
    global bad
    bad |= not ok
    print(('PASS  ' if ok else 'FAIL  ') + name + ('' if ok else '   ' + str(detail)), flush=True)


bat = T + '/sys/class/power_supply/BAT1'
for d in (bat, T + '/sys/class/power_supply/ADP1', T + '/sock', T + '/run', T + '/state', T + '/look', T + '/apps'):
    os.makedirs(d)
open(bat + '/type', 'w').write('Battery\n')
open(T + '/sys/class/power_supply/ADP1/type', 'w').write('Mains\n')
open(bat + '/status', 'w').write('Discharging\n')
os.mkfifo(bat + '/capacity')
slow, percent, reads, stop = [0.0], [57], [0], [False]


def controller():
    while True:
        fd = os.open(bat + '/capacity', os.O_WRONLY)            # returns when somebody reads it
        if stop[0]: return
        reads[0] += 1
        time.sleep(slow[0])
        try: os.write(fd, b'%d\n' % percent[0])
        except OSError: pass
        os.close(fd)
        time.sleep(0.02)                                         # (the reader sees its end before the next one)


threading.Thread(target=controller, daemon=True).start()
open(T + '/script', 'w').write('14000 quit\n')
hh = subprocess.Popen([B + '/hh', T + '/sock', '/usr/share/fonts/inter', T + '/script', '1440', '900'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                      env=dict(os.environ, HH_LOOK=T + '/look'))
while not os.path.exists(T + '/sock/wayland-0'): time.sleep(0.01)
ENV = {'PATH': '/usr/bin', 'XDG_RUNTIME_DIR': T + '/sock', 'WAYLAND_DISPLAY': 'wayland-0'}


def start():
    t = time.time()
    p = subprocess.Popen([VSHELL, '--test', '--apps', T + '/apps', '--state', T + '/state', '--run', T + '/run', '--sys', T + '/sys', '--look', T + '/look',
                          '--power', T + '/none', '--launch', T + '/none'], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, env=ENV)
    for line in p.stdout:
        if 'ready' in line: break
    return p, time.time() - t


def ctl(cmd):
    t = time.time()
    r = subprocess.run([VSHELL, '--run', T + '/run', '--ctl', cmd], capture_output=True, text=True, timeout=8)
    return r.stdout, time.time() - t


def shown():
    return ctl('dump')[0].split('battery ', 1)[1].splitlines()[0]


try:
    sh, t = start()
    check('a quick controller: the battery is there from the first picture', shown() == '1 57%', shown())
    sh.kill(); sh.wait()
    slow[0] = 1.0
    sh, t = start()
    check('a controller that takes a second: the shell is ready all the same (%.2f s)' % t, t < 0.6, t)
    time.sleep(1.3)
    check('... and shows the battery when the answer comes', shown() == '1 57%', shown())
    percent[0] = 42
    n = reads[0]
    t0 = time.time()
    ctl('quick')
    out = ctl('dump')[0]
    t = time.time() - t0
    check('the quick panel opens at once while the battery is being read (%.2f s)' % t, 'quickrect' in out and t < 0.3 and '57%' in out, (t, out[-200:]))
    for _ in range(3): ctl('quick')                              # closed, opened, closed: asks again while the first reading runs
    time.sleep(2.6)
    check('... the new value follows', shown() == '1 42%', shown())
    check('asked again meanwhile: read once more, not every time', reads[0] - n == 2, reads[0] - n)
    check('no thread is left behind', len(os.listdir('/proc/%d/task' % sh.pid)) == 1, os.listdir('/proc/%d/task' % sh.pid))
    ctl('quick')
    time.sleep(0.2)
    t = time.time()
    sh.send_signal(signal.SIGTERM)
    sh.wait(5)
    check('told to end while the battery is being read: it ends at once', time.time() - t < 0.3, time.time() - t)
finally:
    sh.kill()
    hh.kill(); hh.wait()
    stop[0] = True
    shutil.rmtree(T, ignore_errors=True)
sys.exit(bad)
