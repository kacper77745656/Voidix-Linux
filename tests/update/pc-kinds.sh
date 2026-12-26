#!/bin/bash
# A finished update on the systems that real PCs have: the stick's system, fitted by the Installer (install/tailor.sh) for each maker's
# graphics card, then the first-update command and vupdate. Downloads come from the update's folder. kit/publish-update.sh runs it.
#   usage: bash tests/update/pc-kinds.sh UPDATE-FOLDER       (root; STICK: the stick's files, default /var/tmp/live/stick)
set -u
U=$(cd "${1:?the folder of the update}" && pwd); STICK=${STICK:-/var/tmp/live/stick}; R=$(cd "$(dirname "$0")/../.." && pwd); name=$(basename "$U")
[ -d "$STICK/system/var/lib/vx/generations/1" ] && [ -d "$STICK/kit/graphics/amd" ] || { echo "no stick files in $STICK"; exit 1; }
T=$(mktemp -d /var/tmp/pc-kinds.XXXXXX)
trap 'for m in $(awk -v t="$T/" "index(\$2, t) == 1 { print \$2 }" /proc/mounts); do umount "$m"; done; grep -q " $T/" /proc/mounts || rm -rf "${T:?}"' EXIT
mkdir -p "$T/net/latest/download" "$T/net/download" "$T/sys/class/dmi/id"
ln -s "$U" "$T/net/download/$name"; cp "$U/index" "$U/index.sig" "$T/net/latest/download/"; echo "Some PC" > "$T/sys/class/dmi/id/product_name"

pc() {      # NAME PROCESSOR DRIVER...
	local n=$1 cpu=$2 S=$T/$1 G g DB bad='' out; shift 2
	mkdir -p "$S" "$T/$n.pc"; cp -a "$STICK/system/." "$S/"
	for m in "$@"; do echo "$m x"; done > "$T/$n.pc/modules"
	CPU=$cpu PATH=$STICK/kit/tools/bin:$PATH sh "$STICK/kit/repo/install/tailor.sh" "$S" "$S/var/lib/vx/generations/1" "$T/$n.pc" > "$T/$n.tailor" 2>&1 || bad="the Installer's fitting failed"
	rmdir "$S/usr"; ln -s var/lib/vx/generations/1 "$S/usr"
	sed "s,^D=/run/vupdate-first,D=$T/$n.first,; s,--proto =https --proto-redir =https,,; s,^\[ ! -x /usr/bin/vupdate \] || .*,,; s,-d /var/lib/vx/generations,-d $S/var/lib/vx/generations," "$U/first" > "$T/$n.sh"
	env="VUPDATE_ROOT=$S VUPDATE_BASE=file://$T/net VUPDATE_CPU=$cpu SYS=$T/sys CMDLINE=quiet"
	out=$(env $env sh "$T/$n.sh" 2>&1) || bad="$bad $(tail -n 1 <<< "$out")"
	# (A stick of the same version has nothing to update, with the programs for this processor on it.)
	g=$(sed -n 's/^current = //p' "$S/var/lib/vx/boot"); [ "$g" = 2 ] || [[ $out = *"is up to date ($name)"* ]] || bad="$bad; no new system version"
	G=$S/var/lib/vx/generations/$g DB=$S/var/lib/vx/generations/$g/lib/vx/db
	for p in $(grep -h '^needs = ' "$DB"/*/meta | sed 's/^needs = //' | sort -u); do [ -d "$DB/$p" ] || bad="$bad; $p is needed and missing"; done
	rm "$S/usr"; ln -s "var/lib/vx/generations/$g" "$S/usr"
	out=$(env $env VUPDATE_LIB="$G/lib/voidix/update" VUPDATE_FETCH="sh $T/$n.first/fetch" sh "$G/bin/vupdate" check 2>&1 | tail -n 1); [[ $out = *"is up to date ($name)"* ]] || bad="$bad; afterwards: $out"
	rm "$S/usr"; mkdir "$S/usr"; mount --bind "$G" "$S/usr"; out=$(vx --root "$S" verify | tail -n 1); umount "$S/usr"; [ "$out" = "vx: all files verified" ] || bad="$bad; $out"
	if [ -z "$bad" ]; then echo "ok   $n ($cpu, $*)"; else echo "FAIL $n ($cpu, $*): $bad" | cut -c1-600; fi
}
{ pc amd znver2 amdgpu & pc nvidia skylake nouveau & pc intel alderlake i915 & wait
  pc two-cards znver4 amdgpu nouveau & pc unknown none & wait; } | tee "$T/result"
[ "$(grep -c '^ok' "$T/result")" = 5 ] && echo "pc-kinds: all 5 passed" || { echo "pc-kinds: FAILED"; exit 1; }
