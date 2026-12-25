# The apps of a new system (sourced by next.sh when the kit has the package voidix-apps; `gen` is the new generation). Apps are not
# part of the system any more since 2026-12: they are in /var/apps, where the Apps app puts them.
# - the catalogue of this kit is used from now on
# - Voidix's own apps that this computer has, as a part of the system or from Apps, are installed or updated from the kit's copies
# - the packages chromium, spotify, mistral and unity-launcher, and ~/Blender, are taken over by Apps, and the packages removed
# Until the restart nothing changes: the running system has its apps in /usr, and those count first. `vx gen previous` works as before.
# An app that cannot be moved keeps its package, or can be installed again in Apps: the kit goes on.
G=${GENS:-/var/lib/vx/generations}/$gen; N=$G/share/voidix/store; USR=${USRDIR:-/usr}; ADD=${ADDDIR:-/var/apps}
if [ -x "$G/bin/vstore" ] && [ -f "$N/catalog.tar.gz" ]; then
	echo "-- apps: into $ADD"
	st() { "$G/bin/vstore" --from "$N" "$@" 2>&1 | sed -n 's/^vstore: /   NOT DONE: /p'; }
	there() { [ -f "$ADD/$1.app" ]; }
	st catalog "$N/catalog.tar.gz"
	for a in writer spreadsheet database image pdf vmedia vmusic snipping mistral; do
		[ -f "$USR/share/apps/$a.app" ] || there $a || continue
		st install $a
		there $a || echo "   $a is not there after the restart: install it in Apps"
	done
	for a in chromium spotify unityhub blender; do there $a || st adopt $a; done
	old=""
	for a in mistral chromium spotify unityhub; do
		p=$a; [ $a = unityhub ] && p=unity-launcher
		there $a && vx list | awk '{print $1}' | grep -qx $p && old="$old $p"
	done
	if [ -n "$old" ]; then
		echo "-- apps: removing the packages$old (Apps has them now)"
		vx remove $old || echo "   vx kept them (see above): they work, and Apps shows them as parts of the system"
	fi
fi
