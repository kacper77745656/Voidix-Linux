#!/usr/bin/env python3
"""Judges the output of vktest: its own CHECK lines, and the PNG reader's answers against make-pngs.py's expectations.
Usage: check.py vktest.txt expected.txt sheet.ppm sheet.png"""
import sys
from PIL import Image

lines = open(sys.argv[1]).read().splitlines()
exp = dict()
for l in open(sys.argv[2]).read().splitlines():
    p = l.split(' ')
    exp[p[0]] = p[1:]
passed = failed = 0


def result(ok, name):
    global passed, failed
    print('RESULT %s %s' % ('PASS' if ok else 'FAIL', name))
    if ok: passed += 1
    else: failed += 1


got = {}
for l in lines:
    p = l.split(' ')
    if p[0] == 'CHECK':
        result(p[1] == 'PASS', ' '.join(p[2:]))
    elif p[0] == 'PNG':
        got[p[1]] = p[2:]
result(any(l.startswith('DONE') for l in lines), 'vktest ran to the end')
good = [n for n in exp if n.startswith('ok-')]
bad = [n for n in exp if n.startswith('bad-')]
okgood = [n for n in good if got.get(n) == exp[n]]
result(len(okgood) == len(good) and good, 'every good PNG (%d files: 4 colour types, 5 row filters, odd sizes, extra chunks) decodes to exactly the right pixels' % len(good))
for n in good:
    if got.get(n) != exp[n]:
        result(False, 'PNG %s: got %s expected %s' % (n, got.get(n), exp[n]))
refused = [n for n in bad if got.get(n, [''])[0] == 'REFUSED']
result(len(refused) == len(bad), 'every bad PNG (%d files) is refused' % len(bad))
for n in bad:
    if n not in refused:
        result(False, 'PNG %s should have been refused, got %s' % (n, got.get(n)))
    else:
        print('  %s: %s' % (n, ' '.join(got[n][1:])))
try:
    Image.open(sys.argv[3]).save(sys.argv[4])
    result(True, 'the picture sheet was written')
except Exception as e:
    result(False, 'the picture sheet was written (%s)' % e)
print('RESULT SUMMARY pass=%d fail=%d' % (passed, failed))
