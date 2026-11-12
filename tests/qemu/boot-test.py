#!/usr/bin/env python3
"""QEMU boot test for the milestone 5 image: boots the USB image under UEFI,
types passwords and commands like a person would, takes screenshots, powers
off, then decrypts the disk with our luks-tool and reads the saved logs.

Usage: python3 -I tests/qemu/boot-test.py IMAGE OUTDIR [--steps NAME]
  steps: normal (default)      wrong password, right password, commands, poweroff
         update                in-place update like maintainer: new boot file + package copied
                               to the boot partition (UPDATE_EFI, UPDATE_PKG), installed
                               with vx from inside Voidix, then a restart into version 2
                               (UPDATE_PKG empty: boot file only, one boot, no install)
         rollback              versions: vx remove makes version 2, Shift+Enter boots the
                               previous one, a broken version 3 fails twice and the third
                               start goes back automatically (use a cheap-Argon2 image)
"""
import os, shutil, socket, subprocess, sys, time

QEMU = os.environ.get('QEMU', '/home/claude/build/qemu/qemu-11.1.2/build/qemu-system-x86_64')
LT = os.environ.get('LUKS_TOOL', '/home/claude/build/bin/luks-tool')
IMG, OUT = sys.argv[1], sys.argv[2]
STEPS = sys.argv[sys.argv.index('--steps') + 1] if '--steps' in sys.argv else 'normal'
os.makedirs(OUT, exist_ok=True)
# Socket paths are limited to 108 bytes, so keep it short.
MON = '/tmp/claude-0/qmon-%d.sock' % os.getpid()
log = open(OUT + '/steps.log', 'a')


def say(msg):
    line = time.strftime('%H:%M:%S ') + msg
    print(line, flush=True)
    log.write(line + '\n')
    log.flush()


class Monitor:
    def __init__(self, path):
        err = None
        for _ in range(150):
            self.s = socket.socket(socket.AF_UNIX)
            try:
                self.s.connect(path)
                err = None
                break
            except OSError as e:
                err = e
                self.s.close()
                time.sleep(0.2)
        if err:
            raise RuntimeError('cannot reach the QEMU monitor: %s' % err)
        self.s.settimeout(5)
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


# QEMU key names for a UK keyboard (vterm uses the UK layout).
KEYS = {' ': 'spc', '\n': 'ret', '-': 'minus', ';': 'semicolon', '.': 'dot', '/': 'slash', '=': 'equal',
        ',': 'comma', "'": 'apostrophe', '|': 'shift-less', '"': 'shift-2', '*': 'shift-8', '>': 'shift-dot',
        '<': 'shift-comma', '&': 'shift-7', '$': 'shift-4', '#': 'backslash', '~': 'shift-backslash',
        ':': 'shift-semicolon', '(': 'shift-9', ')': 'shift-0'}


def type_text(m, text):
    for ch in text:
        if ch.isupper():
            k = 'shift-' + ch.lower()
        elif ch == '_':
            k = 'shift-minus'
        else:
            k = KEYS.get(ch, ch)
        m.cmd('sendkey ' + k)
        time.sleep(0.04)


def shot(m, name):
    ppm = OUT + '/' + name + '.ppm'
    m.cmd('screendump ' + ppm)
    time.sleep(0.5)
    try:
        from PIL import Image
        im = Image.open(ppm)
        im.save(OUT + '/' + name + '.png')
        os.unlink(ppm)
        return im
    except Exception as e:
        say('screenshot failed: %s' % e)
        return None


def wait_change(m, name, before, timeout):
    """Take screenshots until the screen differs from `before` (a PIL image)."""
    from PIL import ImageChops
    end = time.time() + timeout
    while time.time() < end:
        time.sleep(3)
        im = shot(m, name)
        if im is not None and before is not None and ImageChops.difference(im.convert('RGB'), before.convert('RGB')).getbbox():
            return im
    return shot(m, name)


def boot():
    stick = OUT + '/stick.img'
    if not os.path.exists(stick):
        subprocess.run(['cp', '--sparse=always', IMG, stick], check=True)
    shutil.copy('/usr/share/OVMF/OVMF_VARS_4M.fd', OUT + '/vars.fd')
    if os.path.exists(MON):
        os.unlink(MON)
    q = subprocess.Popen([QEMU, '-machine', 'q35', '-cpu', 'max', '-smp', '4', '-m', '3072',
                          '-drive', 'if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd',
                          '-drive', 'if=pflash,format=raw,file=' + OUT + '/vars.fd',
                          '-device', 'qemu-xhci,id=xhci',
                          '-drive', 'if=none,id=stick,format=raw,file=' + stick,
                          '-device', 'usb-storage,bus=xhci.0,drive=stick,bootindex=1',
                          '-device', 'usb-kbd,bus=xhci.0',
                          '-device', 'usb-mouse,bus=xhci.0',
                          '-display', 'none', '-monitor', 'unix:' + MON + ',server,nowait', '-no-reboot'],
                         stdout=open(OUT + '/qemu.log', 'a'), stderr=subprocess.STDOUT)
    return q, Monitor(MON)


def wait_exit(q, timeout):
    try:
        q.wait(timeout)
        return True
    except subprocess.TimeoutExpired:
        q.kill()
        return False


def unlock_and_type(m, q, password, shift=False, prefix=''):
    blank = shot(m, prefix + '0-start')
    say('waiting for the password screen')
    time.sleep(40)                         # UEFI + kernel boot under emulation
    pw = shot(m, prefix + '1-password-screen')
    type_text(m, password)
    time.sleep(1)
    shot(m, prefix + '2-dots')
    m.cmd('sendkey shift-ret' if shift else 'sendkey ret')
    say('password sent; unlocking (Argon2 1 GiB under emulation is slow)')
    im = None
    for i in range(60):                    # up to 6 minutes
        time.sleep(6)
        im = shot(m, prefix + '3-after-password')
        if im is not None and pw is not None:
            # The terminal has text in the top-left corner; the password screen does not.
            box = im.convert('L').crop((0, 0, 400, 40)).getextrema()
            if box[1] > 120:
                break
    return im


def run_commands(m, prefix, lines):
    for i, line in enumerate(lines):
        type_text(m, line + '\n')
        time.sleep(4)
    time.sleep(3)
    shot(m, prefix + '4-terminal')


def read_logs(tag):
    """Decrypt the stick's system partition and pull out logs and boot state."""
    stick = OUT + '/stick.img'
    part = OUT + '/part.img'
    plain = OUT + '/plain.img'
    # partition 2 starts at 513 MiB and runs to 1 MiB before the end
    size = os.path.getsize(stick)
    subprocess.run(['dd', 'if=' + stick, 'of=' + part, 'bs=1M', 'skip=513', 'count=%d' % (size // 1048576 - 514),
                    'conv=sparse', 'status=none'], check=True)
    r = subprocess.run([LT, 'decrypt', part, plain], input=b'voidix', capture_output=True)
    if r.returncode:
        say('decrypt failed: ' + r.stderr.decode())
        return
    for src, dst in [('/var/log/voidix/current.log', 'current.log'), ('/var/log/voidix/previous.log', 'previous.log'),
                     ('/var/lib/vx/boot', 'boot-state'), ('/var/log/voidix/checks.txt', 'checks.txt')]:
        out = subprocess.run(['debugfs', '-R', 'cat ' + src, plain], capture_output=True).stdout
        open(OUT + '/' + tag + '-' + dst, 'wb').write(out)
    fsck = subprocess.run(['e2fsck', '-fn', plain], capture_output=True, text=True)
    open(OUT + '/' + tag + '-fsck.txt', 'w').write(fsck.stdout + fsck.stderr)
    say('e2fsck after shutdown: exit %d' % fsck.returncode)
    os.unlink(part)
    os.unlink(plain)


if STEPS == 'normal':
    q, m = boot()
    say('booting (normal test)')
    time.sleep(40)
    shot(m, '1-password-screen')
    type_text(m, 'wrong')
    time.sleep(1)
    shot(m, '2-dots')
    m.cmd('sendkey ret')
    say('wrong password sent')
    time.sleep(90)
    shot(m, '2b-after-wrong-password')
    m.cmd('sendkey caps_lock')
    time.sleep(1)
    shot(m, '2c-caps-lock')
    m.cmd('sendkey caps_lock')
    type_text(m, 'voidix')
    m.cmd('sendkey ret')
    say('right password sent')
    for i in range(60):
        time.sleep(6)
        im = shot(m, '3-after-password')
        if im is not None and im.convert('L').crop((0, 0, 400, 40)).getextrema()[1] > 120:
            break
    say('terminal visible')
    time.sleep(12)                          # let vinit confirm the boot (10 s)
    run_commands(m, '', ['uname -r; date; hostname', 'vinit status', 'vx gen list; vx list | wc -l',
                         'cat /proc/cmdline', 'mount | grep -E "usr|sysroot| / "', 'ls /home'])
    type_text(m, 'nano /tmp/hello.txt\n')
    time.sleep(4)
    type_text(m, 'Typed in nano on Voidix')
    time.sleep(2)
    shot(m, '5-nano')
    m.cmd('sendkey ctrl-x')
    time.sleep(1)
    m.cmd('sendkey n')
    time.sleep(2)
    type_text(m, 'poweroff\n')
    say('poweroff sent: %s' % ('stopped' if wait_exit(q, 120) else 'did NOT stop (killed)'))
    read_logs('normal')
elif STEPS == 'rollback':
    def has_text(im):
        return im is not None and im.convert('L').crop((0, 0, 400, 40)).getextrema()[1] > 120

    def start(tag, shift=False, expect_terminal=True):
        q, m = boot()
        say('%s: booting' % tag)
        time.sleep(40)
        shot(m, tag + '-1-password')
        type_text(m, 'voidix')
        m.cmd('sendkey shift-ret' if shift else 'sendkey ret')
        say('%s: password sent%s' % (tag, ' with Shift+Enter' if shift else ''))
        im = None
        for i in range(40):
            time.sleep(5)
            im = shot(m, tag + '-2-after-password')
            if has_text(im):
                break
        say('%s: %s' % (tag, 'screen has text' if has_text(im) else 'no text on screen'))
        return q, m

    def stop(q, m, tag):
        type_text(m, 'poweroff\n')
        say('%s: poweroff %s' % (tag, 'ok' if wait_exit(q, 120) else 'FAILED (killed)'))
        read_logs(tag)

    q, m = start('A')
    time.sleep(12)
    run_commands(m, 'A-', ['vx remove nano', 'vx gen list'])
    stop(q, m, 'A')

    q, m = start('B', shift=True)
    time.sleep(12)
    run_commands(m, 'B-', ['vx gen list; ls /usr/bin/nano', 'vx remove --nodeps voidix-core', 'vx gen list'])
    stop(q, m, 'B')

    for tag in ('C', 'D'):
        q, m = start(tag)
        time.sleep(20)
        shot(m, tag + '-3-failed-start')
        q.kill()
        q.wait()
        say('%s: stopped (broken version)' % tag)
        read_logs(tag)

    q, m = start('E')
    time.sleep(12)
    run_commands(m, 'E-', ['vx gen list; cat /var/lib/vx/boot', 'ls /usr/bin/nano'])
    stop(q, m, 'E')

elif STEPS == 'update':
    # UPDATE_PKG: one package, or several separated by ':'. Empty = a new boot file only
    # (no install, no first restart): the stick is copied, the boot file replaced, one boot.
    efi, pkgs = os.environ['UPDATE_EFI'], [p for p in os.environ.get('UPDATE_PKG', '').split(':') if p]
    stick = OUT + '/stick.img'
    subprocess.run(['cp', '--sparse=always', IMG, stick], check=True)
    # What maintainer does in Arch: new boot file and the packages onto the boot partition.
    subprocess.run(['mcopy', '-o', '-i', stick + '@@1M', efi, '::/EFI/BOOT/BOOTX64.EFI'], check=True)
    for pkg in pkgs:
        subprocess.run(['mcopy', '-o', '-i', stick + '@@1M', pkg, '::/' + os.path.basename(pkg)], check=True)

    def has_text(im):
        return im is not None and im.convert('L').crop((0, 0, 400, 40)).getextrema()[1] > 120

    def start(tag):
        q, m = boot()
        say('%s: booting' % tag)
        time.sleep(40)
        shot(m, tag + '-1-password')
        type_text(m, 'voidix')
        m.cmd('sendkey ret')
        for i in range(60):
            time.sleep(6)
            im = shot(m, tag + '-2-after-password')
            if has_text(im):
                break
        say('%s: terminal %s' % (tag, 'visible' if has_text(im) else 'NOT visible'))
        time.sleep(12)
        return q, m

    if pkgs:
        q, m = start('U1')
        type_text(m, 'mount /dev/sda1 /boot\n')
        time.sleep(4)
        type_text(m, os.environ.get('UPDATE_INSTALL_PREFIX', '') + 'vx install ' + ' '.join('/boot/' + os.path.basename(p) for p in pkgs) + '; echo INSTALL-DONE\n')
        time.sleep(int(os.environ.get('UPDATE_INSTALL_WAIT', '45')))   # many packages: give vx time before typing on
        type_text(m, 'umount /boot\n')
        time.sleep(4)
        type_text(m, 'vx gen list\n')
        time.sleep(6)
        shot(m, 'U1-4-terminal')
        type_text(m, 'reboot\n')
        say('U1: reboot %s' % ('ok' if wait_exit(q, 120) else 'FAILED (killed)'))
    q, m = start('U2')
    run_commands(m, 'U2-', ['vx gen list; vx list | grep voidix-core', 'vinit status',
                            'wifi status; tail -4 /etc/passwd', 'ls -ld /var/lib/voidix/wifi /run/vwifi; ls -l /dev/rtc0']
                 + os.environ.get('UPDATE_CHECKS', '').split(';;') * bool(os.environ.get('UPDATE_CHECKS')))
    if os.environ.get('UPDATE_LOCK'):
        # Lock screen without the lid: vpower locks on SIGUSR1 (root only).
        type_text(m, 'sleep 1; kill -USR1 $(pgrep vpower)\n')
        time.sleep(5)
        locked = shot(m, 'U2-5-locked')
        say('lock screen: %s' % ('shown (no terminal text)' if not has_text(locked) else 'NOT shown'))
        type_text(m, 'echo typed-while-locked')       # must not reach the shell
        time.sleep(1)
        shot(m, 'U2-5b-locked-dots')
        m.cmd('sendkey esc')                           # clears what was typed
        time.sleep(1)
        type_text(m, 'wrong')
        m.cmd('sendkey ret')
        time.sleep(25)                                 # the check takes a few seconds under emulation
        wrong = shot(m, 'U2-6-wrong-password')
        say('after a wrong password: %s' % ('still locked' if not has_text(wrong) else 'UNLOCKED (bad)'))
        m.cmd('sendkey volumeup')
        time.sleep(0.4)
        shot(m, 'U2-6b-level-bar-while-locked')
        time.sleep(2)
        type_text(m, 'voidix')
        m.cmd('sendkey ret')
        for i in range(30):
            time.sleep(4)
            back = shot(m, 'U2-7-after-unlock')
            if has_text(back):
                break
        say('after the right password: terminal %s' % ('back' if has_text(back) else 'NOT back'))
        run_commands(m, 'U2b-', ['vinit status', 'echo shell still works'])
        m.cmd('sendkey volumedown')
        time.sleep(0.4)
        shot(m, 'U2b-5-level-bar')
    if os.environ.get('UPDATE_HANDOVER'):
        # Milestone 7 step 7: the real services. vinit starts vcomp and vshell, vpower hands the screen over:
        # rescue terminal by hand, Windows+L, a crash (countdown, restart), a key during the countdown, three
        # crashes in a minute, a frozen desktop. What is on the screen is told from pixels.
        def near(c, t, d=8):
            return all(abs(a - b) <= d for a, b in zip(c, t))

        def count(im, colour, bx):
            rgb = im.convert('RGB')
            return sum(1 for x in range(bx[0], bx[2], 3) for y in range(bx[1], bx[3], 3) if near(rgb.getpixel((x, y)), colour, 3))

        def kind(im):
            """banner (the bar of the rescue terminal), desk (the pill), term (text), blank (lock screen or nothing)."""
            if im is None:
                return 'none'
            W, H = im.size
            rgb = im.convert('RGB')
            if near(rgb.getpixel((5, 5)), (0x3a, 0x2a, 0x1a), 6) and near(rgb.getpixel((5, 46)), (0xd0, 0x9a, 0x4a), 6):
                return 'banner'
            if count(im, (0x12, 0x14, 0x1a), (W // 2 - 120, H - 90, W // 2 + 120, H - 10)) > 100:
                return 'desk'
            return 'term' if has_text(im) else 'blank'

        def wait_kind(name, want, tries=20, step=2.0):
            got = None
            for i in range(tries):
                time.sleep(step)
                im = shot(m, name)
                got = kind(im)
                if got == want:
                    break
            say('handover: %s: wanted %s, saw %s%s' % (name, want, got, '' if got == want else '   <-- NOT AS EXPECTED'))
            return got == want

        run_commands(m, 'H0-', ['vinit status | grep -E "vcomp|vshell|vpower|vterm"; ls /etc/voidix; ls /usr/lib/voidix/services'])
        say('handover: before anything is started the screen is the terminal: %s' % kind(shot(m, 'H0-terminal')))
        type_text(m, 'vinit restart vcomp; vinit restart vshell\n')
        wait_kind('H1-desktop', 'desk', 25, 2)
        time.sleep(3)
        m.cmd('sendkey ctrl-alt-f2')
        wait_kind('H2-rescue-terminal', 'term', 10, 2)
        type_text(m, 'echo rescue-ok > /tmp/rescue.txt; vinit status | grep -E "vcomp|vshell"; cat /tmp/rescue.txt\n')
        time.sleep(4)
        say('handover: typing in the rescue terminal: %s' % ('terminal shows it' if kind(shot(m, 'H2b-rescue-typed')) == 'term' else 'NOT shown'))
        m.cmd('sendkey ctrl-alt-f1')
        wait_kind('H3-desktop-again', 'desk', 10, 2)
        # Windows+L: the lock screen (no terminal text, no pill), the right password brings the desktop back
        m.cmd('sendkey meta_l-l')
        wait_kind('H4-locked', 'blank', 10, 2)
        m.cmd('sendkey ctrl-alt-f2')                      # ignored while locked
        time.sleep(3)
        say('handover: Ctrl+Alt+F2 while locked is ignored: %s' % ('yes' if kind(shot(m, 'H4b-locked-f2')) == 'blank' else 'NO'))
        type_text(m, 'voidix')
        m.cmd('sendkey ret')
        wait_kind('H5-after-unlock', 'desk', 30, 3)
        # a crash with the desktop on the screen: a job in the terminal kills vcomp in a few seconds
        m.cmd('sendkey ctrl-alt-f2')
        wait_kind('H6a-rescue', 'term', 10, 2)
        type_text(m, '(sleep 10; kill -SEGV $(pgrep -x vcomp)) > /dev/null 2>&1 &\n')
        time.sleep(1)
        m.cmd('sendkey ctrl-alt-f1')
        wait_kind('H6b-desktop-before-crash', 'desk', 10, 2)
        seen = False
        for i in range(40):
            time.sleep(1)
            im = shot(m, 'H6c-crash')
            if kind(im) == 'banner':
                seen = True
                break
        say('handover: after the crash the rescue terminal shows the countdown bar: %s' % ('yes' if seen else 'NO'))
        wait_kind('H6d-restarted', 'desk', 25, 3)
        # a crash and a key during the countdown: the desktop stays away until started by hand
        m.cmd('sendkey ctrl-alt-f2')
        wait_kind('H7a-rescue', 'term', 10, 2)
        type_text(m, '(sleep 10; kill -9 $(pgrep -x vcomp)) > /dev/null 2>&1 &\n')
        time.sleep(1)
        m.cmd('sendkey ctrl-alt-f1')
        seen = False
        for i in range(40):
            time.sleep(1)
            im = shot(m, 'H7b-crash')
            if kind(im) == 'banner':
                seen = True
                break
        say('handover: second crash, countdown bar: %s' % ('yes' if seen else 'NO'))
        m.cmd('sendkey a')
        time.sleep(2)
        shot(m, 'H7c-after-key')
        time.sleep(14)
        stay = kind(shot(m, 'H7d-stays'))
        say('handover: a key during the countdown keeps the desktop away: %s' % ('yes (screen is %s)' % stay if stay in ('banner', 'term') else 'NO (screen is %s)' % stay))
        m.cmd('sendkey ret')
        type_text(m, 'vinit restart vcomp; vinit restart vshell\n')
        wait_kind('H7e-started-by-hand', 'desk', 25, 3)
        # three stops within a minute: the third is not restarted by itself
        m.cmd('sendkey ctrl-alt-f2')
        wait_kind('H8a-rescue', 'term', 10, 2)
        type_text(m, '(for i in 1 2 3; do until pgrep -x vcomp > /dev/null; do sleep 1; done; sleep 8; kill -9 $(pgrep -x vcomp); done) > /dev/null 2>&1 &\n')
        time.sleep(1)
        m.cmd('sendkey ctrl-alt-f1')
        seq = []
        for i in range(45):                               # about 90 seconds: three stops and what follows
            time.sleep(2)
            k = kind(shot(m, 'H8b-sequence'))
            if not seq or seq[-1] != k:
                seq.append(k)
        say('handover: what the screen showed over about 90 s (first to last): %s' % ' -> '.join(seq))
        last = kind(shot(m, 'H8c-stopped'))
        say('handover: after the third stop in a minute the screen stays the terminal (with the bar): %s' % last)
        time.sleep(20)
        say('handover: ... and 20 seconds later still: %s' % kind(shot(m, 'H8d-still-stopped')))
        m.cmd('sendkey ret')
        type_text(m, 'vinit status | grep -E "vcomp|vshell"; vinit restart vcomp\n')
        wait_kind('H8e-started-by-hand-again', 'desk', 25, 3)
        # a frozen desktop: Ctrl+Alt+F2 stops it after two seconds and the terminal appears
        m.cmd('sendkey ctrl-alt-f2')
        wait_kind('H9a-rescue', 'term', 10, 2)
        type_text(m, '(sleep 10; kill -STOP $(pgrep -x vcomp)) > /dev/null 2>&1 &\n')
        time.sleep(1)
        m.cmd('sendkey ctrl-alt-f1')
        wait_kind('H9b-desktop-before-freeze', 'desk', 10, 2)
        time.sleep(14)
        m.cmd('sendkey ctrl-alt-f2')
        seen = False
        for i in range(30):
            time.sleep(1)
            im = shot(m, 'H9c-frozen')
            if kind(im) in ('banner', 'term'):
                seen = True
                say('handover: the frozen desktop was replaced by the terminal after %d s (%s)' % (i + 1, kind(im)))
                break
        if not seen:
            say('handover: the frozen desktop was NOT replaced   <-- NOT AS EXPECTED')
        wait_kind('H9d-restarted', 'desk', 30, 3)
        m.cmd('sendkey ctrl-alt-f2')
        wait_kind('H10-rescue-final', 'term', 10, 2)
        run_commands(m, 'H10-', ['vinit status | grep -E "vcomp|vshell|vpower|vterm"'])
    if os.environ.get('UPDATE_TESTWIN'):
        # NOTE (2026-11-12): the test window is not part of voidix-desktop any more. This part needs it in the image: put it
        # there with tests/apps/install.sh ROOT BUILD (BUILD: a desktop build folder after `make test-progs`) before the image
        # is packed.
        # The test window of the laptop round (voidix-desktop 0.6): launched from the home menu like any app, two windows,
        # snapping, maximising, and the stuck one (marked, then ended by Alt+F4). The pictures are judged by eye as well.
        BLUE, RED = (0x2a, 0x5a, 0x8a), (0x7a, 0x2a, 0x2a)

        def paint(im, colour, d=10):
            rgb = im.convert('RGB')
            W, H = im.size
            return sum(1 for x in range(0, W, 4) for y in range(0, H, 4) if all(abs(a - b) <= d for a, b in zip(rgb.getpixel((x, y)), colour)))

        def launch(name, text):
            m.cmd('sendkey meta_l')
            time.sleep(1.5)
            type_text(m, text)
            time.sleep(1.0)
            shot(m, name + '-menu')
            m.cmd('sendkey ret')
            time.sleep(3.0)
            return shot(m, name)

        type_text(m, 'vinit restart vcomp; vinit restart vshell\n')
        time.sleep(16)
        shot(m, 'W0-desktop')
        one = paint(launch('W1-first-window', 'test'), BLUE)
        say('testwin: first window from the home menu: %d blue samples (want more than 100)' % one)
        # choosing an app that is already open and in front minimises it (the pill rule); choosing it again brings it back
        gone1 = paint(launch('W2-again-minimised', 'test'), BLUE)
        say('testwin: choosing the open, front app again minimises its window: %d blue samples (want 0)' % gone1)
        back = paint(launch('W2b-again-restored', 'test'), BLUE)
        say('testwin: and once more brings it back: %d blue samples (want more than 100)' % back)
        m.cmd('sendkey meta_l-left')
        time.sleep(2)
        snap = paint(shot(m, 'W3-snap-left'), BLUE)
        say('testwin: Windows+Left snaps the front window to the left half: %d blue samples' % snap)
        m.cmd('sendkey meta_l-up')
        time.sleep(2)
        mx = paint(shot(m, 'W4-maximised'), BLUE)
        say('testwin: Windows+Up maximises it: %d blue samples (more than before: %s)' % (mx, 'yes' if mx > snap else 'NO'))
        red = launch('W5-stuck-start', 'stuck')
        say('testwin: the stuck window started: %d red samples' % paint(red, RED))
        time.sleep(12)
        shot(m, 'W6-stuck-marked')
        m.cmd('sendkey alt-f4')
        time.sleep(3)
        gone = paint(shot(m, 'W7-stuck-ended'), RED)
        say('testwin: after Alt+F4 on the stuck window: %d red samples (want 0)' % gone)
        m.cmd('sendkey ctrl-alt-f2')
        time.sleep(4)
        run_commands(m, 'W8-', ['pgrep -c vtestwin; pgrep -a vtestwin | cut -c1-80; vinit status | grep -E "vcomp|vshell"'])
    if os.environ.get('UPDATE_DESKTOP'):
        # The desktop test hook (milestone 7): vterm-session runs vcomp once, with the arguments
        # in /run/vcomp-test, and vterm comes back when vcomp ends. The firmware screen
        # (simpledrm) is the driver here; the real Xe driver is only on the laptop.
        def box(im):
            return im is not None and im.convert('RGB').getpixel((34, 34)) == (0x14, 0x23, 0x3a)
        shell = bool(os.environ.get('UPDATE_SHELL'))      # with the desktop shell (vshell) running too
        type_text(m, ('echo > /run/vshell-test; ' if shell else '') + 'echo "--test --trace --scale 1 --seconds 100" > /run/vcomp-test; vinit restart vterm\n')
        up = None
        for i in range(10):
            time.sleep(4)
            up = shot(m, 'U2-8-vcomp')
            if box(up):
                break
        say('desktop test: status box %s' % ('shown' if box(up) else 'NOT shown'))
        if shell:
            def near(c, t, d=8):
                return all(abs(a - b) <= d for a, b in zip(c, t))

            def count(im, colour, box):
                rgb = im.convert('RGB')
                return sum(1 for x in range(box[0], box[2], 3) for y in range(box[1], box[3], 3) if near(rgb.getpixel((x, y)), colour, 3))
            time.sleep(4)
            idle = shot(m, 'U2-8s-shell')
            W, H = idle.size
            pillpx = count(idle, (0x12, 0x14, 0x1a), (W // 2 - 120, H - 90, W // 2 + 120, H - 10))
            barpx = count(idle, (0x12, 0x14, 0x1a), (W - 260, H - 90, W - 10, H - 10))
            say('desktop test: screen %dx%d, pill pixels %d, bar pixels %d: %s' % (W, H, pillpx, barpx, 'shell shown' if pillpx > 100 and barpx > 100 else 'shell NOT shown'))
            m.cmd('sendkey meta_l')
            time.sleep(3)
            home = shot(m, 'U2-8t-home-menu')
            menupx = count(home, (0x18, 0x1a, 0x20), (W // 2 - 200, H - 500, W // 2 + 200, H - 100))
            say('desktop test: Super opens the home menu: %s (menu pixels %d)' % ('yes' if menupx > 300 else 'NO', menupx))
            m.cmd('sendkey esc')
            time.sleep(3)
            shut = shot(m, 'U2-8u-home-closed')
            menupx = count(shut, (0x18, 0x1a, 0x20), (W // 2 - 200, H - 500, W // 2 + 200, H - 100))
            say('desktop test: Esc closes the home menu: %s (menu pixels %d)' % ('yes' if menupx < 30 else 'NO', menupx))
        before = shot(m, 'U2-8a-vcomp-before-move')
        m.cmd('mouse_move 100 60')
        time.sleep(0.4)
        m.cmd('mouse_move 60 40')
        time.sleep(3)
        after = shot(m, 'U2-8b-vcomp-moved')
        from PIL import ImageChops
        moved = before is not None and after is not None and ImageChops.difference(before.convert('RGB'), after.convert('RGB')).getbbox()
        say('desktop test: after moving the mouse the picture %s' % ('changed' if moved else 'did NOT change'))
        m.cmd('sendkey esc')
        back = None
        for i in range(10):
            time.sleep(3)
            back = shot(m, 'U2-9-after-esc')
            if has_text(back) and not box(back):
                break
        say('desktop test: after Esc the terminal is %s' % ('back' if has_text(back) and not box(back) else 'NOT back'))
        run_commands(m, 'U2c-', ['vinit status', 'echo shell works again', 'ls /usr/share/fonts/inter /usr/lib/libfreetype.so.6 /usr/lib/libharfbuzz.so.0'])
    type_text(m, 'poweroff\n')
    say('U2: poweroff %s' % ('ok' if wait_exit(q, 120) else 'FAILED (killed)'))
    read_logs('U2')

print('done')
