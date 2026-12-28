#!/bin/sh
# Puts the catalogue of the Apps app together: store/ with what the recipes know (versions, addresses, scripts), as one archive.
#   usage: sh store/pack.sh OUT.tar.gz          (kit/make-kit.sh runs it for recipes/voidix-apps)
# recipes/voidix-apps/build then builds Voidix's own apps and runs finish.sh, which adds their versions and checksums.
set -e
R=$(cd "$(dirname "$0")/.." && pwd); OUT=$1
[ -n "$OUT" ] || { sed -n '2,4s/^# \{0,1\}//p' "$0"; exit 1; }
W=$(mktemp -d "${TMPDIR:-/tmp}/store.XXXXXX"); trap 'rm -rf "${W:?}"' EXIT
C=$W/catalog
cp -r "$R/store" "$C"; rm -f "$C/pack.sh" "$C/README.md"
field() { sed -n "s/^$2 *= *//p" "$R/recipes/$1/info"; }
for r in chromium spotify; do
	cp "$R/recipes/$r/build" "$C/$r/recipe"
	{
		# (Spotify with the recipe's release: Voidix's sound helper is a part of it, and Apps offers an update when that changed)
		echo "version = $(field $r version | head -1)$([ $r != spotify ] || echo "-$(field $r release)")"
		field $r source > "$W/s"; field $r sha256 > "$W/h"
		paste -d' ' "$W/s" "$W/h" | while read -r url sum; do
			f=${url##*/}
			case $url in
			*://*)          echo "source = $url $sum $f" ;;
			*.pkg.tar.zst)  echo "source = https://archive.archlinux.org/packages/$(printf %.1s "$r")/$r/$f $sum $r.pkg.tar.zst" ;;
			*)              [ "$(sha256sum "$R/recipes/$r/$f" | cut -d' ' -f1)" = "$sum" ] || { echo "$r: $f is not the recipe's" >&2; exit 1; }
			                cp "$R/recipes/$r/$f" "$C/$r/" ;;
			esac
		done
	} >> "$C/$r/info"
done
echo "version = $(field mistral version | head -1)" >> "$C/mistral/info"
for a in writer spreadsheet database image pdf vmedia vmusic snipping workshop; do
	echo "version = $(sed -n 's/^VERSION *= *//p' "$R/desktop/Makefile")" >> "$C/$a/info"
	cp "$R/desktop/apps/$a.app" "$C/$a/app"
done
for d in "$C"/*/; do i=${d%/}; [ -f "$i/info" ] || { echo "$i has no info" >&2; exit 1; }; done
date +%s > "$C/serial"                      # which of two catalogues is the newer one
tar --sort=name --owner=0 --group=0 --numeric-owner -C "$W" -czf "$OUT" catalog
