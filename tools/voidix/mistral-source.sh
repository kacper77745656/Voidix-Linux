#!/bin/sh
# Export only build inputs from the separate browser checkout. Run at the Voidix repo root.
# Kits can be public, so the owner's name in comments and notes is left out.
set -eu
rev=f01f73d98d61c27a748d65a6045fb986e5278cf9
dir=recipes/mistral
file=$(sed -n 's/^source *= *//p' "$dir/info")
name=${file%.tar.gz}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/mistral-source.XXXXXX")
trap 'rm -rf "${tmp:?}"' EXIT
repo=${MISTRAL_REPO:-$HOME/browser}
git -C "$repo" archive --prefix="$name/" "$rev" Makefile src NOT-OURS.md | tar -xf - -C "$tmp"
grep -rIl 'Kacper' "$tmp" | while read -r f; do sed -i "s/Kacper/the owner/g" "$f"; done
tar -C "$tmp" --sort=name --owner=0 --group=0 --numeric-owner --mode=u=rwX,go=rX --mtime="@$(git -C "$repo" log -1 --format=%ct "$rev")" -cf - "$name" | gzip -n -c > "$dir/$file"
sum=$(sha256sum "$dir/$file" | cut -d' ' -f1)
sed -i "s/^sha256 *=.*/sha256      = $sum/" "$dir/info"
