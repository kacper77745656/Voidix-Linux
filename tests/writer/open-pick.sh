#!/bin/sh
# (2026-11-23) Writer's Open with the Files app (desktop/vapps/writer.c cmd_open, files.c pick mode). maintainer: "When i click
# open files loads up and when i press a document to open it opens but the files app and the blank document remain, they
# should be closed unless the ducucument has writing on it then only files closes"; the Files window opened by Writer shows
# only documents ("Show only documents").
# In the headless compositor (2880 x 1800, scale 2) with a stand-in launch socket that really starts Files when Writer asks
# for it (and only notes other starts). A home with Documents/{sub/, a.vxd, b.txt, pic.png}. Keys: Ctrl+O in Writer; in
# Files Down + Enter (Documents), Down Down + Enter (a.vxd: the folder comes first).
#   blank    Writer as it starts: Files lists sub, a.vxd and b.txt but not pic.png; a.vxd opens in the same Writer window
#            (its title becomes "a.vxd - Writer"), no other Writer is asked for, Files ends.
#   writing  "hello" typed first: a new Writer is asked for with a.vxd ("launch writer .../a.vxd"), this window keeps
#            "Untitled", Files ends.
#   spaces   only spaces and Enter typed: no writing, so it opens in the same window.
#   gone     Writer is ended while Files is open: Files asks for a Writer with the document itself, then ends.
# Usage: sh tests/writer/open-pick.sh   (after bd.sh plain and bhh.sh plain, then bd.sh plain again)
B=${B:-/home/claude/build/work-plain}
HH=$B/hh; VW=$B/desktop/vapps/vwriter; VF=$B/desktop/vapps/vfiles
T=$(mktemp -d /tmp/claude-0/openpick.XXXXXX)
pass=0 fail=0
ok() { pass=$((pass+1)); echo "ok   $1"; }
bad() { fail=$((fail+1)); echo "FAIL $1"; }
cat > $T/launcher.py <<'PY'
import os, socket, subprocess, sys, threading
path, log, sock, home, root, vf = sys.argv[1:7]
if os.path.exists(path): os.unlink(path)
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.bind(path); s.listen(4)
def handle(c):
    data = b""
    while not data.endswith(b"\n"):
        d = c.recv(1024)
        if not d: break
        data += d
    line = data.decode(errors="replace").rstrip("\n")
    with open(log, "a") as f: f.write(line + "\n")
    parts = line.split(" ", 2)
    if len(parts) >= 2 and parts[1] == "files":
        env = {"PATH": "/usr/bin:/bin", "XDG_RUNTIME_DIR": sock, "WAYLAND_DISPLAY": "wayland-0", "VFILES_HOME": home,
               "VFILES_ROOT": root, "VFILES_DEBUG": "1"}
        out = open(os.path.join(os.path.dirname(log), "files.log"), "a")
        p = subprocess.Popen([vf] + parts[2:], env=env, stdout=out, stderr=subprocess.STDOUT)
        open(os.path.join(os.path.dirname(log), "files.pid"), "w").write(str(p.pid))
    c.sendall(b"ok\n"); c.close()
while True:
    c, _ = s.accept()
    threading.Thread(target=handle, args=(c,), daemon=True).start()
PY
run() {   # NAME TYPED-TEXT [kill]
	O=$T/$1; mkdir -p $O/sock $O/home/Documents/sub $O/home/Downloads $O/home/Gallery $O/root/run/vinit
	printf 'VXD1\np 0 115 0 0 0 12 0\nr 0 12 0 from a.vxd\n' > $O/home/Documents/a.vxd
	printf 'plain text\n' > $O/home/Documents/b.txt
	printf 'x' > $O/home/Documents/pic.png
	{
	echo "1500 click 1400 900"
	[ -n "$2" ] && { echo "1800 type $2"; echo "1900 key 28"; }
	echo "2200 chord 29 24"
	echo "3600 info"
	echo "3700 key 108"; echo "3800 key 28"
	echo "4400 key 108"; echo "4500 key 108"; echo "4600 key 28"
	echo "6000 info"
	echo "6200 quit"
	} > $O/script
	HH_SCALE=2 HH_NO_GRAB=1 $HH $O/sock /usr/share/fonts/inter $O/script 2880 1800 > $O/hh.log 2>&1 &
	HP=$!
	python3 -I $T/launcher.py $O/root/run/vinit/apps $O/launch.log $O/sock $O/home $O/root $VF &
	LP=$!
	sleep 0.6
	env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR=$O/sock WAYLAND_DISPLAY=wayland-0 VWRITER_ROOT=$O/root VWRITER_HOME=$O/home VWRITER_DEBUG=1 $VW > $O/vw.log 2>&1 &
	WP=$!
	if [ "$3" = kill ]; then sleep 3.5; kill $WP; fi
	wait $HP
	sleep 0.3
	FP=$(cat $O/files.pid 2>/dev/null)
	st=$(awk '{print $3}' /proc/$FP/stat 2>/dev/null)      # (a Files that ended and was not waited for is a zombie: Z)
	if [ -n "$FP" ] && [ -n "$st" ] && [ "$st" != Z ]; then echo running > $O/files.state; kill $FP; else echo ended > $O/files.state; fi
	kill $LP $WP 2>/dev/null
}
titles() { sed -n "/^hh: window/p" $1; }      # (the window list printed by "info")
run blank ""
O=$T/blank
L=$(sed -n 's/^listed //p' $O/files.log | tr '\n' ' ')
echo "$L" | grep -q "a.vxd" && echo "$L" | grep -q "b.txt" && echo "$L" | grep -q "sub" && ! echo "$L" | grep -q "pic.png" \
	&& ok "blank: Files opened by Open lists folders and documents only ($L)" || bad "blank: what Files listed: $L"
grep -q "launch files $O/root/run/vwriter/open-" $O/launch.log && ok "blank: Open starts Files with Writer's socket" || bad "blank: launch log: $(cat $O/launch.log)"
grep -q "Files picked $O/home/Documents/a.vxd (opened here)" $O/vw.log && ok "blank: the document opens in the blank window" || bad "blank: Writer log: $(tail -3 $O/vw.log)"
[ "$(grep -c "launch writer" $O/launch.log)" = 0 ] && ok "blank: no other Writer is started" || bad "blank: $(grep "launch writer" $O/launch.log)"
[ "$(tail -n 3 $O/hh.log | grep -c "^hh: window 'a.vxd - Writer'")" = 1 ] && ! tail -n 3 $O/hh.log | grep -q "^hh: window 'Files'" \
	&& ok "blank: at the end one window: 'a.vxd - Writer'" || bad "blank: windows at the end: $(tail -n 3 $O/hh.log | tr '\n' ' ')"
[ "$(cat $O/files.state)" = ended ] && ok "blank: Files ended" || bad "blank: Files is $(cat $O/files.state)"
run writing "hello"
O=$T/writing
grep -q "Files picked $O/home/Documents/a.vxd (a new window)" $O/vw.log && grep -q "^launch writer $O/home/Documents/a.vxd\$" $O/launch.log \
	&& ok "writing: a new Writer is asked for with the document" || bad "writing: Writer log $(tail -2 $O/vw.log); launch log $(cat $O/launch.log | tr '\n' ' ')"
[ "$(cat $O/files.state)" = ended ] && ok "writing: Files ended" || bad "writing: Files is $(cat $O/files.state)"
tail -n 3 $O/hh.log | grep -q "^hh: window 'Untitled \* - Writer'" && ! tail -n 3 $O/hh.log | grep -q "^hh: window 'Files'" \
	&& ok "writing: this window keeps its text ('Untitled *')" || bad "writing: windows at the end: $(tail -n 3 $O/hh.log | tr '\n' ' ')"
run spaces "   "
O=$T/spaces
grep -q "(opened here)" $O/vw.log && ok "spaces: only spaces and an empty line count as blank" || bad "spaces: Writer log $(tail -2 $O/vw.log)"
run gone "" kill
O=$T/gone
grep -q "Writer did not answer" $O/files.log && grep -q "^launch writer $O/home/Documents/a.vxd\$" $O/launch.log && [ "$(cat $O/files.state)" = ended ] \
	&& ok "gone: Writer closed meanwhile: Files starts a Writer with the document and ends" || bad "gone: files log $(tail -2 $O/files.log); launch log $(cat $O/launch.log | tr '\n' ' '); Files $(cat $O/files.state)"
ls $T/blank/root/run/vwriter/open-* $T/writing/root/run/vwriter/open-* $T/spaces/root/run/vwriter/open-* >/dev/null 2>&1 && bad "a socket was left behind" || ok "Writer removes its socket when it ends"
grep -l "Sanitizer\|runtime error" $T/*/vw.log $T/*/files.log 2>/dev/null && bad "sanitizer reports" || ok "no sanitizer reports"
echo "$pass passed, $fail failed (files in $T)"
[ $fail = 0 ]
