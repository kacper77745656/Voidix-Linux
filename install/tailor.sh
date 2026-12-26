#!/bin/sh
# Installer: from the programs for every PC to the ones for this PC. vinstall runs it at the end; the new system is mounted.
#   usage: sh install/tailor.sh ROOT GENERATION-FOLDER PROFILE-FOLDER
# kit/graphics/{intel,amd,nvidia}/ on the stick holds Mesa built for one maker only. With cards of two makers, or without
# such a folder, the complete Mesa stays: it works with every card.
# kit/programs/KIND/ holds Voidix's own programs, tuned for one kind of processor (devices/generic/processors). They are the same ones that
# an update brings (vupdate), so the PC does not have to download them right after the installation. Without them the general ones stay.
set -eu
T=$1 G=$2 PROFILE=$3
KIT=$(cd "$(dirname "$0")/../.." && pwd)
has() { for m in "$@"; do grep -q "^$m " "$PROFILE/modules" && return 0; done; return 1; }
cards=
has i915 xe && cards="$cards intel"
has amdgpu radeon && cards="$cards amd"
has nouveau && cards="$cards nvidia"
# The processor, by the name that gcc gives it. CPU: another one, for the tests.
cpu=${CPU:-$(gcc -march=native -Q --help=target 2>/dev/null | sed -n 's/^ *-march= *//p' | tr -d ' \t' | head -1)}
kind=$(grep -v '^#' "$KIT/repo/devices/generic/processors" 2>/dev/null | while read -r k others; do
	case " $k $others " in *" ${cpu:-?} "*) echo "$k"; break ;; esac
done)
ls "$KIT/programs/${kind:-none}"/*.vx > /dev/null 2>&1 || kind=
echo "graphics:${cards:- none known}; processor: ${cpu:-not known}, programs for ${kind:-every PC}"
# vx changes a version in place only in a root without versions of its own: one with nothing but this /usr.
R=$T/var/tmp/tailor
mkdir -p "$R/usr"
mount --bind "$G" "$R/usr"
trap 'umount "$R/usr" && rmdir "$R/usr" && rm -rf "$R"' EXIT
case $cards in
" intel"|" amd"|" nvidia")
	d=$KIT/graphics/${cards# }
	if ls "$d"/*.vx > /dev/null 2>&1; then vx --root "$R" install --nodeps --force "$d"/*.vx; fi ;;
esac
case $cards in
""|*intel*) ;;
*) if [ -f "$G/lib/dri/iHD_drv_video.so" ]; then vx --root "$R" remove --nodeps intel-media-driver; fi ;;     # Intel's video decoder
esac
[ -n "$kind" ] || exit 0
vx --root "$R" install --nodeps --force "$KIT/programs/$kind"/*.vx
# Voidix's own apps live beside the system, in /var/apps, and come from the package that has just changed.
S=$G/share/voidix/store
VSTORE_ROOT=$T "$G/bin/vstore" --from "$S" catalog "$S/catalog.tar.gz" > /dev/null
for f in "$S"/*.tzst; do
	a=$(basename "$f"); a=${a%-*}
	grep -q "share/voidix/store/$(basename "$f")\$" "$G/lib/vx/db/voidix-apps/files" && [ -f "$T/var/apps/$a.app" ] || continue
	VSTORE_ROOT=$T "$G/bin/vstore" --from "$S" install "$a" > /dev/null || echo "$a: the general version stays"
done
