#!/bin/sh
# Installer: keep only the graphics programs this PC's cards use. vinstall runs it at the end; the new system is mounted.
#   usage: sh install/tailor.sh ROOT GENERATION-FOLDER PROFILE-FOLDER
# kit/graphics/{intel,amd,nvidia}/ on the stick holds Mesa built for one maker only. With cards of two makers, or without
# such a folder, the complete Mesa stays: it works with every card.
set -eu
T=$1 G=$2 PROFILE=$3
KIT=$(cd "$(dirname "$0")/../.." && pwd)
has() { for m in "$@"; do grep -q "^$m " "$PROFILE/modules" && return 0; done; return 1; }
cards=
has i915 xe && cards="$cards intel"
has amdgpu radeon && cards="$cards amd"
has nouveau && cards="$cards nvidia"
echo "graphics:${cards:- none known}"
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
