#!/usr/bin/env python3
"""Check that every option requested in the fragments ended up in .config.
Usage: check-config.py .config fragment..."""
import re, sys
want = {}
for frag in sys.argv[2:]:
    for line in open(frag):
        line = line.strip()
        m = re.match(r'^(CONFIG_\w+)=(.*)$', line)
        if m: want[m.group(1)] = m.group(2)
        m = re.match(r'^# (CONFIG_\w+) is not set$', line)
        if m: want[m.group(1)] = 'n'
got = {}
for line in open(sys.argv[1]):
    m = re.match(r'^(CONFIG_\w+)=(.*)$', line.strip())
    if m: got[m.group(1)] = m.group(2)
bad = [(k, v, got.get(k, 'n')) for k, v in want.items() if got.get(k, 'n') != v]
print(f"{len(want)} requested, {len(bad)} not as requested, {sum(1 for v in got.values() if v=='y')} options on in total")
for b in bad: print('  %-42s want %-6s got %s' % b)
sys.exit(1 if bad else 0)
