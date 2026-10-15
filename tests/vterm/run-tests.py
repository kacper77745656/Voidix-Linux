#!/usr/bin/env python3
"""Tests for vterm's terminal model (core/vterm/term.c).

1. Control sequences with known results.
2. Real programs (bash, nano, top) run inside the Voidix dev root with
   TERM=voidix; the screen our model produces is compared with pyte, an
   independent terminal emulator, and rendered to PNG for a visual check.

Usage: python3 -I tests/vterm/run-tests.py DEVROOT TERM_DUMP OUTDIR"""
import fcntl, os, pty, select, struct, subprocess, sys, termios, time

import pyte
from PIL import Image

DEVROOT, DUMP, OUT = sys.argv[1:4]
os.makedirs(OUT, exist_ok=True)
passed = failed = 0


def result(ok, name, detail=''):
    global passed, failed
    if ok:
        passed += 1
        print('PASS  ' + name)
    else:
        failed += 1
        print('FAIL  ' + name + ('\n      ' + detail if detail else ''))


def ours(data, cols, rows, png=None):
    args = [DUMP, str(cols), str(rows)] + ([png + '.ppm'] if png else [])
    out = subprocess.run(args, input=data, capture_output=True, check=True).stdout.decode()
    lines = out.split('\n')
    cur = lines[rows].split()
    if png:
        Image.open(png + '.ppm').save(png)
        os.unlink(png + '.ppm')
    return lines[:rows], (int(cur[1]), int(cur[2]))


def reference(data, cols, rows):
    s = pyte.Screen(cols, rows)
    st = pyte.ByteStream(s)
    st.feed(data)
    return [l.rstrip() for l in s.display], (s.cursor.x, s.cursor.y)


# ---- 1. sequences with known results ------------------------------------
E = b'\x1b'
cases = [
    ('plain text and newline', b'hello\r\nworld', ['hello', 'world'], (5, 1)),
    ('cursor position (CUP)', E + b'[3;5HX', ['', '', '    X'], (5, 2)),
    ('erase line to end (EL)', b'abcdef\r' + E + b'[3C' + E + b'[K', ['abc'], (3, 0)),
    ('erase whole screen (ED 2)', b'abc\r\ndef' + E + b'[2J', ['', ''], (3, 1)),
    ('insert / delete characters', b'abcdef\r' + E + b'[2C' + E + b'[2P' + E + b'[1@', ['ab ef'], (2, 0)),
    ('wrap at the right edge waits for the next character (xenl)', b'1234567890', ['1234567890'], (9, 0)),
    ('wrap continues on the next line', b'1234567890X', ['1234567890', 'X'], (1, 1)),
    ('autowrap off overwrites the last column', E + b'[?7l' + b'1234567890XY', ['123456789Y'], (9, 0)),
    ('scroll region (DECSTBM) + index', E + b'[2;3r' + E + b'[3;1Ha\r\nb\r\nc', ['', 'b', 'c'], (1, 2)),
    ('reverse index scrolls down at the top', b'top\r\n' + E + b'[H' + E + b'M', ['', 'top'], (0, 0)),
    ('insert / delete lines', b'1\r\n2\r\n3' + E + b'[2;1H' + E + b'[L', ['1', '', '2'], (0, 1)),
    ('tabs every 8 columns', b'a\tb', ['a       b'], (9, 0)),
    ('UTF-8 text (£ € ¬)', '£ € ¬'.encode(), ['£ € ¬'], (5, 0)),
    ('DEC line drawing (ESC ( 0)', E + b'(0lqk' + E + b'(Bx', ['┌─┐x'], (4, 0)),
    ('save / restore cursor (ESC 7 / 8)', E + b'[2;3H' + E + b'7' + E + b'[H' + E + b'8Z', ['', '  Z'], (3, 1)),
    ('alternate screen keeps the main screen', b'main' + E + b'[?1049h' + b'alt' + E + b'[?1049l', ['main'], (4, 0)),
    ('repeat character (REP)', b'x' + E + b'[3b', ['xxxx'], (4, 0)),
    ('erase characters (ECH)', b'abcdef\r' + E + b'[1C' + E + b'[2X', ['a  def'], (1, 0)),
]
for name, data, want_lines, want_cur in cases:
    lines, cur = ours(data, 10, 3)
    want = (want_lines + [''] * 3)[:3]
    result(lines == want and cur == want_cur, 'sequence: ' + name, 'got %r cursor %r, want %r cursor %r' % (lines, cur, want, want_cur))

# answers sent back to the program
d = subprocess.run([DUMP, '10', '3'], input=E + b'[2;4H', capture_output=True).stdout
result(b'cursor 3 1' in d, 'cursor position report position')

# ---- 2. real programs in the Voidix dev root ---------------------------------
COLS, ROWS = 120, 40


def run(cmd, keys, settle=1.2):
    """Run cmd in the dev root in a COLSxROWS pty; send keys (list of (delay, bytes))."""
    pid, fd = pty.fork()
    if pid == 0:
        env = {'PATH': '/usr/bin', 'TERM': 'voidix', 'HOME': '/tmp', 'LANG': 'en_GB.UTF-8', 'TZ': 'Europe/London',
               'PS1': r'\[\e[34m\]\h \W \$\[\e[0m\] '}
        os.execve('/usr/sbin/chroot', ['chroot', DEVROOT, '/usr/bin/bash', '--norc', '-c', cmd], env)
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack('HHHH', ROWS, COLS, 0, 0))
    data = b''
    snaps = []

    def drain(t):
        nonlocal data
        end = time.time() + t
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(fd, 65536)
                except OSError:
                    return
                if not chunk:
                    return
                data += chunk
    drain(settle)
    for delay, k in keys:
        if k == b'SNAP':
            snaps.append(data)
            continue
        os.write(fd, k)
        drain(delay)
    drain(0.5)
    try:
        os.kill(pid, 9)
    except ProcessLookupError:
        pass
    os.waitpid(pid, 0)
    return data, snaps


def compare(name, data, png):
    mine, mcur = ours(data, COLS, ROWS, png)
    ref, rcur = reference(data, COLS, ROWS)
    # pyte shows a pending wrap as column COLS; we keep the cursor on the last column.
    rcur = (min(rcur[0], COLS - 1), rcur[1])
    diff = [i for i in range(ROWS) if mine[i] != ref[i]]
    result(not diff and mcur == rcur, name + ' (same screen as the reference emulator)',
           'rows differing: %s; cursor ours %r ref %r\n      ours: %r\n      ref:  %r' % (
               diff[:5], mcur, rcur, mine[diff[0]] if diff else '', ref[diff[0]] if diff else ''))


open(DEVROOT + '/tmp/notes.txt', 'w').write('Voidix test file\nline two\n£ sign and € sign\n')
data, snaps = run('bash --norc -i', [(0.5, b'echo hello from voidix; printf "\\033[1;32mgreen\\033[0m\\n"\r'), (0.5, b'SNAP'), (0.3, b'exit\r')])
compare('bash prompt and coloured output', snaps[0], OUT + '/bash.png')
data, snaps = run('nano /tmp/notes.txt', [(0.8, b'SNAP'), (0.3, b'\x1b[B\x1b[Bnew text '), (0.6, b'SNAP'), (0.3, b'\x18'), (0.3, b'n')])
compare('nano: file open', snaps[0], OUT + '/nano.png')
compare('nano: after typing', snaps[1], OUT + '/nano-edit.png')
data, snaps = run('top -d 5', [(1.5, b'SNAP'), (0.3, b'q')], settle=1.5)
mine, _ = ours(snaps[0], COLS, ROWS, OUT + '/top.png')
result(any('PID' in l and 'COMMAND' in l for l in mine), 'top draws its process table')
compare('top', snaps[0], OUT + '/top-check.png')

print('%d passed, %d failed' % (passed, failed))
sys.exit(1 if failed else 0)
