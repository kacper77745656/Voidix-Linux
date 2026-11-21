#!/bin/sh
# Make the pinned Highway source archive from upstream git (GitHub's archive downloads are blocked in Claude's workspace).
# Usage: recipes/highway/fetch.sh CACHE_DIR
set -eu
CACHE=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
git -c advice.detachedHead=false clone -q --depth 1 --branch 1.4.0 https://github.com/google/highway "$T/src"
[ "$(git -C "$T/src" rev-parse HEAD)" = 2607d3b5b0113992fe84d3848859eae13b3b52c1 ]
git -C "$T/src" archive --format=tar --prefix=highway-1.4.0/ HEAD | gzip -n9 > "$CACHE/highway-1.4.0.tar.gz"
sha256sum "$CACHE/highway-1.4.0.tar.gz"
