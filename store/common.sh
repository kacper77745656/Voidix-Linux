# Helpers for the scripts of the catalogue (store/README.md). They run in vstore's sandbox: $SRC the downloads, $DEST the app's new
# folder (it becomes /var/apps/ID), $HERE the recipe. Run by itself, without a script of the app: the one archive is unpacked.

# The files of a system package ($DEST/usr/...) as an app folder: usr/ goes away, the app's own /etc files are in etc/, and every
# text file that names the old places names the new ones.
relocate() {
	id=$1
	cd "$DEST"
	for d in usr/*; do mv "$d" .; done
	rmdir usr
	if [ -d "share/voidix/app-etc/$id" ]; then mv "share/voidix/app-etc/$id" etc; fi
	mv "share/apps/$id.app" "$id.app"
	rm -rf share/voidix share/apps
	grep -rIlE "/usr/(bin|lib|share)/$id" . | while read -r f; do
		sed -i -E "s,/usr/(bin|lib|share)/$id,/var/apps/$id/\\1/$id,g" "$f"
	done
	cd /
}

# Packages of Arch Linux: what $@ names (paths in them), into the folder $1.
arch() {
	to=$1; shift
	for p in "$SRC"/*.pkg.tar.zst; do
		tar --zstd -xf "$p" -C "$to" --wildcards --no-wildcards-match-slash "$@" 2>/dev/null || true      # (each has only some of them)
	done
}

# Programs from elsewhere need libraries of this system: when one is missing (an app made for a newer Voidix), it is said now and not
# by an app that does not open. $1: folders with the app's own libraries; the rest: its programs.
libraries() {
	own=$1; shift
	miss=$(for p; do LD_LIBRARY_PATH=$own ldd "$p" 2>/dev/null | sed -n 's/^[[:space:]]*\(.*\) => not found.*/\1/p'; done | sort -u | tr '\n' ' ')
	[ -z "$miss" ] || { echo "this Voidix does not have: $miss"; exit 9; }
}

case "$0" in */common.sh)
	for f in "$SRC"/*; do case $f in
		*.tzst) tar --zstd -xf "$f" -C "$DEST" --no-same-owner ;;
		*)      tar -xf "$f" -C "$DEST" --no-same-owner ;;
	esac; done ;;
esac
