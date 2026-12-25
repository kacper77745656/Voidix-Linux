#!/bin/sh
# Make a laptop kit (build-kit-NAME.tar) from this repo.
#   usage: sh kit/make-kit.sh NAME "RECIPE..." "NOTE" ["PACKAGES-TO-REMOVE"]
#   example: sh kit/make-kit.sh m16a "voidix-desktop" "Writer: fix the title bar" ""
# NAME is the kit's name (m16a, later 1.1), RECIPE... the recipes to build and install (in this order; voidix-release is added), NOTE one or two lines for
# the README and the top of next.sh. Needs: the recipes' versions already raised (a changed recipe needs a new version).
# voidix-desktop, voidix-core and vx get their source archive made first (make dist, from this repo's code); voidix-apps too, with the
# catalogue of the Apps app (store/). Voidix's own apps are in voidix-apps: a kit with voidix-desktop needs it as well, after it.
# A new boot file too (2026-11-27): BOOT=path/BOOTX64.EFI BOOT_OLD=SHA256-OF-THE-ONE-ON-THE-LAPTOP BOOT_WHAT="why" sh kit/make-kit.sh ...
#   The kit then installs the packages first and the boot file after them (kit/boot-step.sh.in: keeps the old one next to it).
# Result: kit-out/build-kit-NAME.tar and kit-out/SHA256SUMS (kit-out/ is not in git). Run from the repo root.
set -e
NAME=$1; ROUND=$2; NOTE=$3; REMOVE=$4
[ -n "$NAME" ] && [ -n "$ROUND" ] && [ -n "$NOTE" ] || { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
case $NAME in *[!A-Za-z0-9._-]*|"") echo "bad kit name: $NAME"; exit 1;; esac
R=$(pwd)
[ -d "$R/recipes" ] && [ -d "$R/kit" ] || { echo "run this from the repo's top folder"; exit 1; }
OUTD=${KITOUT:-$R/kit-out}
mkdir -p "$OUTD"
field() { sed -n "s/^$2 *= *//p" "$R/recipes/$1/info" | head -1; }
# voidix-release (/usr/lib/os-release with this kit's name) is part of every kit: it goes in last, written for this kit.
case " $ROUND " in *" voidix-release "*) ;; *) ROUND="$ROUND voidix-release";; esac
stamp_release() {
	f=$R/recipes/voidix-release
	new=$(printf 'NAME="Voidix"\nPRETTY_NAME="Voidix %s"\nID=voidix\nVERSION="%s"\nVERSION_ID="%s"\nBUILD_ID="%s"\n' "$NAME" "$NAME" "$NAME" "$(date +%Y-%m-%d)")
	[ "$new" = "$(cat "$f/os-release")" ] && return 0
	printf '%s\n' "$new" > "$f/os-release"
	today=$(date +%Y.%m.%d)
	if [ "$(field voidix-release version)" = "$today" ]; then rel=$(( $(field voidix-release release) + 1 )); else rel=1; fi
	sum=$(sha256sum "$f/os-release" | cut -d' ' -f1)
	sed -i "s/^version *=.*/version     = $today/; s/^release *=.*/release     = $rel/; s/^sha256 *=.*/sha256      = $sum/" "$f/info"
}
# 1. Source archives of our own programs, and every recipe's local source files.
for r in $ROUND; do
	[ -f "$R/recipes/$r/info" ] && [ -f "$R/recipes/$r/build" ] || { echo "no recipe $r"; exit 1; }
	case $r in
	voidix-desktop)
		ver=$(sed -n 's/^VERSION *= *//p' "$R/desktop/Makefile")
		[ "$ver" = "$(field $r version)" ] || { echo "desktop/Makefile says VERSION $ver but recipes/voidix-desktop/info says $(field $r version): raise both together"; exit 1; }
		make -C "$R/desktop" dist >/dev/null
		sum=$(sha256sum "$R/recipes/voidix-desktop/voidix-desktop-$ver.tar.gz" | cut -d' ' -f1)
		sed -i "s/^sha256 *=.*/sha256      = $sum/" "$R/recipes/voidix-desktop/info" ;;
	voidix-apps)                                      # the desktop's source again (its apps) and the catalogue of Apps (store/)
		ver=$(sed -n 's/^VERSION *= *//p' "$R/desktop/Makefile"); f=$R/recipes/voidix-apps
		[ "$ver" = "$(field $r version)" ] || { echo "desktop/Makefile says VERSION $ver but recipes/voidix-apps/info says $(field $r version): raise both together"; exit 1; }
		make -C "$R/desktop" dist >/dev/null
		cp "$R/recipes/voidix-desktop/voidix-desktop-$ver.tar.gz" "$f/"
		sh "$R/store/pack.sh" "$f/store-catalog.tar.gz"
		a=$(sha256sum "$f/voidix-desktop-$ver.tar.gz" | cut -d' ' -f1) b=$(sha256sum "$f/store-catalog.tar.gz" | cut -d' ' -f1)
		awk -v a="$a" -v b="$b" '/^sha256 *=/ { n++; $0 = "sha256      = " (n == 1 ? a : b) } { print }' "$f/info" > "$f/info.new" && mv "$f/info.new" "$f/info" ;;
	voidix-release) stamp_release ;;
	voidix-core) make -C "$R/core" dist >/dev/null ;;
	vx)          make -C "$R/vx" dist >/dev/null ;;
	esac
	src=$(field $r source)
	case $src in
	*://*) ;;
	*) [ -f "$R/recipes/$r/$src" ] || { echo "recipe $r: its local source file $src is missing in recipes/$r"; exit 1; }
	   want=$(field $r sha256); have=$(sha256sum "$R/recipes/$r/$src" | cut -d' ' -f1)
	   [ "$want" = "$have" ] || { echo "recipe $r: $src does not match its sha256 ($have, the recipe says $want)"; exit 1; } ;;
	esac
done
# 2. The kit folder.
K=$(mktemp -d "${TMPDIR:-/tmp}/kit.XXXXXX")
trap 'rm -rf "${K:?}"' EXIT
mkdir -p "$K/recipes" "$K/devices"
cp "$R/kit/go.sh" "$R/kit/build-set.sh" "$R/kit/boot-part.sh" "$K/"
cp -a "$R/devices/galaxybook5pro" "$K/devices/"
for r in $ROUND; do
	if [ "$r" = voidix-desktop ] || [ "$r" = voidix-core ] || [ "$r" = mistral ]; then
		# Source exports leave older archives beside the recipe on a long-lived checkout.
		mkdir "$K/recipes/$r"
		cp -a "$R/recipes/$r/info" "$R/recipes/$r/build" "$R/recipes/$r/$(field "$r" source)" "$K/recipes/$r/"
	elif [ "$r" = voidix-apps ]; then
		mkdir "$K/recipes/$r"
		cp -a "$R/recipes/$r/info" "$R/recipes/$r/build" "$R/recipes/$r/$(field "$r" source)" "$R/recipes/$r/store-catalog.tar.gz" "$K/recipes/$r/"
		cp "$R/kit/apps-step.sh" "$K/"
	else
		cp -a "$R/recipes/$r" "$K/recipes/$r"
	fi
done
# next.sh from the template: the round's list, the removals and the note.
{
	echo '#!/bin/sh'
	printf '%s\n' "$NOTE" | sed "s|^|# Round $NAME ($(date +%Y-%m-%d)): |;2,\$s|^# Round [^:]*: |# |"
	sed -e "s|@NAME@|$NAME|g" -e "s|@ROUND@|$ROUND|g" -e "s|@REMOVE@|$REMOVE|g" "$R/kit/next.sh.in"
} > "$K/next.sh"
cat > "$K/README.txt" <<README
Build kit $NAME.
$NOTE
1. . /root/kit/boot-part.sh && boot_part
   cp ~/Downloads/build-kit-$NAME.tar /boot/tools/ ; sha256sum /boot/tools/build-kit-$NAME.tar
2. sh /root/kit/go.sh
3. reboot
If something misbehaves:  vx gen previous  then reboot  (goes back to before this kit).
README
if [ -n "${BOOT:-}" ]; then
	[ -f "$BOOT" ] && [ ${#BOOT_OLD} = 64 ] || { echo "BOOT needs the boot file and BOOT_OLD its predecessor's sha256"; exit 1; }
	mkdir -p "$K/boot-$NAME"
	cp "$BOOT" "$K/boot-$NAME/BOOTX64.EFI"
	sed -e "s|@NAME@|$NAME|g" -e "s|@NEWSUM@|$(sha256sum "$BOOT" | cut -c1-64)|" -e "s|@OLDSUM@|$BOOT_OLD|" \
		-e "s|@WHAT@|${BOOT_WHAT:-a new kernel}|g" "$R/kit/boot-step.sh.in" > "$K/boot-step.sh"
	sed 's/^echo "ROUND OK: /echo "PACKAGES OK: /' "$K/next.sh" > "$K/next-packages.sh"
	cat > "$K/next.sh" <<NEXT
#!/bin/sh
# Round $NAME: the packages (next-packages.sh), then the boot file (boot-step.sh).
K=\${KIT:-/root/kit}
sh "\$K/next-packages.sh" || exit 1
sh "\$K/boot-step.sh" || { echo "ROUND FAILED: the packages are installed, the boot file is not (see above)"; exit 1; }
echo "ROUND OK: packages and boot file installed. Next: type  reboot"
NEXT
	sh -n "$K/boot-step.sh" && sh -n "$K/next-packages.sh"
fi
sh -n "$K/next.sh"
tar -C "$K" -cf "$OUTD/build-kit-$NAME.tar" .
(cd "$OUTD" && sha256sum "build-kit-$NAME.tar" > SHA256SUMS && cat SHA256SUMS)
echo "kit: $OUTD/build-kit-$NAME.tar ($(wc -c < "$OUTD/build-kit-$NAME.tar") bytes). Next: sh kit/dry-run.sh $OUTD/build-kit-$NAME.tar"
