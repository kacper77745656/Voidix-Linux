#!/bin/bash
# A finished update on the systems that real PCs have: the stick's system, fitted by the Installer (install/tailor.sh) for each maker's
# graphics card, then the first-update command and vupdate, and vupdate once more after the card was changed to one by another maker (only
# the programs: tests/update/parts-vm.sh has the kernel). Downloads come from the update's folder. kit/publish-update.sh runs it.
#   usage: bash tests/update/pc-kinds.sh UPDATE-FOLDER       (root; STICK: the stick's files, default /var/tmp/live/stick;
#                                                                  PUB: the public key, for a trial update that is signed with another one)
set -u
U=$(cd "${1:?the folder of the update}" && pwd); STICK=${STICK:-/var/tmp/live/stick}; R=$(cd "$(dirname "$0")/../.." && pwd); name=$(basename "$U")
[ -d "$STICK/system/var/lib/vx/generations/1" ] && [ -d "$STICK/kit/graphics/amd" ] || { echo "no stick files in $STICK"; exit 1; }
T=$(mktemp -d /var/tmp/pc-kinds.XXXXXX)
trap 'for m in $(awk -v t="$T/" "index(\$2, t) == 1 { print \$2 }" /proc/mounts); do umount "$m"; done; grep -q " $T/" /proc/mounts || rm -rf "${T:?}"' EXIT
mkdir -p "$T/net/latest/download" "$T/net/download" "$T/sys/class/dmi/id"
ln -s "$U" "$T/net/download/$name"; cp "$U/index" "$U/index.sig" "$T/net/latest/download/"; echo "Some PC" > "$T/sys/class/dmi/id/product_name"

card() { mkdir -p "$1/bus/pci/devices/$2"; echo 0x030000 > "$1/bus/pci/devices/$2/class"; echo "$3" > "$1/bus/pci/devices/$2/vendor"; }          # SYS NUMBER MAKER
lib() { rm -rf "$T/$n.lib"; cp -r "$G/lib/voidix/update" "$T/$n.lib"; [ -z "${PUB:-}" ] || cp "$PUB" "$T/$n.lib/trial.pub"; echo "$T/$n.lib"; }
swap() {      # MAKER ICD VIDEO(yes|no)     the first card is one by another maker now: Mesa for it, and Intel's video decoder only with its own cards
	card "$sys" 0 "$1"; out=$(env $env VUPDATE_LIB="$(lib)" VUPDATE_FETCH="sh $T/$n.first/fetch" sh "$G/bin/vupdate" install 2>&1) || { bad="$bad; another card: $(tail -n 1 <<< "$out")"; return; }
	g=$(sed -n 's/^current = //p' "$S/var/lib/vx/boot"); G=$S/var/lib/vx/generations/$g
	ls "$G"/share/vulkan/icd.d/"$2"* > /dev/null 2>&1 || bad="$bad; another card: no $2"
	[ "$3" = no ] || [ -f "$G/lib/dri/iHD_drv_video.so" ] || bad="$bad; another card: no video decoder"
	rm "$S/usr"; ln -s "var/lib/vx/generations/$g" "$S/usr"
}
pc() {      # NAME PROCESSOR DRIVER...
	local n=$1 cpu=$2 S=$T/$1 G g DB bad='' out sys=$T/$1.sys i=0; shift 2
	cp -a "$T/sys" "$sys"; for m in "$@"; do case $m in i915) card "$sys" $i 0x8086 ;; amdgpu) card "$sys" $i 0x1002 ;; nouveau) card "$sys" $i 0x10de ;; esac; i=$((i + 1)); done
	mkdir -p "$S" "$T/$n.pc"; cp -a "$STICK/system/." "$S/"
	for m in "$@"; do echo "$m x"; done > "$T/$n.pc/modules"
	CPU=$cpu PATH=$STICK/kit/tools/bin:$PATH sh "$STICK/kit/repo/install/tailor.sh" "$S" "$S/var/lib/vx/generations/1" "$T/$n.pc" > "$T/$n.tailor" 2>&1 || bad="the Installer's fitting failed"
	rmdir "$S/usr"; ln -s var/lib/vx/generations/1 "$S/usr"
	sed "s,^D=/run/vupdate-first,D=$T/$n.first,; s,--proto =https --proto-redir =https,,; s,^\[ ! -x /usr/bin/vupdate \] || .*,,; s,-d /var/lib/vx/generations,-d $S/var/lib/vx/generations," "$U/first" > "$T/$n.sh"
	env="VUPDATE_ROOT=$S VUPDATE_BASE=file://$T/net VUPDATE_CPU=$cpu SYS=$sys CMDLINE=quiet"
	out=$(env $env sh "$T/$n.sh" 2>&1) || bad="$bad $(tail -n 1 <<< "$out")"
	# (A stick of the same version has nothing to update, with the programs for this processor on it.)
	g=$(sed -n 's/^current = //p' "$S/var/lib/vx/boot"); [ "$g" = 2 ] || [[ $out = *"is up to date ($name)"* ]] || bad="$bad; no new system version"
	G=$S/var/lib/vx/generations/$g DB=$S/var/lib/vx/generations/$g/lib/vx/db
	for p in $(grep -h '^needs = ' "$DB"/*/meta | sed 's/^needs = //' | sort -u); do [ -d "$DB/$p" ] || bad="$bad; $p is needed and missing"; done
	rm "$S/usr"; ln -s "var/lib/vx/generations/$g" "$S/usr"
	out=$(env $env VUPDATE_LIB="$(lib)" VUPDATE_FETCH="sh $T/$n.first/fetch" sh "$G/bin/vupdate" check 2>&1 | tail -n 1); [[ $out = *"is up to date ($name)"* ]] || bad="$bad; afterwards: $out"
	if grep -q '^fit = ' "$U/index"; then
		case $n in amd) swap 0x10de nouveau_icd no ;; nvidia) swap 0x8086 intel_icd yes ;; intel) swap 0x1002 radeon_icd no ;; esac
	fi
	rm "$S/usr"; mkdir "$S/usr"; mount --bind "$G" "$S/usr"; out=$(vx --root "$S" verify | tail -n 1); umount "$S/usr"; [ "$out" = "vx: all files verified" ] || bad="$bad; $out"
	if [ -z "$bad" ]; then echo "ok   $n ($cpu, $*)"; else echo "FAIL $n ($cpu, $*): $bad" | cut -c1-600; fi
}
{ pc amd znver2 amdgpu & pc nvidia skylake nouveau & pc intel alderlake i915 & wait
  pc two-cards znver4 amdgpu nouveau & pc unknown none & wait; } | tee "$T/result"
[ "$(grep -c '^ok' "$T/result")" = 5 ] && echo "pc-kinds: all 5 passed" || { echo "pc-kinds: FAILED"; exit 1; }
