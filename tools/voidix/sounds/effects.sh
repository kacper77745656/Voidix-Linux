#!/bin/sh
# Download the exact x86-64 plug-ins for local offline printing.
set -eu
src=$(cd "$(dirname "$0")" && pwd)
dest=${WORK:-$HOME/vwork}/plain/audio
mkdir -p "$dest"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
curl -fsSL --retry 2 https://github.com/jatinchowdhury18/AnalogTapeModel/releases/download/v2.11.4/ChowTapeModel-Linux-x64-2.11.4.deb -o chow.deb
curl -fsSL --retry 2 https://github.com/baconpaul/airwin2rack/releases/download/DAWPlugin/AirwindowsConsolidated-2026-12-20-5f121f3-Linux.zip -o air.zip
curl -fsSL --retry 2 https://codeload.github.com/free-audio/clap/tar.gz/refs/tags/1.2.6 -o clap.tar.gz
sha256sum -c - <<'HASHES'
71aaae1c454ac83ac16b248d4cc99c12bf6d11452a87376fcb6b1e79060e3a5c  chow.deb
1f6a495bad627f73ac886f14d04e0aba844db8c0357f7b61fbb5471de05db4fe  air.zip
6548b5831ad9e92551c752753e535b18fead4001165ef1df8e643efefa7133b7  clap.tar.gz
HASHES
tar -xzf clap.tar.gz
ar p chow.deb data.tar.xz | tar -xJOf - ./usr/lib/clap/CHOWTapeModel.clap >chow.clap
python3 - <<'PY'
from zipfile import ZipFile
from pathlib import Path
with ZipFile("air.zip") as archive:
    Path("air.clap").write_bytes(archive.read("awcons-products/Airwindows Consolidated.clap"))
PY
cc -O2 -Wall -Iclap-1.2.6/include "$src/print.c" -ldl -lm -o vmedia-print
mv chow.clap air.clap vmedia-print "$dest/"
