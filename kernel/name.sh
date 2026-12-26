#!/bin/sh
# The name of the kernels that this source makes: Linux's version and the time of the last change to what goes into a PC's kernel, such as
# 7.3.5-202612262130. A PC builds an update's kernel only when its name is newer than that of the kernel it has (vupdate).
#   usage: sh kernel/name.sh
# On the stick and in the kernel kit of an update there is no history of the source, so the name comes along in the file kernel/NAME.
set -eu
R=$(cd "$(dirname "$0")/.." && pwd)
if [ -s "$R/kernel/NAME" ]; then cat "$R/kernel/NAME"; exit; fi
cd "$R"
set -- kernel image install/common.config install/common-amd.config install/common-intel.config install/live.config install/live-config.py \
	install/fit.py install/options.sh install/make-config.sh install/parents.py install/kconfig.py install/build-kernel.sh core/vunlock core/luks
if [ -n "$(git status --porcelain -- "$@")" ]; then time=$(date -u +%Y%m%d%H%M)          # with changes that are not committed: a test
else time=$(TZ=UTC git log -1 --format=%cd --date=format-local:%Y%m%d%H%M -- "$@"); fi
[ -n "$time" ] || { echo "kernel/name.sh: no history here" >&2; exit 1; }
echo "$(sed -n 's/^LINUX=linux-//p' kernel/build.sh)-$time"
