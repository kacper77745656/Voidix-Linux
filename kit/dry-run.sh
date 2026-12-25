#!/bin/sh
# Try a kit's next.sh with stand-ins, touching nothing on this system: a pretend vx (records what it is asked to install), a
# pretend build (checks that each recipe has a build script and that local source files match their sha256, then makes an
# empty package file) and made-up package files for everything the recipes need. Prints ROUND OK if the round goes through.
#   usage: sh kit/dry-run.sh kit-out/build-kit-NAME.tar [INSTALLED-PACKAGES]
# INSTALLED-PACKAGES: names the pretend vx says are installed (default: everything the recipes in the kit list under `needs`,
# so only the recipes themselves are installed). Name some less to try the "needs a package that is not installed" branch.
set -e
TAR=$1; INSTALLED=$2
[ -f "$TAR" ] || { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }
D=$(mktemp -d "${TMPDIR:-/tmp}/dry.XXXXXX")
trap 'rm -rf "${D:?}"' EXIT
mkdir -p "$D/k" "$D/bin" "$D/tools"
tar -xf "$TAR" -C "$D/k"
mkdir "$D/esp"
if [ -f "$D/k/boot-step.sh" ]; then
	[ -n "${ESP:-}" ] && [ -f "$ESP/BOOTX64.EFI" ] || {
		echo "A boot kit needs ESP=DIR containing the previous BOOTX64.EFI (only read, never changed)"
		exit 1
	}
	cp "$ESP/BOOTX64.EFI" "$D/esp/BOOTX64.EFI"
fi
export ESP="$D/esp"
[ -f "$D/k/next.sh" ] && sh -n "$D/k/next.sh" || { echo "no next.sh, or it has a syntax error"; exit 1; }
[ -n "$INSTALLED" ] || INSTALLED="bash curl ca-certificates $(cat "$D"/k/recipes/*/info | sed -n 's/^needs *= *//p' | tr '\n' ' ')"
# Package files that the build and run-time needs expect on the laptop.
mkdir -p "$D/k/repo"
for r in "$D"/k/recipes/*/; do
	for n in $(sed -n 's/^\(build-needs\|build-tools\) *= *//p' "$r/info"); do
		[ -d "$D/k/recipes/$n" ] || : > "$D/k/repo/$n-0-1.vx"
	done
	for n in $(sed -n 's/^needs *= *//p' "$r/info"); do
		case " $INSTALLED " in *" $n "*) continue;; esac
		[ -d "$D/k/recipes/$n" ] || : > "$D/k/repo/$n-0-1.vx"
	done
done
printf 'boot_part() { return 0; }\n' > "$D/k/boot-part.sh"
cat > "$D/k/build-set.sh" <<'S'
#!/bin/sh
K=${KIT:?}; mkdir -p "$K/out"
for r in "$@"; do
	ver=$(sed -n 's/^version *= *//p' "$K/recipes/$r/info" | head -1); rel=$(sed -n 's/^release *= *//p' "$K/recipes/$r/info" | head -1)
	[ -f "$K/recipes/$r/build" ] || { echo "no build script for $r"; exit 1; }
	src=$(sed -n 's/^source *= *//p' "$K/recipes/$r/info" | head -1)
	case $src in *://*) ;; *) want=$(sed -n 's/^sha256 *= *//p' "$K/recipes/$r/info" | head -1)
		[ "$(sha256sum "$K/recipes/$r/$src" | cut -d' ' -f1)" = "$want" ] || { echo "$r: $src does not match its sha256"; exit 1; } ;; esac
	echo "== $r $ver-$rel: built (stand-in)"; : > "$K/out/$r-$ver-$rel.vx"
done
S
cat > "$D/bin/vx" <<S
#!/bin/sh
case "\$1" in
list) for p in $INSTALLED; do echo "\$p 1"; done ;;
install) shift; echo "vx install: \$*" >> "$D/installed.txt"; echo "stand-in: installing \$# package files" ;;
remove) shift; echo "vx remove: \$*" >> "$D/installed.txt" ;;
*) echo "vx \$*" ;;
esac
S
chmod +x "$D/bin/vx"
# next.sh writes to the real system in four places (the kit record, the vx boot file it reads, the /etc/os-release link, the
# links of the apps' /etc files: ETCDIR):
# its copy here points them into $D/fs, so a dry run leaves this system alone (the first version of this script did not).
mkdir -p "$D/fs/var/lib/vx" "$D/fs/etc"
sed -i -e "s|/var/lib/voidix|$D/fs/var/lib/voidix|g" -e "s|/var/lib/vx/boot|$D/fs/var/lib/vx/boot|g" -e "s|/etc/os-release|$D/fs/etc/os-release|g" -e "s|^ETCDIR=/etc$|ETCDIR=$D/fs/etc|" "$D/k/next.sh" \
	$( [ -f "$D/k/next-packages.sh" ] && echo "$D/k/next-packages.sh" )   # a kit with a boot file: the packages part (2026-11-27)
export GENS="$D/fs/generations"          # (kit/apps-step.sh: none there, so it does nothing)
printf 'current = 1\n' > "$D/fs/var/lib/vx/boot"
PATH="$D/bin:$PATH" KIT="$D/k" TOOLS="$D/tools" sh "$D/k/next.sh" > "$D/out.txt" 2>&1 || true
tail -12 "$D/out.txt"
echo "-- the pretend vx was asked to:"; sed "s|$D/k/||g" "$D/installed.txt" 2>/dev/null || echo "(nothing)"
grep -q '^ROUND OK' "$D/out.txt" || { echo "DRY RUN FAILED"; exit 1; }
