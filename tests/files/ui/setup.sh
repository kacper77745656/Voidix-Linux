#!/bin/sh
# Makes the fake home (/work/fhome) and the fake root (/work/froot: app list, trusted lists, launch socket folder) for the Files
# app's headless tests, inside the dev root. Usage: setup.sh DEVROOT
V=${1:-/home/claude/build/vroot}
W=$V/work
rm -rf $W/fhome $W/froot
mkdir -p $W/fhome/Documents/Letters $W/fhome/Downloads $W/fhome/Gallery $W/fhome/.apps/chromium $W/fhome/Projects
echo "Dear Sam, ..." > $W/fhome/Documents/Letters/to-sam.txt
echo "report" > $W/fhome/Documents/report.pdf
echo "hello" > $W/fhome/Documents/notes.txt
echo "draft" > $W/fhome/Documents/draft.vxd
dd if=/dev/urandom of=$W/fhome/Documents/archive.bin bs=1k count=300 2>/dev/null
echo "png" > $W/fhome/Gallery/holiday.png
echo "png" > $W/fhome/Gallery/Beach.JPG
echo "vid" > $W/fhome/Gallery/clip.mp4
echo "x" > $W/fhome/Downloads/setup.sh
echo "secret" > $W/fhome/.apps/chromium/profile
mkdir -p $W/fhome/Projects/vx/src
echo "int main(){}" > $W/fhome/Projects/vx/src/main.c
echo "all:" > $W/fhome/Projects/vx/Makefile
echo "todo" > $W/fhome/todo.txt
echo "k" > $W/fhome/.hidden-file
ln -s /etc $W/fhome/etc-link
mkdir -p $W/froot/usr/share/apps $W/froot/usr/share/voidix/trusted.d $W/froot/etc/voidix $W/froot/run/vinit
cat > $W/froot/usr/share/apps/files.app <<'APP'
name = Files
command = /usr/bin/vfiles
user = root
APP
cat > $W/froot/usr/share/apps/chromium.app <<'APP'
name = Chromium
command = /usr/bin/chromium
APP
cat > $W/froot/usr/share/apps/writer.app <<'APP'
name = Writer
command = /usr/bin/vwriter
user = root
APP
cat > $W/froot/usr/share/apps/busy.app <<'APP'
name = Busy browser
command = /usr/bin/busy
APP
cat > $W/froot/usr/share/apps/notes.app <<'APP'
name = Notes (trusted, not root)
command = /usr/bin/notes
APP
echo "files writer" > $W/froot/usr/share/voidix/trusted.d/own
echo "notes" > $W/froot/etc/voidix/trusted
# For the progress window and Cancel: BIG=1 adds a 16 GB (sparse) file to Documents. A fast disk copies 2 GB before the click on Cancel.
[ -n "$BIG" ] && truncate -s 16G $W/fhome/Documents/big.bin
# MANY=1 adds a folder with 20000 files.
[ -n "$MANY" ] && (mkdir -p $W/fhome/Many && cd $W/fhome/Many && seq 1 20000 | sed 's/^/file-/' | xargs touch)
true
