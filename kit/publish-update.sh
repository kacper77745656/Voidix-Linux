#!/bin/bash
# Make a signed update for vupdate, try it, and put it on the internet as a release. How updates work: docs/updates.md.
#   usage: bash kit/publish-update.sh make NAME LIST      makes OUT/NAME (default kit-out/updates/NAME); nothing leaves this computer
#          bash kit/publish-update.sh check NAME          signature, checksums, and that the list fits a computer of each kind
#          bash kit/publish-update.sh publish NAME        uploads it as a release and downloads it back. Everybody gets it then.
# LIST is a text file:
#   news = TEXT                      what is new, a line for each point (several)
#   packages = FOR FOLDER NAME...    packages from FOLDER (NAME-VERSION-RELEASE.vx, the newest). FOR: - for every computer, or
#                                    cpu:znver3, gpu:amd, dev:galaxybook5pro, or several of these with commas
#   tuned = FOLDER NAME...           packages for every kind of processor in devices/generic/processors, from FOLDER/KIND (install/build-tuned.sh)
#   add = NAME                       a package that computers do not have yet
#   remove = NAME                    a package that goes
#   kernel = FILE                    a new kernel: the kit of kit/make-kernel-kit.sh. Once an update had one, every later list has it too
#   drivers = FILE                   the table of all drivers of that kernel (kit/make-drivers.sh): a computer whose parts were changed
#                                    finds its new drivers in it. Every list with a kernel needs it
#   fit = FOR FOLDER NAME...         like packages, but only for a computer that got a graphics card by another maker: Mesa for each maker
#                                    (gpu:intel, gpu:amd, gpu:nvidia), the complete one (-), and intel-media-driver (card:intel)
#   kernel-source = FILE URL         Linux itself: the file here (for its checksum) and where computers get it
# A computer with an older version gets only this list, so a list has every package that changed since the first one (m104).
# ME: the device whose own versions must be in the list (default: this computer's, if its packages are made for it).
# KEY: the private key. It never leaves this computer. Without it, computers that have Voidix cannot be updated any more.
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd)
KEY=${KEY:-$HOME/.config/voidix-signing/update.key}
OUT=${OUT:-$R/kit-out/updates}
REPO=${REPO:-kacper77745656/Voidix-Linux}
PUB=${PUB:-$R/core/update/update.pub}
PROCESSORS=${PROCESSORS:-$R/devices/generic/processors}
die() { echo "STOPPED: $*" >&2; exit 1; }
sum() { sha256sum < "$1" | cut -c1-64; }
[ $# -ge 2 ] || { sed -n '2,22s/^# \{0,1\}//p' "$0"; exit 2; }
DO=$1 NAME=$2 D=$OUT/$2
case $NAME in *[!A-Za-z0-9._-]*) die "bad name: $NAME" ;; esac

# Copies packages and writes their lines: package|fit FOR FOLDER NAME...
packages() {
	local key=$1 for=$2 from=$3 p f meta v made file; shift 3
	for p in "$@"; do
		f=$(find "$from" -maxdepth 1 -name "$p-[0-9]*.vx" 2>/dev/null | sort -V | tail -1 || :)
		[ -f "$f" ] || die "no package $p in $from"
		meta=$(vx info "$f")
		v=$(awk '$1 == "version" { print $2; exit }' <<< "$meta")-$(awk '$1 == "release" { print $2; exit }' <<< "$meta")
		[ "$p-$v.vx" = "$(basename "$f")" ] || die "$f says it is version $v"
		made=$(awk '$1 == "device" { print $2; exit }' <<< "$meta")
		case ,$for, in
		,-,|*,gpu:*|*,card:*) [ "$made" = generic ] || [ "$p" = voidix-release ] || die "$f is made for $made, not for every computer" ;;
		*",cpu:$made,"*|*",dev:$made,"*) ;;
		*) die "$f is made for $made, but listed for $for" ;;
		esac
		file=$p-$v$([ "$for" = - ] || echo ".$for" | tr ':,' '-.').vx
		cp "$f" "$D/$file"
		echo "$key = $p $v $for $(stat -c %s "$f") $(sum "$f") $NAME/$file" >> "$D/index"
	done
}

make_update() {
	list=$1 seen=" "
	[ -r "$KEY" ] || die "no key: $KEY"
	[ "$(openssl pkey -in "$KEY" -pubout)" = "$(cat "$PUB")" ] || die "the key does not belong to $PUB"
	rm -rf "${D:?}"; mkdir -p "$D"
	{
		echo voidix-update; echo "format = 1"; echo "serial = $(date +%Y%m%d%H%M)"; echo "name = $NAME"; echo "date = $(date +%Y-%m-%d)"
		sed -n 's/^news = /&/p' "$list"
	} > "$D/index"
	while read -r key eq rest; do
		[ "$eq" = "=" ] || continue
		# shellcheck disable=SC2086
		set -- $rest
		case $key in
		news) ;;
		add|remove) echo "$key = $1" >> "$D/index" ;;
		packages) packages package "$@" ;;
		fit) packages fit "$@" ;;
		tuned)
			from=$1; shift
			while read -r cpu others; do
				[ -z "$others" ] || echo "processor = $cpu $others" >> "$D/index"
				packages package "cpu:$cpu" "$from/$cpu" "$@"
			done < <(grep -v '^#' "$PROCESSORS") ;;
		kernel)
			kname=$(tar --zstd -xOf "$1" repo/kernel/NAME) version=$(tar --zstd -xOf "$1" repo/kernel/build.sh | sed -n 's/^LINUX=linux-//p')
			[ -n "$version" ] && [ "${kname%-*}" = "$version" ] || die "$1 is not a kernel kit"
			file=kernel-$kname.tar.zst; cp "$1" "$D/$file"
			echo "kernel = $kname $version $(stat -c %s "$1") $(sum "$1") $NAME/$file" >> "$D/index" ;;
		drivers)
			file=drivers-$(zstd -q -dc "$1" 2>/dev/null | sed -n '1s/^kernel	//p' || :).zst
			[[ $file =~ ^drivers-[0-9.]+\.zst$ ]] || die "$1 is not a table of drivers"
			cp "$1" "$D/$file"
			echo "drivers = $(stat -c %s "$1") $(sum "$1") $NAME/$file" >> "$D/index" ;;
		kernel-source) echo "kernel-source = $(stat -c %s "$1") $(sum "$1") $2" >> "$D/index" ;;
		*) die "$list: what is $key?" ;;
		esac
	done < "$list"
	version=$(sed -n 's/^kernel = [^ ]* \([^ ]*\) .*/\1/p' "$D/index")
	if [ -n "$version" ]; then
		grep -q '^kernel-source = ' "$D/index" || die "a kernel needs its kernel-source"
		grep -q "^drivers = .*/drivers-$version\.zst\$" "$D/index" || die "a kernel needs the table of its drivers (kit/make-drivers.sh)"
		for m in gpu:intel gpu:amd gpu:nvidia -; do
			grep -q "^fit = mesa [^ ]* $m " "$D/index" || die "no Mesa for a computer that gets another graphics card: fit = $m FOLDER mesa"
		done
	fi
	openssl pkeyutl -sign -inkey "$KEY" -rawin -in "$D/index" -out "$D/index.sig"
	first_update > "$D/first"
	echo "made $D: $(ls "$D" | wc -l) files, $(du -sm "$D" | cut -f1) MB"
}

# Voidix up to m104 has no vupdate. This file brings it, only for its first update: curl -fsSL .../releases/latest/download/first | sh
first_update() {
	cat <<'F'
#!/bin/sh
# The first update of a Voidix that has no vupdate yet (up to m104). It gets vupdate with it; later: Settings, System, Updates.
set -eu
[ "$(id -u)" = 0 ] && [ -d /var/lib/vx/generations ] || { echo "This is for an installed Voidix."; exit 1; }
[ ! -x /usr/bin/vupdate ] || exec /usr/bin/vupdate install
D=/run/vupdate-first; rm -rf "$D"; mkdir -p "$D/lib"
F
	echo "base64 -d > \"\$D/vupdate\" <<'X'"; base64 "$R/core/update/vupdate"; echo X
	echo "base64 -d > \"\$D/lib/bootentry.py\" <<'X'"; base64 "$R/core/update/bootentry.py"; echo X
	echo "base64 -d > \"\$D/lib/parts.py\" <<'X'"; base64 "$R/core/update/parts.py"; echo X
	echo "cat > \"\$D/lib/update.pub\" <<'X'"; cat "$PUB"; echo X
	cat <<'F'
cat > "$D/fetch" <<'X'
exec curl -fsSL --proto =https --proto-redir =https --retry 3 --connect-timeout 30 --speed-limit 1000 --speed-time 60 --max-filesize "$3" -o "$2" -- "$1"
X
VUPDATE_LIB=$D/lib VUPDATE_FETCH="sh $D/fetch" exec sh "$D/vupdate" install
F
}

check_update() {
	[ -s "$D/index" ] || die "no $D/index (make it first)"
	openssl pkeyutl -verify -pubin -inkey "$PUB" -rawin -in "$D/index" -sigfile "$D/index.sig" > /dev/null || die "the signature is wrong"
	sh -n "$D/first" || die "the file for the first update is broken"
	while read -r p v for size want path; do
		f=$D/${path##*/}
		[ "$(stat -c %s "$f")" = "$size" ] && [ "$(sum "$f")" = "$want" ] || die "$f does not match the list"
	done < <(sed -n 's/^package = //p; s/^fit = //p; s/^kernel = \([^ ]*\) \([^ ]*\)/\1 \2 -/p; s/^drivers = /drivers - - /p' "$D/index")
	# Every package that this computer has in a version of its own must come in that version, or an update would make it slower.
	me=${ME-$(sed -n 's/^device = //p' /var/lib/vx/generations/*/lib/vx/db/voidix-core/meta 2>/dev/null | sort -u | grep -v generic | head -1 || :)}
	if [ -n "$me" ]; then
		for p in $(sed -n 's/^package = \([^ ]*\) .*/\1/p' "$D/index" | sort -u); do
			grep -q "^package = $p [^ ]* [^ ]*\(dev\|cpu\):$me[ ,]" "$D/index" || die "$p has no version for $me"
		done
	fi
	for n in $(sed -n 's/^\(add\|remove\) = //p' "$D/index"); do
		case $n in siups|homelab-launcher|vmedia-local) die "$n is a private package" ;; esac
	done
	echo "check OK: $(grep -c '^package = ' "$D/index") packages$(sed -n 's/^kernel = \([^ ]*\) \([^ ]*\) .*/, kernel \1 (\2)/p' "$D/index")"
}

# Computers take a kernel only when its name is newer. $1: the kernel line that is out (may be empty), $2: the one of this update.
newer_kernel() {
	[ -n "$1" ] || return 0
	[ -n "$2" ] || die "the update before this one has a kernel (${1%% *}), so this list needs that one or a newer one"
	case $(vx vercmp "${2%% *}" "${1%% *}") in
	newer) ;;
	same) [ "$(cut -d' ' -f4 <<< "$1")" = "$(cut -d' ' -f4 <<< "$2")" ] || die "the kernel kit is another one than the one that is out as ${1%% *}, but has the same name: use that file, or commit the changes and make it again" ;;
	*) die "the kernel ${2%% *} is older than the one that is out (${1%% *})" ;;
	esac
}

publish_update() {
	check_update
	bash "$R/tests/update/pc-kinds.sh" "$D" || die "this update does not install on every kind of PC"
	git -C "$R" fetch -q origin main
	[ -z "$(git -C "$R" status --porcelain)" ] && [ "$(git -C "$R" rev-parse HEAD)" = "$(git -C "$R" rev-parse origin/main)" ] ||
		die "commit and push the sources of this update first"
	out=$(curl -fsSL "https://github.com/$REPO/releases/latest/download/index" 2>/dev/null || :)
	last=$(sed -n 's/^serial = //p' <<< "$out")
	[ "$(sed -n 's/^serial = //p' "$D/index")" -gt "${last:-0}" ] || die "a newer update is out already: make this one again"
	newer_kernel "$(sed -n 's/^kernel = //p' <<< "$out")" "$(sed -n 's/^kernel = //p' "$D/index")"
	gh release view "$NAME" -R "$REPO" > /dev/null 2>&1 && die "the release $NAME is there already"
	{ sed -n 's/^news = /- /p' "$D/index"; echo; echo "In Voidix: Settings, System, Updates, or \`vupdate\` in Terminal."
		printf '\nA Voidix that has no Updates page yet (up to m104), once in Terminal:\n```\ncurl -fsSL https://github.com/%s/releases/latest/download/first | sh\n```\n' "$REPO"; } > "$OUT/$NAME.notes"
	# A draft first: computers see the release only when every file is there.
	gh release create "$NAME" -R "$REPO" --draft --target "$(git -C "$R" rev-parse HEAD)" --title "Voidix $NAME" --notes-file "$OUT/$NAME.notes" "$D"/*
	gh release edit "$NAME" -R "$REPO" --draft=false --latest
	T=$(mktemp -d "$OUT/back.XXXXXX"); trap 'rm -rf "${T:?}"' EXIT
	# (eight at a time, and none may stand still: one dead connection held this up for hours with m109)
	bad=$(printf '%s\0' "$D"/* | xargs -0 -P 8 -I{} sh -c 'n=$(basename "$1"); curl -fsSL --retry 5 --retry-all-errors --connect-timeout 20 --speed-limit 1000 --speed-time 20 -o "$2/$n" "$3/$n" 2>/dev/null && cmp -s "$1" "$2/$n" || echo "$n"' \
		sh {} "$T" "https://github.com/$REPO/releases/download/$NAME")
	[ -z "$bad" ] || die "not the same on the internet: $bad: gh release delete $NAME"
	i=0          # (GitHub needs a few seconds, with m112 over a minute, until "latest" is the new one)
	until curl -fsSL -o "$T/latest" "https://github.com/$REPO/releases/latest/download/index" 2>/dev/null && cmp -s "$D/index" "$T/latest"; do
		i=$((i + 1)); [ $i -lt 100 ] || die "it is online, but the newest release is not this one"
		sleep 3
	done
	echo "published $NAME, and every file downloaded back the same"
}

case $DO in
make) [ $# = 3 ] || die "make needs NAME and LIST"; make_update "$3"; check_update ;;
check) check_update ;;
publish) publish_update ;;
*) die "make, check or publish" ;;
esac
