#!/bin/sh
# Make the pinned simdutf source archive from upstream git (GitHub's archive downloads are blocked in Claude's workspace).
# Usage: recipes/simdutf/fetch.sh CACHE_DIR
set -eu
CACHE=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
git -c advice.detachedHead=false clone -q --depth 1 --branch v9.2.2 https://github.com/simdutf/simdutf "$T/src"
[ "$(git -C "$T/src" rev-parse HEAD)" = 05a52e11e94a5773596a1d6abebf54f90199a6db ]
git -C "$T/src" archive --format=tar --prefix=simdutf-9.2.2/ HEAD | gzip -n9 > "$CACHE/simdutf-9.2.2.tar.gz"
sha256sum "$CACHE/simdutf-9.2.2.tar.gz"
