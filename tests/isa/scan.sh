#!/bin/sh
# Instruction scan: list which binaries contain instructions that QEMU's
# software CPU can't run (from the QEMU 11.1.2 results in BLUEPRINT.md).
# Programs listed here are tested only on the laptop.
# Usage: tests/isa/scan.sh FILE...
OBJDUMP=${OBJDUMP:-/home/claude/build/sysroot/tools/bin/x86_64-voidix-linux-gnu-objdump}
PAT='[[:space:]](gf2p8[a-z]*|vpclmul[a-z]* [^ ]*%ymm.*|\{vex\} vpdp[a-z]*|vpdpb[a-z]*|vpdpw[a-z]*|\{vex\} vpmadd52[a-z]*|vcvtne[a-z0-9]*|vbcstne[a-z0-9]*|vsha512[a-z0-9]*|vsm3[a-z0-9]*|vsm4[a-z0-9]*|movdiri|movdir64b|serialize|tpause|umwait|umonitor)([[:space:]]|$)'
status=0
for f in "$@"; do
	n=$("$OBJDUMP" -d --no-show-raw-insn "$f" 2>/dev/null | grep -cE "$PAT")
	if [ "$n" -gt 0 ]; then
		echo "QEMU-UNSAFE $n  $f"
		"$OBJDUMP" -d --no-show-raw-insn "$f" | grep -oE "$PAT" | awk '{print $1=="{vex}" ? $1" "$2 : $1}' | sort | uniq -c | sort -rn | head -5 | sed 's/^/      /'
		status=1
	else
		echo "ok           $f"
	fi
done
exit $status
