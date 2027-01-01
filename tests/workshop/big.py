#!/usr/bin/python3 -I
"""A big job for speed.sh, made up: a manager and five workers, 1400 entries, as long as those of a real job of two days.
usage: big.py WORKSHOP_HOME WORK_DIR"""
import json, os, random, sys
home, work = sys.argv[1:3]
r = random.Random(7)
words = ("the parser cookies layout of a page reads every line twice before it is drawn and the test shows that `net/cache.c:%d` keeps what **nobody** needs so the "
         "branch is merged after all checks went through while another worker looks at scrolling frames fonts tables pictures addresses").split()
def text(n):
    t = ""
    while len(t) < n: t += r.choice(words).replace("%d", str(r.randint(1, 999))) + " "
    return t.strip()
def said(n):
    parts = []
    while n > 0:
        k = r.choice((120, 240, 400)); n -= k
        parts.append(r.choice(("", "", "- ", "## ")) + text(k if k < 400 else 300))
    if r.random() < .15: parts.append("```\n" + "\n".join(text(60) for _ in range(6)) + "\n```")
    if r.random() < .05: parts.append("| what | where | how |\n|---|---|---|\n" + "\n".join("| %s | %s | %s |" % (text(20), text(12), text(40)) for _ in range(8)))
    return "\n\n".join(parts)
id = "20300101-120000"; d = os.path.join(home, "jobs", id); os.makedirs(d)
names = ["", "searches", "frames", "layout", "network", "fonts"]; counts = [483, 306, 262, 241, 115, 10]
with open(os.path.join(d, "chat.jsonl"), "w") as f:
    def entry(who, kind, text, **k): f.write(json.dumps(dict({"in": who, "kind": kind, "text": text, "state": 0, "who": "", "pictures": 0, "did": [0] * 5, "data": None}, **k)) + "\n")
    entry("", 0, "Look over the whole browser and make it faster")
    for name, n in zip(names, counts):
        for i in range(n):
            if i % 2: entry(name, 4, "", did=[r.randint(0, 9), r.randint(0, 20), r.randint(0, 5), r.randint(0, 1), 0])
            elif not name and i % 4 == 0: entry(name, 3, r.choice(names[1:]) + " asks: " + text(r.choice((60, 300, 900, 2500))))
            elif name and i % 8 == 0: entry(name, 2, said(900))
            else: entry(name, 1, said(r.choice((80, 200, 300, 600, 1500))))
def who(name, i): return {"name": name, "task": text(40) if name else "", "brief": text(3000) if name else "", "repo": "", "dir": os.path.join(work, id, name) if name else os.environ["HOME"], "branch": "",
    "small": 0, "edits": 0, "state": 3 if name else 2, "percent": 100 if name else -1, "now": "", "session": "00000000-0000-4000-8000-%012d" % i, "begun": 0, "cut": 0, "asked": 0, "done": 1 if name else 0,
    "held": "", "wake": 0, "report": text(3000) if name else "", "effort": "", "earlier": "", "tokens": 30000, "used_at": 0}
json.dump({"title": "A faster browser", "full_until": 0, "who": [who(n, i) for i, n in enumerate(names)]}, open(os.path.join(d, "job.json"), "w"))
