#!/bin/sh
# Tests of the files app's file operations. Usage: tests/files/run-tests.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/voidix-fops.XXXXXX")
trap 'rm -rf "$OUT"' EXIT
SAN="-fsanitize=address,undefined"
echo 'int main(void) { return 0; }' > "$OUT/t.c"
# without the sanitizers' libraries (Voidix): stop at the first undefined step instead
cc $SAN -o "$OUT/t" "$OUT/t.c" 2>/dev/null || SAN="-fsanitize=undefined -fsanitize-trap=undefined"
for t in fops race; do
	cc -Wall -Wextra -Wno-unused-result -Wno-format-truncation -std=gnu11 -O1 $SAN -o "$OUT/$t" "$HERE/$t-tests.c" "$HERE/../../desktop/vapps/fops.c" -lpthread
done
"$OUT/fops"
"$OUT/race"
