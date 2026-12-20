#!/bin/sh
# Assemble a local-only vx recipe from the rendered bank and verified effects.
set -eu
dest=${1:?Pass a new directory outside the public kit}
root=${WORK:-$HOME/vwork}
bank=${VMEDIA_LIBRARY:-$root/vmedia-sounds}
audio=$root/plain/audio
src=$(cd "$(dirname "$0")" && pwd)
mkdir "$dest"
dest=$(cd "$dest" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cd "$tmp"
mkdir assets
cp "$audio/air.clap" "$audio/chow.clap" "$src/print.c" assets/
cd assets
sha256sum -c - <<'HASHES'
79f2f7d0b910d55b63e55c131715ea5c5aefb6a44e466c09bf4045b08c5679d9  air.clap
3ef5bacd1990e92e70adee41445cdac666c0c025849c2497f445b766dddb8f36  chow.clap
HASHES
curl -fsSL --retry 2 https://codeload.github.com/free-audio/clap/tar.gz/refs/tags/1.2.6 -o headers.gz
echo '6548b5831ad9e92551c752753e535b18fead4001165ef1df8e643efefa7133b7  headers.gz' | sha256sum -c -
tar -xzf headers.gz clap-1.2.6/include
cd ..
mkdir assets/bank
cp "$bank/index" "$bank"/*.pcm "$bank/GeneralUser-GS.sf2" assets/bank/
python3 - assets/bank <<'CHECK'
from pathlib import Path
import sys
bank = Path(sys.argv[1])
patches = set()
for row in (bank/'index').read_text().splitlines():
    ident, category, name = row.split('\t')
    path = bank / ('%07x.pcm' % int(ident))
    count = 6 if category == 'Drums' else 16
    if path in patches or path.stat().st_size != count * 96000 * 2:
        raise SystemExit('Invalid audio for ' + name)
    patches.add(path)
if len(patches) != 432 or patches != set(bank.glob('*.pcm')):
    raise SystemExit('Expected the complete 432-entry bank')
CHECK
tar -cf "$dest/vmedia-local-1.tar" assets/print.c assets/*.clap assets/clap-1.2.6 assets/bank
cat >"$dest/info" <<INFO
name        = vmedia-local
version     = 1
release     = 1
description = Personal V-Media multisamples and offline effects
license     = Mixed upstream terms, local use only
source      = vmedia-local-1.tar
sha256      = $(sha256sum "$dest/vmedia-local-1.tar" | cut -d' ' -f1)
needs       = voidix-desktop
INFO
cat >"$dest/build" <<'BUILD'
"$CC" $CFLAGS -Iclap-1.2.6/include print.c $LDFLAGS -ldl -lm -o vmedia-print
install -Dm755 vmedia-print "$DEST/usr/lib/vmedia/vmedia-print"
install -m644 air.clap chow.clap "$DEST/usr/lib/vmedia/"
mkdir -p "$DEST/usr/share/vmedia-sounds"
install -m644 bank/* "$DEST/usr/share/vmedia-sounds/"
BUILD
