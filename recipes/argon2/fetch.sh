#!/bin/sh
# Recreate the pinned Argon2 source archive from upstream git
# (GitHub's archive downloads are blocked in Claude's workspace).
# Usage: recipes/argon2/fetch.sh CACHE_DIR
set -eu
CACHE=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
git -c advice.detachedHead=false clone -q --depth 1 --branch 20190702 https://github.com/P-H-C/phc-winner-argon2 "$T/src"
[ "$(git -C "$T/src" rev-parse HEAD)" = 62358ba2123abd17fccf2a108a301d4b52c01a7c ]
git -C "$T/src" archive --format=tar --prefix=phc-winner-argon2-20190702/ HEAD | gzip -n9 > "$CACHE/phc-winner-argon2-20190702.tar.gz"
sha256sum "$CACHE/phc-winner-argon2-20190702.tar.gz"
