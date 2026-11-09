#!/bin/sh
# Makes the fake home (/work/whome) and the fake root (/work/wroot: launch socket folder) for Writer's headless tests, inside the
# dev root. Usage: setup.sh DEVROOT
V=${1:-/home/claude/build/vroot}
W=$V/work
rm -rf $W/whome $W/wroot
mkdir -p $W/whome/Documents $W/whome/Downloads $W/whome/Gallery $W/wroot/run/vinit
printf 'Plain text file\nsecond line with some words\n\n\tindented after a tab\n' > $W/whome/Documents/plain.txt
printf 'VXD1\np 1 115 0 1 1 22 0\nr 1 22 0 A Heading\np 0 115 0 0 0 12 0\nr 0 12 0 Some \nr 1 12 0 bold\nr 0 12 0 , \nr 2 12 0 italic\nr 0 12 0 , \nr 4 12 0 underlined\nr 0 12 2 , and red text.\np 0 150 1 0 0 12 0\nr 0 12 0 first bullet\np 0 150 1 0 0 12 0\nr 0 12 0 second bullet\np 3 115 2 0 0 12 0\nr 0 12 0 A numbered item that is justified and long enough to run across more than one line of the page, to see how the words are spread.\np 2 100 0 0 0 12 0\nr 0 20 5 Right aligned, 20 points, blue\n' > $W/whome/Documents/sample.vxd
printf 'VXD2\n' > $W/whome/Documents/future.vxd
printf 'not a document\n' > $W/whome/Documents/broken.vxd
head -c 3000 /dev/urandom > $W/whome/Documents/binary.dat
python3 - "$W/whome/Documents/long.vxd" <<'PY'
import sys, random
random.seed(5)
words = "the quick brown fox jumps over a lazy dog while writing long documents for testing layout speed in the word processor".split()
out = ["VXD1"]
for i in range(4000):
    out.append("p %d 115 0 %d 0 12 0" % (0, 1 if i % 200 == 0 else 0))
    n = random.randint(20, 90)
    txt = " ".join(random.choice(words) for _ in range(n))
    out.append("r %d 12 0 %s" % (1 if i % 7 == 0 else 0, txt))
open(sys.argv[1], "w").write("\n".join(out) + "\n")
PY
true
