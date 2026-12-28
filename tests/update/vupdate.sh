#!/bin/bash
# vupdate (core/update) from the list to the restart, on a made-up system with small packages, a made-up server, boot partition and boot menu.
# Nothing of this computer is changed. About 45 seconds.
#   usage (root): VSTORE=FILE VX=FILE bash tests/update/vupdate.sh [update|parts]     the built desktop/vapps/vstore and vx/vx (0.7 or newer);
#                                                                  one half of it only (parts: what happens when a part of the PC was changed)
set -u
if [ $# = 0 ]; then
	bash "$0" parts > "/run/vupdate-test.$$" 2>&1 & bash "$0" update; a=$?
	wait $!; b=$?; cat "/run/vupdate-test.$$"; rm -f "/run/vupdate-test.$$"; exit $((a + b))
fi
R0=$(cd "$(dirname "$0")/../.." && pwd); VSTORE=${VSTORE:-/usr/bin/vstore} VX=${VX:-/usr/bin/vx}
T=$(mktemp -d /var/tmp/vupdate-test.XXXXXX); chmod 755 "$T"
SERVER=
trap '[ -z "$SERVER" ] || kill $SERVER; rm -rf "$T"' EXIT
pass=0 bad=0
same() { if [ "$1" = "$2" ]; then pass=$((pass + 1)); echo "ok   $3"; else bad=$((bad + 1)); printf 'FAIL %s\n  got  %s\n  want %s\n' "$3" "$1" "$2"; fi; }
has() { case $1 in *"$2"*) pass=$((pass + 1)); echo "ok   $3" ;; *) bad=$((bad + 1)); printf 'FAIL %s\n  got  %s\n  want ...%s...\n' "$3" "$1" "$2" ;; esac; }

mkdir "$T/bin"; ln -s "$VX" "$T/bin/vx"; printf '#!/bin/sh\ncat "%s/vcomp" 2>/dev/null\n' "$T" > "$T/bin/pidof"; chmod 755 "$T/bin/pidof"; echo 77 > "$T/vcomp"
 export PATH=$T/bin:$PATH

# ---- small packages: NAME VERSION DEVICE [LINES OF THE BUILD]
mkdir -p "$T/boot" "$T/p"
b() {
	d=$T/r/$1-$2-$3; mkdir -p "$d" "$T/p/$3"
	printf 'name = %s\nversion = %s\nrelease = 1\nstrip = no\n' "$1" "$2" > "$d/info"
	printf 'mkdir -p "$DEST/usr/share/t"; echo %s > "$DEST/usr/share/t/%s"\n%s\n' "$2-$3" "$1" "${4:-}" > "$d/build"
	printf 'DEVICE = %s\nCFLAGS = -O2\n' "$3" > "$T/$3.conf"
	vx build "$d" --bootstrap "$T/boot" --flags "$T/$3.conf" --out "$T/p/$3" --work "$T/w-$1-$2-$3" --cache "$T/c-$1-$2-$3" > "$d.log" 2>&1 || { echo "build $1: $(tail -3 "$d.log")"; exit 1; }
}
unlock='mkdir -p "$DEST/usr/lib/voidix"; echo unlock > "$DEST/usr/lib/voidix/vunlock"'
icd() { echo 'mkdir -p "$DEST/usr/share/vulkan/icd.d"'; for m; do echo "echo x > \"\$DEST/usr/share/vulkan/icd.d/${m}_icd.x86_64.json\""; done; }      # (makers in Mesa)
b base 1 generic "$unlock" & b mesa 1 generic "$(icd intel radeon nouveau)" & b mine 1 generic & b old 1 generic & b quick 1 generic & b quick 1 zen9 &
b base 2 generic "$unlock 2" & b mesa 2 generic "$(icd intel radeon nouveau)" & b mesa 2 amdonly "$(icd radeon)" & b mesa 2 nvidiaonly "$(icd nouveau)" & b decoder 1 generic & b added 1 generic & b other 5 generic & b base 3 generic "$unlock 3" & b quick 1 galaxybook5pro & wait
[ "$(find "$T/p" -name '*.vx' | wc -l)" = 15 ] || { echo "packages missing"; exit 1; }

# ---- the made-up computer
S=$T/root; G=$S/var/lib/vx/generations
system() {
	rm -rf "$S"; mkdir -p "$S" "$T/one" "$S/etc/voidix" "$S/run/vshell"; : > "$S/etc/voidix/desktop"; python3 -I -c 'import socket,sys,os; os.chdir(sys.argv[1]); socket.socket(socket.AF_UNIX).bind("ctl")' "$S/run/vshell"; rm -rf "$T/one"; mkdir -p "$T/one"
	vx --root "$T/one" install --nodeps "$T"/p/generic/{base,mesa,mine,old,quick}-1-1.vx > /dev/null
	mkdir -p "$G" "$S/var/lib/voidix/pc" "$S/var/cache"
	mv "$T/one/usr" "$G/1"; ln -s var/lib/vx/generations/1 "$S/usr"
	mkdir -p "$G/1/lib/firmware/amdgpu"; echo fw > "$G/1/lib/firmware/amdgpu/navi10_sos.bin"
	printf 'current = 1\nprevious = 0\ntries = 0\n' > "$S/var/lib/vx/boot"
	echo CONFIG_DRM_AMDGPU=y > "$S/var/lib/voidix/pc/kernel.config"; echo "ucode amd-ucode/u.bin" > "$S/var/lib/voidix/pc/firmware.list"; echo quiet > "$S/var/lib/voidix/pc/cmdline"
	rm -rf "$T/esp" "$T/vars"; mkdir -p "$T/esp/EFI/BOOT" "$T/vars"; echo "first kernel" > "$T/esp/EFI/BOOT/BOOTX64.EFI"
	python3 -I "$R0/core/update/bootentry.py" --efivars "$T/vars" $PART > /dev/null
}
A=11111111-2222-3333-4444-555555555555; PART="--guid $A --part 1 --start 2048 --size 2097152"
mkdir -p "$T"/sys/bus/pci/devices/{0,1} "$T"/sys/bus/pci/drivers/{amdgpu,snd_hda_intel} "$T/lib"
echo 0x030000 > "$T/sys/bus/pci/devices/0/class"; echo 0x1002 > "$T/sys/bus/pci/devices/0/vendor"; ln -s ../../drivers/amdgpu "$T/sys/bus/pci/devices/0/driver"
echo 0x040300 > "$T/sys/bus/pci/devices/1/class"; ln -s ../../drivers/snd_hda_intel "$T/sys/bus/pci/devices/1/driver"
openssl genpkey -algorithm ed25519 -out "$T/key" 2>/dev/null; openssl pkey -in "$T/key" -pubout -out "$T/lib/update.pub"; openssl genpkey -algorithm ed25519 -out "$T/other" 2>/dev/null
cp "$R0/core/update/bootentry.py" "$R0/core/update/parts.py" "$T/lib/"
printf '#!/bin/sh\n[ -f "%s/lacks" ] || exit 0\nif [ "$1" = --list ]; then echo steam; else rm "%s/lacks"; fi\n' "$T" "$T" > "$T/bin/fitapps"; printf '#!/bin/sh\necho "$1" >> "%s/told"\n' "$T" > "$T/bin/tell"; chmod 755 "$T"/bin/fitapps "$T"/bin/tell

# ---- the server: files with ranges, and /cut/ breaks off after half of the file the first time
W=$T/www; mkdir -p "$W/latest/download" "$W/download/u"
cat > "$T/server.py" <<'P'
import http.server, os, sys, re
seen = set()
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(s):
        p = os.path.join(sys.argv[1], s.path.lstrip("/"))
        open(sys.argv[1] + ".log", "a").write("%s %s\n" % (s.path, s.headers.get("Range", "-")))
        if not os.path.isfile(p): return s.send_error(404)
        d = open(p, "rb").read(); at = int(re.match(r"bytes=(\d+)-", s.headers.get("Range", "bytes=0-")).group(1))
        if at >= len(d) and at: return s.send_error(416)
        s.send_response(206 if at else 200); s.send_header("Content-Length", str(len(d) - at))
        if at: s.send_header("Content-Range", "bytes %d-%d/%d" % (at, len(d) - 1, len(d)))
        s.end_headers(); d = d[at:]
        if "cut" in p and p not in seen: seen.add(p); d = d[:len(d) // 2]
        s.wfile.write(d); s.close_connection = True
    def log_message(s, *a): pass
h = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H); open(sys.argv[2], "w").write(str(h.server_port)); h.serve_forever()
P
python3 -I "$T/server.py" "$W" "$T/port" & SERVER=$!
for _ in $(seq 50); do [ -s "$T/port" ] && break; sleep 0.1; done

line() { cp "$1" "$W/download/u/$2"; echo "package = $3 $(stat -c %s "$1") $(sha256sum < "$1" | cut -c1-64) u/$2"; }
index() {          # SERIAL [KEY]: the lines on the input, signed
	{ printf 'voidix-update\nformat = 1\nname = m%s\nserial = %s\ndate = 2026-12-27\nnews = Something new\nnews = And more\n' "$1" "$1"; cat; } > "$W/latest/download/index"
	openssl pkeyutl -sign -inkey "${2:-$T/key}" -rawin -in "$W/latest/download/index" -out "$W/latest/download/index.sig"
}
v() { env VUPDATE_ROOT="$S" VUPDATE_BASE="http://127.0.0.1:$(cat "$T/port")" VUPDATE_LIB="$T/lib" VUPDATE_FETCH="$VSTORE fetch" VUPDATE_CPU="${CPU:-zen9}" SYS="$T/sys" PROC="$T/proc" VUPDATE_FITAPPS="$T/bin/fitapps" VUPDATE_NOTIFY="$T/bin/tell" VUPDATE_PATH="${VP:-$T/bin:/usr/bin}" \
	VUPDATE_ESP="$T/esp" VUPDATE_PART="$PART" VUPDATE_EFIVARS="$T/vars" CMDLINE="${CMD:-quiet voidix.disk=0-0 voidix.esp=1234-ABCD}" HOT="${HOT:-88}" VUPDATE_WAIT=2 VUPDATE_HOLD="${HOLD:-0.2}" sh "$R0/core/update/vupdate" "$@" 2>&1; }
st() { sed -n "s/^$1 //p" "$S/run/vupdate/status"; }
cur() { sed -n 's/^current = //p' "$S/var/lib/vx/boot"; }
t() { cat "$G/$(cur)/share/t/$1" 2>/dev/null || echo none; }

base() {
	line "$T/p/generic/base-2-1.vx" base-2.vx "base 2-1 -"
	line "$T/p/generic/mesa-2-1.vx" mesa-2.vx "mesa 2-1 -"
	line "$T/p/amdonly/mesa-2-1.vx" mesa-2.amd.vx "mesa 2-1 gpu:amd"
	line "$T/p/generic/other-5-1.vx" other-5.vx "other 5-1 -"
	line "$T/p/generic/added-1-1.vx" added-1.vx "added 1-1 -"
	line "$T/p/generic/quick-1-1.vx" quick-1.vx "quick 1-1 -"
	line "$T/p/zen9/quick-1-1.vx" quick-1.zen9.vx "quick 1-1 cpu:zen9"
	echo "package = base 9-1 cpu:zen8 5 0 u/none.vx"
	echo "add = added"; echo "remove = old"
}
# ---- a new kernel. The real update-kernel.sh, with a compiler that only pretends.
K=$T/kit; mkdir -p "$K/repo/install" "$K/repo/kernel" "$K/firmware/amd-ucode" "$K/tools/bin"
cp "$R0/install/update-kernel.sh" "$R0/install/cool.sh" "$R0"/install/common*.config "$K/repo/install/"; echo LINUX=linux-9.9 > "$K/repo/kernel/build.sh"; echo u > "$K/firmware/amd-ucode/u.bin"
cat > "$K/repo/install/build-kernel.sh" <<'B'
[ "$(cat "$2")" = "unlock 2" ] || [ "$(cat "$2")" = unlock ] || exit 1
[ "$3 $5" = "0-0 1234-ABCD" ] && [ -f "$WORK/firmware/thispc/amd-ucode/u.bin" ] && [ -s "$WORK/sources/linux-9.9.tar.xz" ] || exit 1
[ ! -e "$WORK/../../fail" ] || { echo no; exit 1; }
mkdir -p "$(dirname "$4")/initramfs"; echo "file /usr/lib/firmware/amdgpu/navi10_sos.bin x 0644 0 0" > "$(dirname "$4")/initramfs/initramfs.list"
for i in 1 2 3; do echo "  CC      x$i.o"; sleep 0.4; done > "$(dirname "$4")/kernel-build.log"
echo "second kernel: $(tr '\n' ' ' < "$1/cmdline")" > "$4"
cp "$1/kernel.config" "$WORK/../../built.config"; cp "$1/firmware.list" "$WORK/../../built.firmware"
B
cat > "$K/repo/install/options.sh" <<'B'
[ "$(cat "$1/modules")" = "Module amdgpu" ] && [ "$(cat "$3")" = amdgpu/navi10_sos.bin ] && [ "$(cat "$4")" = "all drivers" ] && [ "$TOOLS" ] && [ -s "$2/sources/linux-9.9.tar.xz" ] || exit 1
echo CONFIG_FRESH=y > "$1/kernel.config"; printf 'ucode amd-ucode/u.bin\nucode amd-ucode/not-there.bin\n' > "$1/firmware.list"
B
echo "all drivers" > "$K/stick.config"
tar -C "$K" -cf "$T/kernel-kit.tar" .; echo source > "$W/download/u/linux-9.9.tar.xz"
kernel() {
	cp "$T/kernel-kit.tar" "$W/download/u/"
	echo "kernel = $1 9.9 $(stat -c %s "$T/kernel-kit.tar") $(sha256sum < "$T/kernel-kit.tar" | cut -c1-64) u/kernel-kit.tar"
	echo "kernel-source = 7 $(printf 'source\n' | sha256sum | cut -c1-64) http://127.0.0.1:$(cat "$T/port")/download/u/linux-9.9.tar.xz"
}
menu() { python3 -I - "$T/vars" "$R0/core/update" <<'P'
import struct, sys
sys.path.insert(0, sys.argv[2]); import bootentry as b
v = b.Vars(sys.argv[1]); name = lambda n: b.parse(v.read("Boot%04X" % n))[0]; l = lambda r: struct.unpack("<%dH" % (len(r) // 2), r)
print(", ".join(name(n) for n in l(v.read("BootOrder"))) + " / " + ", ".join(name(n) for n in l(v.read("BootNext") or b"")))
P
}
if [ "$1" = update ]; then
system
same "$(line "$T/p/generic/base-1-1.vx" b1.vx "base 1-1 -" | index 1; v check | tail -1)" "Voidix is up to date (m1)." "nothing new"
base | index 2
out=$(v check); has "$out" "4 programs." "a new list: base, mesa, added, and quick made for this processor"
same "$(st state) $(st programs) $(st kernel) $(st news | head -1)" "available 4 no Something new" "Settings gets the same"
same "$(cur)$(echo n | v > /dev/null; cur)" 11 "answered with no: nothing happens"
out=$(v install); has "$out" "It starts at the next restart" "installed"
same "$(cur) $(sed -n 's/^previous = //p' "$S/var/lib/vx/boot")" "3 1" "the next start has the new version, the running one is the fallback"
same "$(t base) $(t mesa) $(t added) $(t quick)" "2-generic 2-amdonly 1-generic 1-zen9" "the right files, for this card and processor"
same "$(t mine) $(t old) $(t other)" "1-generic none none" "private packages stay, old ones go, others are not added"
same "$(cat "$S/usr/share/t/base") $(cat "$G/3/lib/firmware/amdgpu/navi10_sos.bin")" "1-generic fw" "the running system is as it was, and the PC's firmware is in the new one"
same "$(cut -d' ' -f1,2 "$S/var/lib/voidix/kits")" "3 m2" "Settings, About knows its name"
same "$(v check | tail -1)" "Voidix m2 is installed. It starts at the next restart." "before the restart"
same "$(ls "$S/var/cache/voidix-update")" "$(printf 'index\nindex.sig')" "the downloads are gone"
v undo > /dev/null; same "$(cur)" 1 "undo"


# ---- the right version for every processor
system; { base; echo "processor = zen9 zen9mobile zen10"; } | index 2; CPU=zen9mobile v install > /dev/null
same "$(t quick)" "1-zen9" "a processor that gets the same as another kind"
ln -sfn "var/lib/vx/generations/$(cur)" "$S/usr"; same "$(CPU=zen9mobile v check | tail -1)" "Voidix is up to date (m2)." "it is not offered again"
system; { base; echo "processor = zen9 zen9mobile zen10"; } | index 2; CPU=zen v install > /dev/null; same "$(t quick) $(t base)" "1-generic 2-generic" "a processor that nobody knows: the general programs"
mkdir -p "$T/sys/class/dmi/id"; echo 940XHA-KG2UK > "$T/sys/class/dmi/id/product_name"
system; { base; line "$T/p/galaxybook5pro/quick-1-1.vx" quick-1.own.vx "quick 1-1 dev:galaxybook5pro"; line "$T/p/amdonly/mesa-2-1.vx" both.vx "quick 1-1 cpu:zen9,gpu:amd"; } | index 2; v install > /dev/null
same "$(t quick)" "1-galaxybook5pro" "a computer with versions of its own gets those, not the ones of its processor"
ln -sfn "var/lib/vx/generations/$(cur)" "$S/usr"; same "$(v check | tail -1)" "Voidix is up to date (m2)." "and keeps them"
rm -r "$T/sys/class"; mkdir -p "$T/sys/firmware/dmi/tables"; printf 'x\0MAKER\000940XHA-KG2UK\0y' > "$T/sys/firmware/dmi/tables/DMI"
same "$(v check | tail -1)" "Voidix is up to date (m2)." "also when only the firmware's own table names it"
rm -r "$T/sys/firmware"; has "$(v check)" "1 program" "(on another computer it would be offered)"

# ---- what must not work
system; base | index 3 "$T/other"; has "$(v install)" "not signed by Voidix" "a list with another signature"
base | index 3; echo "add = mine" >> "$W/latest/download/index"; has "$(v install)" "not signed by Voidix" "a list that was changed"
base | index 3; v check > /dev/null; base | index 2; has "$(v install)" "older than the one seen before" "an old list, sent again"
base | index 4; printf x >> "$W/download/u/base-2.vx"; has "$(v install)" "vupdate:" "a file that is longer than it should be"
base | index 5; printf 'xxxx' | dd of="$W/download/u/mesa-2.amd.vx" bs=1 seek=60 conv=notrunc 2>/dev/null; has "$(v install)" "was damaged on the way" "a file with other bytes"
echo "package = base 7-1 - 5 0 ../../x" | index 6; has "$(v install)" "cannot be read" "a path that leads elsewhere"
base | index 7; rm -rf "$W/download/u/added-1.vx" "$S/var/cache/voidix-update/files"; has "$(v install)" "vupdate:" "a file that is not there"
same "$(cur) $(t base) $(st state)" "1 1-generic failed" "after all of that nothing has changed"
echo broken > "$T/x.vx"; line "$T/x.vx" base-8.vx "base 8-1 -" | index 8; has "$(v install)" "Voidix stays as it is" "a package that is none"
same "$(cur)" 1 "and still nothing"

# ---- a connection that breaks
: > "$W.log"; system; cp "$T/p/generic/base-2-1.vx" "$T/cut.vx"; line "$T/cut.vx" cut-base.vx "base 2-1 -" | index 9; v install > /dev/null
same "$(t base)" "2-generic" "a download that breaks off is finished"
same "$(grep -c 'cut-base.vx bytes=[1-9]' "$W.log")" 1 "from where it stopped"

rm -rf "$R0/core/update/__pycache__"
system; { base; kernel k9; } | index 10
out=$(v check); has "$out" "4 programs and a new kernel, 9.9." "a new kernel is announced"
out=$(v install); has "$out" "It starts at the next restart" "programs and kernel installed"
same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI"; cat "$T/esp/EFI/voidix/next.efi")" "$(printf 'first kernel\nsecond kernel: quiet voidix.kernel=k9 ')" "the old kernel is still the normal one"
same "$(menu)" "Voidix / Voidix (new kernel)" "the PC starts the new one once"
built() { cat "$S/var/cache/voidix-update/built.config"; }
same "$(built | head -1) $(built | grep -c -x -e CONFIG_EFI_DXE_MEM_ATTRIBUTES=y -e CONFIG_MITIGATION_RETBLEED=y)" "CONFIG_DRM_AMDGPU=y 2" "no list of drivers: the options of the installation, and what every PC gets now"
same "$(v check | tail -1)" "Voidix m10 is installed. It starts at the next restart." "it is not offered a second time"
cp -a "$S" "$T/root3"; cp -a "$T/esp" "$T/esp3"; cp -a "$T/vars" "$T/vars3"; cp -a "$S" "$T/root2"; cp -a "$T/esp" "$T/esp2"; cp -a "$T/vars" "$T/vars2"
CMD="quiet voidix.kernel=k9" v started > /dev/null
same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI" "$T/esp/EFI/voidix/previous.efi")" "$(printf 'second kernel: quiet voidix.kernel=k9 \nfirst kernel')" "it started: now it is the normal one, and the old one is kept"
same "$(menu) $(ls "$T/esp/EFI/voidix")" "Voidix, Voidix (previous kernel) /  previous.efi" "the boot menu has both"
same "$(cat "$S/var/lib/voidix/kernel") $(ls "$S/var/lib/voidix" | grep -c trial)" "k9 0" "and Voidix knows it"
ln -sfn "var/lib/vx/generations/$(cur)" "$S/usr"; same "$(v check | tail -1)" "Voidix is up to date (m10)." "after the restart everything is up to date"
rm -rf "$S" "$T/esp" "$T/vars"; mv "$T/root2" "$S"; mv "$T/esp2" "$T/esp"; mv "$T/vars2" "$T/vars"
CMD="quiet" v started > /dev/null
same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI") $(ls "$T/esp/EFI/voidix") $(menu)" "first kernel  Voidix / " "it did not start: the old one stays, the new one is gone"
has "$(v check)" "was tried on this computer, but it did not start, or was switched off too soon" "it is not offered again, and it says why"
# Its start is cut short (by a click: `again`, from vinit), or the PC goes off while it is made the normal one.
back() { rm -rf "$S" "$T/esp" "$T/vars"; cp -a "$T/root3" "$S"; cp -a "$T/esp3" "$T/esp"; cp -a "$T/vars3" "$T/vars"; rm -f "$T"/vars/BootNext-*; }   # (the firmware took that)
kept() { same "$(head -c 13 "$T/esp/EFI/BOOT/BOOTX64.EFI"), $(head -c 12 "$T/esp/EFI/voidix/previous.efi"), $(ls "$T/esp/EFI/voidix"), $(menu), $(cat "$S/var/lib/voidix/kernel") $(ls "$S/var/lib/voidix" | grep -c kernel-)" \
	"second kernel, first kernel, previous.efi, Voidix, Voidix (previous kernel) / , k9 0" "$1"; }
back; CMD="quiet voidix.kernel=k9" v again > /dev/null
same "$(menu) $(ls "$S/var/lib/voidix" | grep -c kernel-trial)" "Voidix / Voidix (new kernel) 1" "cut short by a click: the PC takes the new kernel once more"
CMD="quiet voidix.kernel=k9" v started > /dev/null; kept "and that start keeps it"
same "$(CMD="quiet voidix.kernel=k9" v again) $(menu)" " Voidix, Voidix (previous kernel) / " "a click later on changes nothing"
back; same "$(CMD=quiet v again) $(menu)" " Voidix / " "a click while the old kernel runs does not bring the new one back"
back; echo "works = yes" >> "$S/var/lib/voidix/kernel-trial"; CMD=quiet v started > /dev/null; kept "off before the boot partition was changed: the next start does that"
back; echo "works = yes" >> "$S/var/lib/voidix/kernel-trial"; cp "$T/esp/EFI/BOOT/BOOTX64.EFI" "$T/esp/EFI/voidix/previous.efi"; cp "$T/esp/EFI/voidix/next.efi" "$T/esp/EFI/BOOT/BOOTX64.EFI"
CMD="quiet voidix.kernel=k9" v started > /dev/null; kept "off right after it became the normal one: the old kernel is still the one before"
back; echo "works = yes" >> "$S/var/lib/voidix/kernel-trial"; echo x >> "$T/esp/EFI/voidix/next.efi"; CMD=quiet v started > /dev/null
same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI") $(sed -n 's/^why = //p' "$S/var/lib/voidix/kernel-failed")" "first kernel its file on the boot partition changed" "a damaged file never becomes the normal kernel"
# It starts, but something of this computer does not work with it (m103 on the first real PC: no firmware, so no graphics driver).
bad_start() {          # WHAT-IT-SAYS NAME: the new kernel runs, and the code on the input breaks something
	rm -rf "$S" "$T/esp" "$T/vars"; cp -a "$T/root3" "$S"; cp -a "$T/esp3" "$T/esp"; cp -a "$T/vars3" "$T/vars"
	CMD="quiet voidix.kernel=k9" v started > /dev/null
	same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI") $(ls "$T/esp/EFI/voidix") $(menu)" "first kernel  Voidix / " "$2: the old kernel stays the normal one"
	has "$(v check)" "$1" "$2: it says so"
}
mv "$T/sys/bus/pci/devices/0/driver" "$T/driver"; bad_start "it had no driver for the graphics card" "no graphics driver"; mv "$T/driver" "$T/sys/bus/pci/devices/0/driver"
mv "$T/sys/bus/pci/devices/1/driver" "$T/driver"; bad_start "it had no driver for the sound card" "no sound driver"; mv "$T/driver" "$T/sys/bus/pci/devices/1/driver"
( sleep 0.8; echo 78 > "$T/vcomp" ) & HOLD=2 bad_start "the desktop did not appear with it" "a desktop that stops again"; wait $!; echo 77 > "$T/vcomp"
rm "$T/root3/run/vshell/ctl"; bad_start "the desktop did not appear with it" "no desktop"

# The options are worked out afresh from the list of drivers. A kernel is new only when its name is newer than the one that the PC has.
system; echo "Module amdgpu" > "$S/var/lib/voidix/pc/modules"; echo 9.9-202612262130 > "$S/var/lib/voidix/kernel"
{ base; kernel 9.9-202612262130; } | index 11; has "$(v check)" "4 programs." "the kernel that the stick brought is not built again"
{ base; kernel 9.9-202612262129; } | index 11; has "$(v check)" "4 programs." "nor an older one"
{ base; kernel 9.9-202612262131; } | index 11; has "$(v install)" "It starts at the next restart" "a newer one is"
same "$(built) $(cat "$S/var/cache/voidix-update/built.firmware")" "CONFIG_FRESH=y ucode amd-ucode/u.bin" "with options that are worked out afresh, and the processor updates that there are"
system; echo "Module other" > "$S/var/lib/voidix/pc/modules"; { base; kernel k9; } | index 11; v install > /dev/null
same "$(built | head -1)" "CONFIG_DRM_AMDGPU=y" "if that does not work: the options of the installation"
system; { base; kernel k9; } | index 11; mkdir -p "$S/var/cache/voidix-update"; touch "$S/var/cache/voidix-update/fail"; out=$(v install)
has "$out" "could not be built. The old one stays. The programs are updated." "a kernel that cannot be built"
same "$(t base) $(cat "$T/esp/EFI/BOOT/BOOTX64.EFI") $(ls "$T/esp/EFI") $(menu)" "2-generic first kernel BOOT Voidix / " "the boot partition was not touched"
rm "$S/var/lib/voidix/pc/kernel.config"; same "$(v check | tail -1)" "Voidix m11 is installed. It starts at the next restart." "a computer without a record of its hardware gets only the programs"

# ---- in the background, as Settings does it
system; base | index 12; v start install; for _ in $(seq 100); do [ "$(st state)" = restart ] && break; sleep 0.1; done
same "$(st state) $(t base)" "restart 2-generic" "in the background"
system; base | index 13; exec 8> /dev/null; mkdir -p "$S/run/vupdate"; ( flock 9; sleep 3 ) 9> "$S/run/vupdate/lock" & sleep 0.3
has "$(v install)" "running already" "only one at a time"; wait $!
fi

if [ "$1" = parts ]; then
# ---- a part of the PC was changed. The table of drivers, the firmware package and the parts are small ones; tests/update/parts.py has the real table.
cat > "$K/repo/install/options.sh" <<'B'
[ ! -e "$2/../../fail" ] || exit 1
cp "$1/modules" "$2/../../built.modules"; cp "$3" "$2/../../built.names"
echo CONFIG_FRESH=y > "$1/kernel.config"; printf 'ucode amd-ucode/u.bin\n' > "$1/firmware.list"
B
sed -i 's,^mkdir -p "$(dirname "$4")/initramfs".*,mkdir -p "$(dirname "$4")/initramfs"; (cd "$WORK/firmware/thispc" \&\& find . -type f | sed "s#^\\.\\(.*\\)#file /usr/lib/firmware\\1 x 0644 0 0#") > "$(dirname "$4")/initramfs/initramfs.list",' "$K/repo/install/build-kernel.sh"
tar -C "$K" -cf "$T/kernel-kit.tar" .
mkdir -p "$T/fw/usr/lib/firmware/amdgpu"; echo new | zstd -q > "$T/fw/usr/lib/firmware/amdgpu/navy_ce.bin.zst"; echo no | zstd -q > "$T/fw/usr/lib/firmware/amdgpu/other_ce.bin.zst"; tar -C "$T/fw" --zstd -cf "$W/download/u/fw.pkg.tar.zst" usr
printf '%s\t' kernel 9.9 | sed 's/\t$/\n/' > "$T/table"
{ printf 'module\tamdgpu\tgraphics\t-\nmodule\tnouveau\tgraphics\t-\nmodule\tsnd_hda_intel\tsound\t-\nalias\tamdgpu\tpci:v00001002d*sv*sd*bc03sc*i*\nalias\tnouveau\tpci:v000010DEd*sv*sd*bc03sc*i*\nalias\tsnd_hda_intel\tpci:v*d*sv*sd*bc04sc03i00*\n'
  printf 'firmware\tamdgpu\tamdgpu/navi10_ce.bin\tamdgpu/navy_ce.bin\tamdgpu/other_ce.bin\nchip\tamdgpu\t731f\tamdgpu/navi10_\nchip\tamdgpu\t73df\tamdgpu/navy_\n'
  printf 'package\t%s\t%s\t%s\tamdgpu/\n' "$(stat -c %s "$W/download/u/fw.pkg.tar.zst")" "$(sha256sum < "$W/download/u/fw.pkg.tar.zst" | cut -c1-64)" "http://127.0.0.1:$(cat "$T/port")/download/u/fw.pkg.tar.zst"; } >> "$T/table"
zstd -q -f "$T/table" -o "$W/download/u/drivers.zst"
table() { echo "drivers = $(stat -c %s "$W/download/u/drivers.zst") $(sha256sum < "$W/download/u/drivers.zst" | cut -c1-64) u/drivers.zst"; }
card() {          # VENDOR DEVICE DRIVER (- none)
	local d=$T/sys/bus/pci/devices/0; echo "0x$1" > "$d/vendor"; echo "0x$2" > "$d/device"; echo "pci:v0000${1^^}d0000${2^^}sv00000000sd00000000bc03sc00i00" > "$d/modalias"
	rm -f "$d/driver"; [ "$3" = - ] || ln -s "../../drivers/$3" "$d/driver"
}
cpu() { mkdir -p "$T/proc"; printf 'processor\t: 0\nvendor_id\t: AuthenticAMD\ncpu family\t: %s\nmodel\t\t: %s\nmodel name\t: %s\nstepping\t: 0\n\nprocessor\t: 1\n' "$1" "$2" "$3" > "$T/proc/cpuinfo"; }
echo "pci:v00001022d00001487sv00000000sd00000000bc04sc03i00" > "$T/sys/bus/pci/devices/1/modalias"; echo 0x1022 > "$T/sys/bus/pci/devices/1/vendor"; echo 0x1487 > "$T/sys/bus/pci/devices/1/device"
home() {          # a PC that is up to date, with an AMD card, and knows its parts
	card 1002 731f amdgpu; cpu 23 113 "AMD Ryzen 5 3600 6-Core Processor"; system; rm -f "$T/told" "$T/lacks"
	printf 'Module Size\namdgpu 1 0 - bound\nsnd_hda_intel 1 0 - bound\n' > "$S/var/lib/voidix/pc/modules"; printf 'cpu\tAMD Ryzen 5 3600 6-Core, 12 threads\t\tok\n' > "$S/var/lib/voidix/pc/hardware.txt"
	echo 9.9-202612270000 > "$S/var/lib/voidix/kernel"; base | index 20; v install > /dev/null; restart; v started > /dev/null
	same_kernel | index 21
}
same_kernel() {          # the list of the version that the PC has, for a PC with other parts, too
	{ base; kernel 9.9-202612270000; table; line "$T/p/amdonly/mesa-2-1.vx" fit.amd.vx "mesa 2-1 gpu:amd" | sed 's/^package/fit/'; line "$T/p/nvidiaonly/mesa-2-1.vx" fit.nvidia.vx "mesa 2-1 gpu:nvidia" | sed 's/^package/fit/'
	  line "$T/p/generic/mesa-2-1.vx" fit.all.vx "mesa 2-1 -" | sed 's/^package/fit/'; line "$T/p/generic/decoder-1-1.vx" fit.decoder.vx "decoder 1-1 card:nvidia" | sed 's/^package/fit/'; }
}
restart() { ln -sfn "var/lib/vx/generations/$(cur)" "$S/usr"; }
pc=$S/var/lib/voidix/pc
home; same "$(VP=/nowhere v started; echo $?)" 0 "a start with the same parts needs no other program"
same "$(cut -f1,2 "$pc/parts" | head -1) $(wc -l < "$pc/parts")" "$(printf 'cpu\tzen9') 3" "the first start writes down the parts"
same "$(v check | tail -1) $(cat "$T/told" 2>/dev/null)" "Voidix is up to date (m21). " "the same parts: nothing to do, and nobody is told anything"
card 1002 73df -; v started > /dev/null; v started > /dev/null; same "$(cat "$T/told")" "download|New: AMD graphics card|Open Settings, Updates to fit Voidix to your computer" "another card of the same maker: the person is told, once"
out=$(v check); has "$out" "Voidix can be fitted to your computer: AMD graphics card." "it is offered, although Voidix itself is the newest"
same "$(st state) $(st fits), $(st only-fits), $(st programs), $(st news)" "available AMD graphics card, yes, 0, " "Settings gets that"
v install > /dev/null; same "$(cat "$T/esp/EFI/voidix/next.efi") $(cut -d' ' -f1 "$S/var/cache/voidix-update/built.modules" | tr '\n' ' ')" "second kernel: quiet voidix.kernel=9.9-202612270000.1  Module amdgpu snd_hda_intel " "the kernel is built again, with a name of its own"
same "$(sort "$S/var/cache/voidix-update/built.names" | tr '\n' ' ')" "amdgpu/navi10_sos.bin amdgpu/navy_ce.bin " "with the firmware of the new chip, and of no other"
same "$(v check | tail -1)" "Voidix m21 is installed. It starts at the next restart." "it is not offered twice"
cp -a "$S" "$T/root4"; cp -a "$T/esp" "$T/esp4"; cp -a "$T/vars" "$T/vars4"
card 1002 73df amdgpu; CMD="quiet voidix.kernel=9.9-202612270000.1" v started > /dev/null
same "$(cat "$S/var/lib/voidix/kernel") $(ls "$S/var/lib/voidix" | grep -c 'pc\.') $(grep -c 73DF "$pc/parts") $(cat "$G/$(cur)/lib/firmware/amdgpu/navy_ce.bin")" "9.9-202612270000.1 0 1 new" "it works: the record and the system have the new part"
same "$(v check | tail -1)" "Voidix is up to date (m21)." "and nothing is left to do"
{ base; kernel 9.9-202612270001; table; } | index 22; has "$(v install)" "It starts at the next restart" "a newer kernel comes as always"
same "$(sort "$S/var/cache/voidix-update/built.names" | tr '\n' ' ')" "amdgpu/navi10_sos.bin amdgpu/navy_ce.bin " "with the firmware of the part that came later"
rm -rf "$S" "$T/esp" "$T/vars"; mv "$T/root4" "$S"; mv "$T/esp4" "$T/esp"; mv "$T/vars4" "$T/vars"
card 1002 73df -; CMD="quiet voidix.kernel=9.9-202612270000.1" v started > /dev/null
same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI") $(ls "$S/var/lib/voidix" | grep -c 'pc\.')" "first kernel 0" "the new card has no driver with it, too: the old kernel stays"
same_kernel | index 22; out=$(v check); has "$out" "but it had no driver for the graphics card" "it says so"; has "$out" "up to date" "and does not try the same again"
{ base; kernel 9.9-202612270002; table; } | index 23; has "$(v check)" "a new kernel, 9.9" "with a newer kernel it does"
home; card 10de 2484 -; touch "$T/lacks"; out=$(v install); has "$out" "Voidix can be fitted to your computer: NVIDIA graphics card." "a card by another maker"
same "$(t mesa) $(t decoder) $(ls "$T/lacks" 2>/dev/null)" "2-nvidiaonly 1-generic " "the graphics programs for it, of the same version, what comes with them, and the drivers of apps"
same "$(cut -d' ' -f1 "$S/var/cache/voidix-update/built.modules" | tr '\n' ' ')" "Module snd_hda_intel nouveau " "its driver comes, and the old one goes"
home; mkdir -p "$T/sys/bus/pci/devices/2"; cp "$T"/sys/bus/pci/devices/0/{class,vendor,device,modalias} "$T/sys/bus/pci/devices/2/"; ln -s ../../drivers/amdgpu "$T/sys/bus/pci/devices/2/driver"; card 10de 2484 -; v install > /dev/null
same "$(t mesa) $(t decoder)" "2-generic 1-generic" "cards by two makers: the programs for all"; rm -r "$T/sys/bus/pci/devices/2"
home; card 10de 2484 nouveau; rm "$S/var/lib/voidix/pc/modules"; out=$(v install); has "$out" "Voidix can be fitted to your computer: graphics programs for NVIDIA." "a PC without a list of its drivers still gets the programs"
{ base; line "$T/p/generic/decoder-1-1.vx" fit.decoder.vx "decoder 1-1 card:amd" | sed 's/^package/fit/'; } | index 25; card 1002 731f amdgpu; system; v install > /dev/null; restart; { base; line "$T/p/generic/decoder-1-1.vx" fit.decoder.vx "decoder 1-1 card:amd" | sed 's/^package/fit/'; } | index 26
same "$(t decoder) $(v check | tail -1)" "1-generic Voidix is up to date (m26)." "what a maker's cards need besides Mesa comes also when Mesa fits"
home; cpu 25 33 "AMD Ryzen 7 5800X 8-Core Processor"; CPU=zen10 v started > /dev/null; same "$(cat "$T/told")" "download|New: AMD Ryzen 7 5800X 8-Core|Open Settings, Updates to fit Voidix to your computer" "another processor: the person is told"
{ base; kernel 9.9-202612270000; table; line "$T/p/galaxybook5pro/quick-1-1.vx" quick-1.zen10.vx "quick 1-1 cpu:zen10"; } | index 24; out=$(CPU=zen10 v install); has "$out" "Voidix can be fitted to your computer: AMD Ryzen 7 5800X 8-Core." "it is offered"
same "$(t quick) $(cat "$T/esp/EFI/voidix/next.efi")" "1-galaxybook5pro second kernel: quiet voidix.kernel=9.9-202612270000.1 " "programs and a kernel for that processor"
home; card 10de 2484 -; mkdir -p "$S/var/cache/voidix-update"; touch "$S/var/cache/voidix-update/fail"; out=$(v install); has "$out" "The drivers for the new parts could not be worked out" "options that cannot be worked out: no kernel without the new drivers"
same "$(cat "$T/esp/EFI/BOOT/BOOTX64.EFI") $(ls "$S/var/lib/voidix" | grep -c 'pc\.')" "first kernel 0" "and everything is as it was"
home; touch "$T/lacks"; mkdir -p "$S/var/apps"; echo "name = Steam" > "$S/var/apps/steam.app"; g=$(cur); out=$(v install); has "$out" "fitted to your computer: Steam's graphics driver." "only an app lacks its driver"
has "$out" "Nothing has to be restarted" "it gets it"; same "$(cur) $(st state)" "$g uptodate" "without a new system version"
fi
echo "vupdate $1: $pass passed, $bad failed"; [ $bad = 0 ]
