#!/bin/sh
# Runs Writer's headless tests (run.sh, wr*.txt) and checks the files they leave in the fake home. Usage: check.sh [N ...]
V=/home/claude/build/vroot
HERE=$(cd "$(dirname "$0")" && pwd)
D=$V/work/whome/Documents
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1"; fails=$((fails + 1)); }
t() { [ -z "$ONLY" ] || echo " $ONLY " | grep -q " $1 "; }
run() { n=$1; secs=$2; shift 2; DBGENV=1 LOGLINES=400 sh $HERE/run.sh wr$n.txt $secs "$@" > /tmp/claude-0/s9/run$n.log 2>&1; }
has() { grep -qxF -- "$2" "$1" && ok "$3" || { bad "$3"; echo "     wanted line: $2"; }; }
ONLY="$*"

if t 3 || [ -z "$ONLY" ]; then
run 3 6
has $D/t1.vxd "r 3 12 0 br" "3: bold italic on a selection"
has $D/t1.vxd "r 0 12 0 ave world" "3: the rest is plain"
has $D/t1.vxd "p 1 115 0 0 0 12 0" "3: centred second paragraph"
has $D/t1.vxd "r 0 12 0 next" "3: Enter and typing"
fi
if t 4 || [ -z "$ONLY" ]; then
run 4 4 /work/whome/Documents/plain.txt
head -1 $D/plain.txt | grep -qx "zzPlain text file" && ok "4: .txt edited and saved in place" || bad "4: .txt edited and saved in place"
[ "$(stat -c %a $D/plain.txt)" = 644 ] && ok "4: mode kept" || bad "4: mode kept"
[ "$(wc -l < $D/plain.txt)" = 4 ] && ok "4: other lines kept" || bad "4: other lines kept"
ls $D/.*.writer-* >/dev/null 2>&1 && bad "4: no temp file left" || ok "4: no temp file left"
fi
if t 5 || [ -z "$ONLY" ]; then
run 5 5 /work/whome/Documents/plain.txt
[ "$(head -1 $D/plain.txt)" = "Plain text file" ] && ok "5: plain.txt untouched" || bad "5: plain.txt untouched"
has $D/plain.vxd "r 1 12 0 Plain text file" "5: saved as .vxd with the bold kept"
grep -qxF "r 1 12 0 	indented after a tab" /dev/null; grep -q "r 1 12 0 \\\\tindented after a tab" $D/plain.vxd && ok "5: tab escaped" || bad "5: tab escaped"
fi
if t 6 || [ -z "$ONLY" ]; then
run 6 6 /work/whome/Documents/broken.vxd
grep -q "message: Cannot open the file | broken.vxd: This is not a Writer document" /tmp/claude-0/s9/run6.log && ok "6: broken file refused" || bad "6: broken file refused"
has $D/e.vxd "r 0 12 0 ok" "6: the empty document still works afterwards"
for f in future.vxd binary.dat; do
  DBGENV=1 LOGLINES=400 sh $HERE/run.sh wr2.txt 3 /work/whome/Documents/$f > /tmp/claude-0/s9/run6b.log 2>&1
  case $f in
    future.vxd) grep -q "newer version of Writer" /tmp/claude-0/s9/run6b.log && ok "6: newer version refused" || bad "6: newer version refused";;
    binary.dat) grep -q "does not look like a text file" /tmp/claude-0/s9/run6b.log && ok "6: binary refused" || bad "6: binary refused";;
  esac
done
fi
if t 7 || [ -z "$ONLY" ]; then
run 7 7
has $D/close.vxd "r 0 12 0 abc" "7: Save on close writes the file"
grep -q "vwriter: leaving" /tmp/claude-0/s9/run7.log && ok "7: and the window closed" || bad "7: and the window closed"
fi
if t 8 || [ -z "$ONLY" ]; then
run 8 6
has $D/undo.vxd "r 0 12 0 abc def" "8: undo / redo keep one step per run of typing"
[ "$(grep -c '^p ' $D/undo.vxd)" = 1 ] && ok "8: one paragraph" || bad "8: one paragraph"
fi
if t 9 || [ -z "$ONLY" ]; then
run 9 7
has $D/m.vxd "r 0 12 0 hello x world" "9: double click selects a word"
[ "$(grep -c '^p ' $D/m.vxd)" = 2 ] && grep -qx "r 0 12 0 y" $D/m.vxd && ok "9: triple click selects the paragraph" || bad "9: triple click selects the paragraph"
fi
if t 10 || [ -z "$ONLY" ]; then
run 10 8
has $D/t10.vxd "p 1 150 1 1 0 12 0" "10: toolbar: centre, 1.5, bullets, heading"
has $D/t10.vxd "r 3 14 2 word" "10: toolbar: bold italic 14 red"
fi
if t 11 || [ -z "$ONLY" ]; then
run 11 8 /work/whome/Documents/long.vxd
grep "layout:" /tmp/claude-0/s9/run11.log | head -3
grep "layout:" /tmp/claude-0/s9/run11.log | tail -4
fi
if t 12 || [ -z "$ONLY" ]; then
run 12 6
has $D/t12.vxd "r 0 12 0 alpha betaalpha beta" "12: copy and paste"
fi
if t 13 || [ -z "$ONLY" ]; then
run 13 5
[ -f $V/work/whome/Downloads/Untitled.vxd ] && ok "13: saved in Downloads" || bad "13: saved in Downloads"
[ "$(stat -c %a $V/work/whome/Downloads/Untitled.vxd 2>/dev/null)" = 664 ] && ok "13: shared with the apps' group" || bad "13: shared with the apps' group"
fi
if t 14 || [ -z "$ONLY" ]; then
run 14 7
grep -q " fifteen qsixteen " $D/t14.vxd && ok "14: Ctrl+Home, Down, Home: the start of the second line" || bad "14: the start of the second line"
grep -q "twentyfourr twentyfive" $D/t14.vxd && ok "14: End on a wrapped line is after its last word" || bad "14: End on a wrapped line"
fi
echo "failed: $fails"
exit $((fails != 0))
