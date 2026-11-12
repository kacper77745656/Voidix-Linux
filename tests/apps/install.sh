#!/bin/sh
# The test apps (Test window, Test window (stuck), GL test window) were part of the desktop package until 2026-11-12. They are
# test aids, so they now live here, and a test that wants them in its test root (or in an image) puts them there with this:
#   install.sh ROOT [BUILD]
# copies the three .app files to ROOT/usr/share/apps and lists the apps as trusted in ROOT/usr/share/voidix/trusted.d/tests
# (as they were while they were in the package). With BUILD (a desktop build folder after `make test-progs`) the programs
# vtestwin and vglwin are copied to ROOT/usr/bin as well.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${1:?usage: install.sh ROOT [BUILD]}
mkdir -p "$ROOT/usr/share/apps" "$ROOT/usr/share/voidix/trusted.d"
cp "$HERE"/testwin.app "$HERE"/testwin-frozen.app "$HERE"/glwin.app "$ROOT/usr/share/apps/"
printf '# the test apps of tests/apps (not part of any package)\ntestwin testwin-frozen glwin\n' > "$ROOT/usr/share/voidix/trusted.d/tests"
if [ -n "${2:-}" ]; then
	mkdir -p "$ROOT/usr/bin"
	for p in vtestwin/vtestwin vglwin/vglwin; do [ -x "$2/$p" ] && cp "$2/$p" "$ROOT/usr/bin/"; done
fi
exit 0
