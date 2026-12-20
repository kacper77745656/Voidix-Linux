#!/bin/sh
# Stage a private static encoder for the plain V-Media build.
set -eu
dest=${WORK:-$HOME/vwork}/plain/audio
mkdir -p "$dest"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
curl -fsSL --retry 2 https://deb.debian.org/debian/pool/main/l/lame/lame_3.100.orig.tar.gz -o lame.tar.gz
echo 'ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e  lame.tar.gz' | sha256sum -c -
tar -xzf lame.tar.gz
cd lame-3.100
CFLAGS="-O2 -fPIC -std=gnu11" ./configure --disable-frontend --disable-decoder --disable-shared --enable-static --disable-gtktest
make -j"${JOBS:-3}"
cp include/lame.h libmp3lame/.libs/libmp3lame.a "$dest/"
