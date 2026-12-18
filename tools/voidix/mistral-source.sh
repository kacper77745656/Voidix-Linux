#!/bin/sh
# Export only build inputs from the separate browser checkout. Run at the Voidix repo root.
set -eu
rev=6f513ec6b5e4f49122b5023b062dbae9ffc37196
dir=recipes/mistral
file=$(sed -n 's/^source *= *//p' "$dir/info")
tmp=$(mktemp "$dir/.source.XXXXXX")
trap 'rm -f "$tmp"' EXIT
git -C "${MISTRAL_REPO:-$HOME/browser}" archive --prefix="${file%.tar.gz}/" "$rev" Makefile src NOT-OURS.md > "$tmp"
gzip -n -c "$tmp" > "$dir/$file"
sum=$(sha256sum "$dir/$file" | cut -d' ' -f1)
sed -i "s/^sha256 *=.*/sha256      = $sum/" "$dir/info"
