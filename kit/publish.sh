#!/bin/sh
# Put a kit on the artifacts branch (Git LFS) and check the download. Needs git and git-lfs (run `git lfs install` once) and
# a push login for this repo (git asks for the username and token).
#   usage: sh kit/publish.sh kit-out/build-kit-NAME.tar "COMMIT MESSAGE" [OLD-KIT-FOLDER]
# The folder is update-YYYY.MM.DD-NAME/ (NAME is taken from the file name); with OLD-KIT-FOLDER that folder gets a
# REPLACED-BY note. The working copy is $ART (default ~/voidix-art; a sparse clone: only the folders asked for).
# BRANCH (default artifacts) can be another branch for a test. Prints the download link.
set -e
TAR=$1; MSG=$2; OLD=$3
case $TAR in /*) ;; *) TAR=$PWD/$TAR ;; esac      # (the copy below runs in $ART)
[ -f "$TAR" ] && [ -n "$MSG" ] || { sed -n '2,9p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
git lfs version >/dev/null 2>&1 || { echo "git-lfs is not installed"; exit 1; }
BRANCH=${BRANCH:-artifacts}
ART=${ART:-$HOME/voidix-art}
URL=${URL:-$(git remote get-url origin)}
base=$(basename "$TAR" .tar); NAME=${base#build-kit-}
FOLDER=update-$(date +%Y.%m.%d)-$NAME
KDIR=$(dirname "$TAR")
[ -f "$KDIR/SHA256SUMS" ] || { echo "no SHA256SUMS next to $TAR"; exit 1; }
if [ ! -d "$ART/.git" ]; then
	git clone -q --filter=blob:none --no-checkout --branch artifacts "$URL" "$ART"
	git -C "$ART" sparse-checkout init --cone >/dev/null
	git -C "$ART" lfs install --local >/dev/null
	git -C "$ART" checkout -q artifacts
else
	git -C "$ART" checkout -q artifacts
	git -C "$ART" pull -q --ff-only origin artifacts
fi
[ "$BRANCH" = artifacts ] || git -C "$ART" checkout -q -B "$BRANCH"
cd "$ART"
[ ! -e "$FOLDER" ] || { echo "$FOLDER already exists on the branch: give the kit a new name"; exit 1; }
git sparse-checkout add "$FOLDER" ${OLD:+"$OLD"} >/dev/null
mkdir -p "$FOLDER"
cp "$TAR" "$FOLDER/"
cp "$KDIR/SHA256SUMS" "$FOLDER/SHA256SUMS"
tar -xOf "$TAR" ./README.txt > "$FOLDER/README.txt" 2>/dev/null || true
(cd "$FOLDER" && sha256sum -c SHA256SUMS >/dev/null) || { echo "checksum of the copied kit does not match"; exit 1; }
if [ -n "$OLD" ] && [ -d "$OLD" ]; then
	echo "Replaced by $FOLDER ($(date +%Y-%m-%d))." > "$OLD/REPLACED-BY-$NAME.txt"
	git add "$OLD/REPLACED-BY-$NAME.txt"
fi
git add "$FOLDER"
if [ -n "${TRAILERS:-}" ]; then git commit -q -m "$MSG" -m "$TRAILERS"; else git commit -q -m "$MSG"; fi
git push -q origin "HEAD:$BRANCH"
[ "$(git rev-parse HEAD)" = "$(git ls-remote origin "refs/heads/$BRANCH" | cut -f1)" ] || { echo "the push did not arrive"; exit 1; }
echo "pushed $BRANCH $(git rev-parse --short HEAD)"
# Download back from a fresh clone and compare.
T=$(mktemp -d "${TMPDIR:-/tmp}/dl.XXXXXX")
trap 'rm -rf "${T:?}"' EXIT
git clone -q --filter=blob:none --no-checkout --branch "$BRANCH" "$URL" "$T/c"
git -C "$T/c" sparse-checkout init --cone >/dev/null
git -C "$T/c" sparse-checkout set "$FOLDER" >/dev/null
git -C "$T/c" lfs install --local >/dev/null
git -C "$T/c" checkout -q "$BRANCH"
git -C "$T/c" lfs pull --include="$FOLDER/*" >/dev/null 2>&1
want=$(cut -d' ' -f1 "$KDIR/SHA256SUMS"); have=$(sha256sum "$T/c/$FOLDER/build-kit-$NAME.tar" | cut -d' ' -f1)
[ "$want" = "$have" ] || { echo "DOWNLOAD DOES NOT MATCH: $have (wanted $want)"; exit 1; }
echo "downloaded back from a fresh clone: matches ($want)"
echo "https://github.com/$(echo "$URL" | sed 's|\.git$||' | awk -F/ '{print $(NF-1) "/" $NF}')/raw/$BRANCH/$FOLDER/build-kit-$NAME.tar"
