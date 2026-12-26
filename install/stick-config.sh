#!/bin/sh
# Are the options of the stick's kernel up to date? They have to be of the same Linux as kernel/build.sh, and made (install/live-config.py)
# from the lists that are here now. The kernels of all PCs are worked out from them, so an older one would leave out what is new.
#   usage: sh install/stick-config.sh CONFIG      exit 1 and a sentence if not
R=$(cd "$(dirname "$0")/.." && pwd)
C=${1:?usage: sh install/stick-config.sh CONFIG}
LINUX=$(sed -n 's/^LINUX=linux-//p' "$R/kernel/build.sh")
grep -q "^# Linux/x86[^ ]* $LINUX Kernel Configuration" "$C" || { echo "$C is not of Linux $LINUX"; exit 1; }
for o in $(grep -h -E '^CONFIG_[A-Za-z0-9_]+=y$' "$R/install/common.config" "$R/install/live.config"); do
	grep -q -x "$o" "$C" || { echo "$C is older than the lists: $o is missing. Make it again (docs/install-stick.md)."; exit 1; }
done
