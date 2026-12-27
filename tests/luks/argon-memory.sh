#!/bin/sh
# Builds and runs argon-memory.c. ARGON2: where the library of recipes/argon2 is (default /usr).
set -eu
R=$(cd "$(dirname "$0")/../.." && pwd) A=${ARGON2:-/usr}
T=$(mktemp -d "${TMPDIR:-/tmp}/argon.XXXXXX"); trap 'rm -rf "$T"' EXIT
cc -O2 -Wall -Wextra -I"$A/include" -I"$R/core/luks" -o "$T/argon-memory" "$R/tests/luks/argon-memory.c" -L"$A/lib" -l:libargon2.a -L/usr/lib -l:libtfpsacrypto.a -pthread
"$T/argon-memory"
