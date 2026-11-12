#!/bin/sh
# The source archive of the test package x11-test (reproducible), and its sha256 in the recipe.
#   usage: tests/xwayland/kit/make-source.sh   (writes tests/xwayland/kit/x11-test/x11-test-1.tar.gz)
set -eu
K=$(cd "$(dirname "$0")" && pwd)
S=$(mktemp -d)
mkdir "$S/x11-test-1"
cp "$K/../xclient.c" "$K/x11-test.app" "$S/x11-test-1/"
tar -C "$S" --sort=name --mtime=@1760400000 --owner=0 --group=0 --numeric-owner -cf - x11-test-1 | gzip -n9 > "$K/x11-test/x11-test-1.tar.gz"
rm -rf "$S"
sum=$(sha256sum "$K/x11-test/x11-test-1.tar.gz" | cut -d' ' -f1)
sed -i "s/^sha256 *=.*/sha256      = $sum/" "$K/x11-test/info"
echo "$sum  x11-test-1.tar.gz"
