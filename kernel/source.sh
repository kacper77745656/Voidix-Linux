# The patched source of Linux in $WORK/kernel-src/$LINUX, unpacked from $WORK/sources. Sourced by kernel/build.sh and install/options.sh,
# which set REPO, WORK and LINUX. It is made anew only when Linux or the patches change, so that small changes build in a moment.
# (The version is part of the stamp: a new kernel with the same patches must be unpacked and patched afresh. Until 7.3.5
# (2026-11-20) the stamp read a .tar.xz.sig file that never existed, so only the patches counted.)
KSRC=$WORK/kernel-src/$LINUX
STAMP=$( (echo "$LINUX"; cat "$REPO"/kernel/patches/*.patch) 2>/dev/null | sha256sum | cut -c1-16)
if [ "$(cat "$WORK/kernel-src/.stamp" 2>/dev/null)" != "$STAMP" ]; then
	rm -rf "$WORK/kernel-src" "$WORK"/kernel-obj/"${DEVICE:-none}"*
	mkdir -p "$WORK/kernel-src"
	tar -C "$WORK/kernel-src" -xf "$WORK/sources/$LINUX.tar.xz"
	for p in "$REPO"/kernel/patches/*.patch; do
		[ -e "$p" ] || continue
		echo "== patch $(basename "$p")"
		patch -d "$KSRC" -p1 --quiet < "$p"
	done
	echo "$STAMP" > "$WORK/kernel-src/.stamp"
fi
