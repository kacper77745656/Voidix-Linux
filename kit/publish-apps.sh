#!/bin/sh
# Put what the Apps app downloads from Voidix itself on the artifacts branch: the catalogue and Voidix's own apps (folder apps/).
# Only for an approved kit, and after kit/publish.sh: from then on every Voidix that checks for updates is offered these versions.
#   usage: sh kit/publish-apps.sh STORE-FOLDER "COMMIT MESSAGE"
# STORE-FOLDER is usr/share/voidix/store of the kit's voidix-apps package (installed, or in a stage root). Files of earlier versions
# stay: a Voidix with an older catalogue still finds them. $ART, $URL and $BRANCH as in kit/publish.sh.
set -e
S=$1; MSG=$2
[ -f "$S/catalog.tar.gz" ] && [ -n "$MSG" ] || { sed -n '2,6p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
S=$(cd "$S" && pwd)
BRANCH=${BRANCH:-artifacts}
ART=${ART:-$HOME/voidix-art}
URL=${URL:-$(git remote get-url origin)}
# Every download that the catalogue names is there and is the one it means.
W=$(mktemp -d "${TMPDIR:-/tmp}/publish.XXXXXX"); trap 'rm -rf "${W:?}"' EXIT
tar -xzf "$S/catalog.tar.gz" -C "$W"
find "$W" -name info -exec sed -n 's,^source = voidix:apps/,,p' {} + > "$W/own"
[ -s "$W/own" ] || { echo "the catalogue names no downloads of Voidix's own"; exit 1; }
while read -r f sum rest; do
	[ "$(sha256sum "$S/$f" | cut -d' ' -f1)" = "$sum" ] || { echo "$f is not what the catalogue says"; exit 1; }
done < "$W/own"
echo "$(wc -l < "$W/own") downloads match the catalogue"
if [ ! -d "$ART/.git" ]; then
	git clone -q --filter=blob:none --no-checkout --branch artifacts "$URL" "$ART"
	git -C "$ART" sparse-checkout init --cone >/dev/null
	git -C "$ART" checkout -q artifacts
else
	git -C "$ART" checkout -q artifacts
	git -C "$ART" pull -q --ff-only origin artifacts
fi
[ "$BRANCH" = artifacts ] || git -C "$ART" checkout -q -B "$BRANCH"
cd "$ART"
git sparse-checkout add apps >/dev/null
mkdir -p apps
for f in "$S"/*.tzst; do
	b=apps/$(basename "$f")
	# (the same version with other contents would break every catalogue that names the old checksum)
	[ ! -f "$b" ] || cmp -s "$f" "$b" || { echo "$b is there already and differs: raise the version"; exit 1; }
	cp "$f" "$b"
done
cp "$S/catalog.tar.gz" apps/
for f in apps/*; do
	[ "$(git check-attr filter "$f" | sed 's/.*: //')" != lfs ] || { echo "$f would go to Git LFS: Apps cannot download it from there"; exit 1; }
done
git add apps
if [ -n "${TRAILERS:-}" ]; then git commit -q -m "$MSG" -m "$TRAILERS"; else git commit -q -m "$MSG"; fi
git push -q origin "HEAD:$BRANCH"
[ "$(git rev-parse HEAD)" = "$(git ls-remote origin "refs/heads/$BRANCH" | cut -f1)" ] || { echo "the push did not arrive"; exit 1; }
echo "pushed $BRANCH $(git rev-parse --short HEAD)"
