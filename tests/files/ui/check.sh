#!/bin/sh
# Runs the Files app's scripted tests (scripts/fi4, fi6 ... fi9) in the headless compositor and checks what they did to the fake
# home (/work/fhome in the dev root) and what the fake launcher was asked. Usage: sh check.sh   (about 90 seconds)
# Needs the dev root (see tests/sandbox/README) with hh and vfiles in /work. Screenshots (fi*-x.ppm) are left in /work to look at.
HERE=$(cd "$(dirname "$0")" && pwd)
V=/home/claude/build/vroot
FAIL=0
run() {   # script secs [env]
	cp $HERE/scripts/$1.txt $V/work/$1.txt
	env $3 sh $HERE/run.sh $1.txt $2 > /tmp/claude-0/s9/check-$1.out 2>&1
}
want() {  # script pattern what
	if grep -qF -- "$2" /tmp/claude-0/s9/check-$1.out; then echo "ok    $1: $3"; else echo "FAIL  $1: $3"; FAIL=1; fi
}
wantnot() {
	if grep -qF -- "$2" /tmp/claude-0/s9/check-$1.out; then echo "FAIL  $1: $3"; FAIL=1; else echo "ok    $1: $3"; fi
}
mkdir -p /tmp/claude-0/s9

run fi4 16
want fi4 "Downloads/notes.txt f root:20000 664 6" "copy into Downloads is shared with the apps' group"
want fi4 "Gallery/draft.vxd f" "cut and paste moved the file to Gallery"
wantnot fi4 "Documents/draft.vxd" "the moved file is gone from Documents"
want fi4 "Gallery/clip.mp4 f" "a file moved to the Trash and restored is back"
want fi4 "Gallery/trips d" "new folder, then renamed"
wantnot fi4 "Trash/clip.mp4" "nothing left in the Trash"

run fi6 16
want fi6 "launch writer /work/fhome/Documents/notes.txt" "a root app opens the file where it is"
want fi6 "launch librewolf /home/app/Downloads/report.pdf" "a sandboxed app gets a copy in Downloads (path as the sandbox sees it)"
want fi6 "launch notes /work/fhome/Documents/archive.bin" "an app the user trusts opens the file where it is (since 2026-11-09 it sees the home folder)"
want fi6 "launch busy /home/app/Downloads/archive.bin" "another sandboxed app gets its copy too"
want fi6 "Downloads/archive.bin f root:20000 664 307200" "the copies are shared with the apps' group"
wantnot fi6 "Downloads/archive (2).bin" "the trusted app's opening made no copy (new names for second copies: see fops-tests.c)"

run fi7 10
wantnot fi7 "Documents/archive.bin" "delete for good removed the file"
wantnot fi7 "Documents/draft.vxd" "delete for good removed the second file"
wantnot fi7 "Trash/archive.bin" "the Trash is empty"
want fi7 "Documents/notes.txt f" "other files are untouched"

run fi8 7 BIG=1
want fi8 "Documents/big.bin f root:root 644 2147483648" "the big file is untouched"
wantnot fi8 "big (2).bin" "a cancelled copy leaves nothing behind"
rm -f $V/work/fhome/Documents/big.bin

run fi9 12
want fi9 "Downloads d root:20000 2775" "a standard folder cannot be trashed or renamed"
want fi9 "open_row 0" "double click on a search result opens it"

[ $FAIL = 0 ] && echo "all good" || echo "SOME FAILED"
exit $FAIL
