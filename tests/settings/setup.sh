#!/bin/sh
# The fake root the Settings tests run on (VSETTINGS_ROOT=/work/sroot in the dev root): Voidix's own app files and their trusted
# list, two apps that are not Voidix's own (one sandboxed, one the user trusted), empty settings files and a battery.
# Usage: setup.sh [DEV-ROOT]      (run.sh calls it before every run, so each script starts from the same state)
V=${1:-/home/claude/build/vroot}
HERE=$(cd "$(dirname "$0")" && pwd)
R=$V/work/sroot
rm -rf $R/etc $R/usr $R/sys
mkdir -p $R/etc/voidix $R/usr/share/apps $R/usr/share/voidix/trusted.d $R/sys/class/power_supply/BAT0 $R/state
for a in files settings snipping writer; do cp $HERE/../../desktop/apps/$a.app $R/usr/share/apps/; done
cp $HERE/../../desktop/apps/trusted $R/usr/share/voidix/trusted.d/voidix-desktop
printf 'name = LibreWolf\ncommand = /usr/bin/true\nicon = vk:browser\nnetwork = yes\n' > $R/usr/share/apps/librewolf.app
printf 'name = Notes\ncommand = /usr/bin/true\n' > $R/usr/share/apps/notes.app
printf '# apps the user trusts\nnotes\n' > $R/etc/voidix/trusted
printf 'librewolf allow\n' > $R/etc/voidix/network
: > $R/etc/voidix/background
echo 73 > $R/sys/class/power_supply/BAT0/capacity
echo Discharging > $R/sys/class/power_supply/BAT0/status
echo Battery > $R/sys/class/power_supply/BAT0/type
cp $HERE/scripts/*.txt $V/work/ 2>/dev/null
cp $HERE/vdiskpw-fake $V/work/ 2>/dev/null
exit 0
