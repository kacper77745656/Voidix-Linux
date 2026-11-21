#!/bin/sh
# Make the pinned OpenH264 source archive from upstream git (GitHub's archive downloads are blocked in Claude's workspace).
# The test data (res/, test/, testbin/: about 100 MB of video files) is left out; the library's build does not use it.
# Usage: recipes/openh264/fetch.sh CACHE_DIR
set -eu
CACHE=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
git -c advice.detachedHead=false clone -q --depth 1 --branch v2.7.0 https://github.com/cisco/openh264 "$T/src"
[ "$(git -C "$T/src" rev-parse HEAD)" = 1bca62311e447fd9c39fc93de2c4b96cd5ce971c ]
git -C "$T/src" archive --format=tar --prefix=openh264-2.7.0/ HEAD -- . ':!res' ':!test' ':!testbin' | gzip -n9 > "$CACHE/openh264-2.7.0.tar.gz"
sha256sum "$CACHE/openh264-2.7.0.tar.gz"
