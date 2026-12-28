#!/bin/bash
# The work of the Apps app (desktop/vapps/store_job.c) with a small made-up catalogue: a root of its own (VSTORE_ROOT) and a server
# on 127.0.0.1, so nothing of the system is touched. As root, after `sh tools/voidix/bd.sh plain`. About 20 seconds.
#   usage: bash tests/store/check.sh        (B = the build folder)
B=${B:-$HOME/vwork/plain}; V=$B/desktop/vapps/vstore
[ -x "$V" ] || { echo "no $V: build first"; exit 1; }
T=$(mktemp -d /var/tmp/vstore-test.XXXXXX); chmod 755 "$T"; PORT=$((20000 + $$ % 20000)); CG=/sys/fs/cgroup/vstore-test-$$
R=$T/root W=$T/www H=$R$(getent passwd 0 | cut -d: -f6)
pass=0 fail=0
ok() { if eval "$2"; then pass=$((pass+1)); echo "ok   $1"; else fail=$((fail+1)); echo "FAIL $1   [$2]"; sed 's/^/     /' "$T/out" | tail -5; fi; }
cat > "$T/server.py" <<'P'
import http.server, os, sys, time
os.chdir(sys.argv[1])
class H(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if "slow" not in self.path: return super().do_GET()
        d = open("." + self.path, "rb").read(); at = 0                 # slowly, and it can go on where it stopped
        if "Range" in self.headers: at = int(self.headers["Range"][6:].split("-")[0])
        self.send_response(206 if at else 200)
        if at: self.send_header("Content-Range", "bytes %d-%d/%d" % (at, len(d) - 1, len(d)))
        self.send_header("Content-Length", str(len(d) - at)); self.end_headers()
        open("ranges", "a").write("%d\n" % at)
        try:
            for i in range(at, len(d), 65536): self.wfile.write(d[i:i + 65536]); time.sleep(.05)
        except OSError: pass
http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[2])), H).serve_forever()
P
mkdir -p "$W/apps" "$R/var/apps" "$R/usr/share/apps" "$H" "$R/sys/fs" "$CG/store" "$CG/apps"; ln -s "$CG" "$R/sys/fs/cgroup"
python3 -I "$T/server.py" "$W" $PORT & SRV=$!
trap 'kill $SRV 2>/dev/null; echo 1 > $CG/cgroup.kill; sleep 0.2; find $CG -depth -type d -exec rmdir {} \; 2>/dev/null; rm -rf "$T"' EXIT
v() { VSTORE_ROOT=$R VSTORE_BASE=http://127.0.0.1:$PORT/ timeout 60 "$V" "$@" > "$T/out" 2>&1; }
sum() { sha256sum "$1" | cut -d' ' -f1; }
SER=1
info() { mkdir -p "$T/cat/$1"; cat > "$T/cat/$1/info"; }          # ID < text
publish() { SER=$((SER+1)); echo ${1:-$SER} > "$T/cat/serial"; tar -C "$T/cat" -czf "$W/apps/catalog.tar.gz" .; }
pack() { tar -C "$T/$1" -cf - . | zstd -q -f -o "$W/$1.tar.zst"; }  # FOLDER -> www/FOLDER.tar.zst
one() { mkdir -p "$T/one$1/bin"; echo "echo one $1" > "$T/one$1/bin/one"; chmod 755 "$T/one$1/bin/one"; pack one$1
	printf 'name = One\ncommand = /var/apps/one/bin/one\n' > "$T/one$1/one.app"; pack one$1
	info one <<< "name = One
version = $1
internet = yes
background = yes
data = Its settings
source = voidix:one$1.tar.zst ${2:-$(sum "$W/one$1.tar.zst")} one.tar.zst"; }

mkdir -p "$T/cat"; cp "$(dirname "$0")/../../store/common.sh" "$T/cat/"
one 1.9; publish
for i in 1 2 3 4 5 6 7 8 9; do curl -s -o /dev/null http://127.0.0.1:$PORT/ && break; sleep 0.1; done
v check; ok "the catalogue is fetched" '[ -f $R/var/lib/voidix/store/catalog/one/info ]'
v install one; ok "an app is installed" '[ "$(sh $R/var/apps/one/bin/one)" = "one 1.9" ] && [ -f $R/var/apps/one.app ] && [ ! -e $R/var/apps/one/one.app ]'
ok "it may use the internet" 'grep -qx "one allow" $R/etc/voidix/network'
ok "it may work in the background" 'grep -qx one $R/etc/voidix/background'; echo other > $R/etc/voidix/background
ok "nothing is left of the work" '[ -z "$(ls -A $R/var/apps/.work)" ] && [ ! -e $R/run/vstore/one ]'
mkdir -p "$H/.apps/one"; echo mine > "$H/.apps/one/file"
one 1.10; publish; v check; v list; ok "1.10 is newer than 1.9" 'grep -q "^one .*newer: 1.10" $T/out'
mkdir -p "$T/self/bin"; printf 'name = Self\ncommand = /var/apps/self/bin/one\n' > "$T/self/self.app"; pack self
self() { info self <<< "name = Self
version = $1
updates = itself
source = voidix:self.tar.zst $(sum "$W/self.tar.zst") self.tar.zst"; publish; v check; }
self 1; v install self; v list; cp "$T/out" "$T/list1"; self 2; v list
ok "an app that updates itself has an update only when its recipe changes" 'grep -q "^self .*installed" $T/list1 && ! grep -q "^self .*newer" $T/list1 && grep -q "^self .*newer: 2" $T/out'
v remove self
v install one; ok "it is updated" '[ "$(sh $R/var/apps/one/bin/one)" = "one 1.10" ]'
ok "an update leaves the background to the user" '[ "$(cat $R/etc/voidix/background)" = other ]'
ok "its data stays when it is updated" '[ "$(cat $H/.apps/one/file)" = mine ]'
one 1.11 $(printf %064d 0); publish; v check; v install one
ok "a wrong checksum is refused" 'grep -q "checksum" $T/out && [ "$(sh $R/var/apps/one/bin/one)" = "one 1.10" ]'
ok "the window is told why" 'grep -q "^!.*checksum" $R/run/vstore/one'
v remove one; ok "removed, its data stays" '[ ! -e $R/var/apps/one ] && [ ! -e $R/var/apps/one.app ] && [ -f $H/.apps/one/file ]'
one 1.12; publish; v check; v install one; v remove one --data
ok "removed with its data" '[ ! -e $R/var/apps/one ] && [ ! -e $H/.apps/one ] && ! grep -q "^one " $R/etc/voidix/network'
publish 1; v check; ok "an older catalogue is not used" '[ "$(cat $R/var/lib/voidix/store/catalog/serial)" != 1 ]'

# what a bad download could try
mkdir -p "$T/bad/bin"; echo x > "$T/bad/bin/x"; chmod 6777 "$T/bad/bin/x"; mkfifo "$T/bad/pipe"; ln -s /etc/shadow "$T/bad/link"; chmod 777 "$T/bad/bin"
printf 'name = Bad\ncommand = /var/apps/bad/bin/x\n' > "$T/bad/bad.app"; pack bad
info bad <<< "name = Bad
version = 1
source = voidix:bad.tar.zst $(sum "$W/bad.tar.zst")"
info look <<< "name = Look
version = 1
source = voidix:bad.tar.zst $(sum "$W/bad.tar.zst")"
cat > "$T/cat/look/build" <<'X'
set +e; { id -u; ls /home /root /var /run; cat /etc/shadow; touch /usr/x /recipe/x /src/x /x; curl -s -m 2 http://127.0.0.1/ && echo net; ls /sys; } > "$DEST/seen" 2>&1
printf 'name = Look\ncommand = /var/apps/look/seen\n' > "$DEST/look.app"
X
info out <<< "name = Out
version = 1
source = voidix:out.tar.gz $(cd "$T"; echo evil > evil; tar -czf "$W/out.tar.gz" --transform 's,^,../../../../../../,' -P evil; sum "$W/out.tar.gz")"
publish; v check; v install bad
ok "no setuid, no pipes, nobody else writes" '[ "$(stat -c %a:%u $R/var/apps/bad/bin/x)" = 755:0 ] && [ "$(stat -c %a:%u $R/var/apps/bad/bin)" = 755:0 ] && [ ! -e $R/var/apps/bad/pipe ]'
v install look; S=$R/var/apps/look/seen
ok "a recipe runs as nobody" 'head -1 $S | grep -qx 19997'
ok "it sees no home, no /run, no internet" '[ "$(grep -c "No such file" $S)" -ge 5 ] && ! grep -qx net $S'
ok "it can write nowhere else" '[ ! -e /usr/x ] && [ "$(grep -c "Read-only file system" $S)" -ge 3 ]'
v install out; ok "an archive cannot write outside its folder" '[ -z "$(find $T -name evil -not -path $T/evil)" ] || find $R/var/apps/out -name evil | grep -q .'
v install ../../x; ok "a name that is a path is refused" 'grep -q "not the name of an app\|there is no app" $T/out'

# cancelling, and going on where it stopped
mkdir -p "$T/slow/bin"; head -c 6000000 /dev/urandom > "$T/slow/bin/x"; printf 'name = Slow\ncommand = /var/apps/slow/bin/x\n' > "$T/slow/slow.app"; pack slow
info slow <<< "name = Slow
version = 1
download = 6000000
source = voidix:slow.tar.zst $(sum "$W/slow.tar.zst")"
publish; v check
VSTORE_ROOT=$R VSTORE_BASE=http://127.0.0.1:$PORT/ "$V" install slow > "$T/slow.out" 2>&1 & sleep 1.5
cp $R/run/vstore/slow "$T/state"; ok "it says how far it is" 'tr "\t" " " < $T/state | grep -Eq "^Downloading [1-9][0-9]* 6[0-9]* [0-9]+$"'
v install slow; ok "not twice at the same time" 'grep -q "already" $T/out'
v cancel slow; ok "cancelled: nothing is left, nothing runs" '[ ! -e $R/run/vstore/slow ] && [ ! -e $R/var/apps/.work/slow ] && ! pgrep -f "vstore install slow" >/dev/null'
env VSTORE_ROOT=$R VSTORE_BASE=http://127.0.0.1:$PORT/ "$V" install slow > "$T/slow.out" 2>&1 & P=$!; sleep 1.5; pkill -KILL -f "^$V install slow"; sleep 0.2; : > "$W/ranges"
v list; ok "killed: it says so" 'grep -q "^slow .*stopped before it was done" $T/out'
v install slow; ok "it goes on where it stopped" '[ -f $R/var/apps/slow/bin/x ] && [ "$(sort -n $W/ranges | tail -1)" -gt 0 ]'

# an app with a folder of its own in the home folder
own() { rm -rf "$T/own$1"; mkdir -p "$T/own$1/home/App/Projects" "$T/own$1/home/App/.config"; echo "v$1" > "$T/own$1/home/start"; echo new > "$T/own$1/home/App/.config/set"; pack own$1
	info own <<< "name = Own
version = $1
place = Own
keep = App/Projects App/.config
own = 29950 App App/Projects
data = Your projects
source = voidix:own$1.tar.zst $(sum "$W/own$1.tar.zst")"; printf 'name = Own\ncommand = @HOME@/Own/start\nuser = root\n' > "$T/cat/own/app"; publish; v check; }
own 1; v install own; O=$H/Own
ok "its folder is made" '[ "$(cat $O/start)" = v1 ] && [ "$(stat -c %u $O/App/Projects)" = 29950 ] && grep -q "= /.*/Own/start\|= $(getent passwd 0 | cut -d: -f6)/Own/start" $R/var/apps/own.app'
echo game > $O/App/Projects/game; echo signed-in > $O/App/.config/set
own 2; v install own; ok "updated: projects and settings stay" '[ "$(cat $O/start)" = v2 ] && [ "$(cat $O/App/Projects/game)" = game ] && [ "$(cat $O/App/.config/set)" = signed-in ]'
mkdir -p $R/var/apps/.work/own/keep; mv $O/App/Projects $R/var/apps/.work/own/keep/0; rm -rf $O       # as if the power went away in the middle
own 3; v install own; ok "projects survive an update that was cut off" '[ "$(cat $O/start)" = v3 ] && [ "$(cat $O/App/Projects/game)" = game ]'
mkdir -p $R/var/apps/.work/own/keep; mv $O/App/Projects $R/var/apps/.work/own/keep/0; v cancel own
ok "and a cancel after one" '[ "$(cat $O/App/Projects/game)" = game ] && [ ! -e $R/var/apps/.work/own ]'
v remove own; ok "removed: only the projects stay" '[ ! -e $O/start ] && [ ! -e $O/App/.config ] && [ "$(cat $O/App/Projects/game)" = game ]'
v install own; ok "installed again: the projects are there" '[ "$(cat $O/App/Projects/game)" = game ] && [ "$(cat $O/start)" = v3 ]'
v remove own --data; ok "removed with the projects" '[ ! -e $O ]'

# drivers for the maker of the graphics card, and what happens when the card is changed
card() { rm -rf "$R/sys/bus"; for c; do mkdir -p "$R/sys/bus/pci/devices/$c"; echo 0x030000 > "$R/sys/bus/pci/devices/$c/class"; echo "0x$c" > "$R/sys/bus/pci/devices/$c/vendor"; done; }
mkdir -p "$T/base" "$T/cat/drv"; echo base > "$T/base/base"; pack base; for m in intel amd nvidia; do echo $m > "$W/$m.drv"; done
drv() { info drv <<< "name = Drv
version = 1
updates = itself
source = voidix:base.tar.zst $(sum "$W/base.tar.zst")
source = voidix:intel.drv $(sum "$W/intel.drv")
$1"; printf 'name = Drv\ncommand = /var/apps/drv/x\n' > "$T/cat/drv/app"; printf 'echo "$GPU" > "$DEST/gpu"; cd "$SRC"; ls *.drv > "$DEST/got"\n' > "$T/cat/drv/build"; publish; v check; }
D=$R/var/apps/drv
card 8086 10ec; drv; v install drv; v list; cp "$T/out" "$T/list1"; ok "a recipe without drivers per maker is as before" '[ "$(cat $D/got)" = intel.drv ] && ! grep -q "^gpu" $D/.store && ! grep -q "^drv .*newer" $T/list1'
drv "gpu = intel amd nvidia
source-amd = voidix:amd.drv $(sum "$W/amd.drv")
source-nvidia = voidix:nvidia.drv $(sum "$W/nvidia.drv")"
v fit --list; ok "a computer with an Intel card has everything already" '[ ! -s $T/out ]'
card 1002; v fit --list; cp "$T/out" "$T/fit1"; v list; ok "a new AMD card: the app needs its drivers" '[ "$(cat $T/fit1)" = drv ] && grep -q "^drv .*newer: 1" $T/out'
v fit; ok "it gets AMD's, and no others" '[ "$(cat $D/gpu)" = amd ] && [ "$(tr "\n" " " < $D/got)" = "amd.drv intel.drv " ] && grep -qx "gpu = amd" $D/.store'
v fit --list; ok "and that is all" '[ ! -s $T/out ]'
card 8086 10de; v fit; ok "Intel and NVIDIA together" '[ "$(cat $D/gpu)" = "intel nvidia" ] && [ "$(tr "\n" " " < $D/got)" = "intel.drv nvidia.drv " ]'
card 8086; v fit --list; ok "a card less is no reason for a download" '[ ! -s $T/out ]'
printf 'cp -a /uses/. "$DEST/"; echo "$GPU" > "$DEST/gpu"; cd "$SRC"; ls *.drv > "$DEST/got"\n' > "$T/cat/drv/fit"; publish; v check; mkdir "$D/keep"; ln -s ../gpu "$D/keep/link"; echo 1 > "$D/keep/.hidden"
card 1002; v fit; ok "with a script for it, only the driver is downloaded and the rest stays" '[ "$(cat $D/gpu)" = amd ] && [ "$(cat $D/got)" = amd.drv ] && [ -L $D/keep/link ] && [ -f $D/keep/.hidden ] && [ "$(stat -c %u $D/keep/.hidden)" = 0 ] && grep -qx "gpu = amd" $D/.store'
card 1234; v remove drv; v install drv; v fit --list; ok "a card by nobody we know" '[ ! -s $T/out ] && grep -qx "gpu = -" $D/.store && [ -z "$(cat $D/gpu)" ]'

# a system package is taken over; no internet
mkdir -p $R/usr/lib/vx/db/sys $R/usr/share/sys; printf 'version = 4\n' > $R/usr/lib/vx/db/sys/meta; printf 'name = Sys\ncommand = /usr/share/sys/run\n' > $R/usr/share/apps/sys.app; echo sys > $R/usr/share/sys/run
printf 'f\t0644\tusr/share/apps/sys.app\nf\t0755\tusr/share/sys/run\n' > $R/usr/lib/vx/db/sys/files
info sys <<< "name = Sys
version = 5
source = voidix:nothing.tar.zst $(printf %064d 1)"; printf '. /recipe/common.sh\ncp -a "$SRC/usr" "$DEST/usr"\nrelocate sys\n' > "$T/cat/sys/adopt"
publish; v check; v list; ok "a system app is shown as one" 'grep -q "^sys .*system  *4" $T/out'
v adopt sys; rm $R/usr/share/apps/sys.app; v list
ok "taken over from the system package" '[ -f $R/var/apps/sys/share/sys/run ] && grep -q "/var/apps/sys/share/sys/run" $R/var/apps/sys.app && grep -q "^sys .*installed  *4 .*newer: 5" $T/out'
v install sys; ok "a file that is not on the server" 'grep -q "cannot be downloaded" $T/out && [ -f $R/var/apps/sys.app ]'
kill $SRV; v check; ok "no connection is said plainly" 'grep -q "No connection to the internet" $T/out'
echo "$pass passed, $fail failed"; [ $fail = 0 ]
