#!/bin/sh
# Second half of the catalogue (first: pack.sh): packs Voidix's own apps and Mistral as downloads and writes their checksums into it.
#   usage: sh finish.sh CATALOG BIN OUT [USR]    CATALOG: the unpacked catalogue; BIN: desktop/vapps after make; USR: a /usr with Mistral
# Result: OUT/catalog.tar.gz and OUT/ID-VERSION.tzst. Both go to Voidix's page together (kit/publish-apps.sh).
set -e
C=$1 B=$2 OUT=$3 U=$4
W=$(mktemp -d "${TMPDIR:-/tmp}/apps.XXXXXX"); trap 'rm -rf "${W:?}"' EXIT
mkdir -p "$OUT"
ver() { sed -n 's/^version = //p' "$C/$1/info" | head -1; }
add() {   # ID: W/ID is its folder
	f=$1-$(ver "$1").tzst                 # (not .zst: the page keeps those elsewhere, and a plain download would only get a note about it)
	tar --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner -C "$W/$1" -cf - . | zstd -19 -q -f -o "$OUT/$f"
	{ echo "source = voidix:apps/$f $(sha256sum "$OUT/$f" | cut -d' ' -f1) $f"
	  echo "download = $(stat -c %s "$OUT/$f")"; echo "size = $(du -sB1 "$W/$1" | cut -f1)"; } >> "$C/$1/info"
}
for a in writer:vwriter spreadsheet:vspreadsheet database:vdatabase image:vimage pdf:vpdf vmedia:vmedia vmusic:vmusic snipping:vsnip workshop:vworkshop; do
	id=${a%:*} p=${a#*:}
	mkdir -p "$W/$id/bin"
	cp "$B/$p" "$W/$id/bin/$p"; strip "$W/$id/bin/$p"; chmod 755 "$W/$id/bin/$p"
	if [ $id = workshop ]; then             # what its Claudes are told, and its icon (which Apps shows before it is installed, too)
		install -Dm644 -t "$W/$id/share" "$B/$id/manager.md" "$B/$id/worker.md" "$B/$id/$id.png"
		cp "$B/$id/$id.png" "$OUT/"
	fi
	sed "s,/usr/bin/$p,/var/apps/$id/bin/$p,; s,/usr/share/$id/,/var/apps/$id/share/," "$C/$id/app" > "$W/$id/$id.app"; rm "$C/$id/app"
	grep -q "^command *= */var/apps/$id/bin/$p" "$W/$id/$id.app" || { echo "$id.app does not start $p" >&2; exit 1; }
	add "$id"
done
if [ -n "$U" ]; then
	id=mistral
	mkdir -p "$W/$id/usr/bin" "$W/$id/usr/share/apps" "$W/$id/usr/share/licenses"
	cp "$U/bin/mistral" "$W/$id/usr/bin/"; cp "$U/share/apps/mistral.app" "$W/$id/usr/share/apps/"; cp -r "$U/share/licenses/mistral" "$W/$id/usr/share/licenses/"
	(DEST=$W/$id; . "$C/common.sh"; relocate mistral)
	add $id
fi
rm "$C/finish.sh"
tar --sort=name --owner=0 --group=0 --numeric-owner -C "$C" -czf "$OUT/catalog.tar.gz" .
