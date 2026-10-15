#!/bin/sh
# Hardening audit for ELF files: PIE (or shared library), full RELRO,
# BIND_NOW and CET (IBT + shadow stack). Usage: tests/hardening/audit.sh FILE...
READELF=${READELF:-/home/claude/build/sysroot/tools/bin/x86_64-voidix-linux-gnu-readelf}
bad=0 n=0
for f in "$@"; do
	head -c4 "$f" 2>/dev/null | grep -q 'ELF' || continue
	n=$((n + 1))
	h=$("$READELF" -h "$f" 2>/dev/null)
	l=$("$READELF" -lW "$f" 2>/dev/null)
	d=$("$READELF" -dW "$f" 2>/dev/null)
	p=$("$READELF" -nW "$f" 2>/dev/null)
	miss=
	echo "$h" | grep -q 'Type: *DYN' || miss="$miss not-PIE"
	echo "$l" | grep -q GNU_RELRO || miss="$miss no-RELRO"
	if echo "$l" | grep -q INTERP || echo "$d" | grep -q NEEDED; then
		echo "$d" | grep -qE 'BIND_NOW|FLAGS_1.*NOW' || miss="$miss no-BIND_NOW"
	fi
	echo "$p" | grep -q 'IBT' || miss="$miss no-IBT"
	echo "$p" | grep -q 'SHSTK' || miss="$miss no-SHSTK"
	if [ -n "$miss" ]; then echo "FAIL $f:$miss"; bad=$((bad + 1)); else echo "ok   $f"; fi
done
echo "$n ELF files, $bad with missing hardening"
[ "$bad" = 0 ]
