#!/bin/sh
# Let the real one-minute deadline fire, then interrupt only the isolated editor.
set -eu
B=${B:-$HOME/vwork/plain}
APP=${APP:-$B/desktop/vapps/vmedia}
T=$(mktemp -d /tmp/vmedia-recovery.XXXXXX)
trap 'rm -rf "$T"' EXIT
mkdir "$T/Downloads" "$T/look"
printf 'palette 4\nanim off\n' > "$T/look/look"
run_editor() {
    mkdir "$T/$1"
    HH_LOOK="$T/look" "$B/hh" "$T/$1" /usr/share/fonts/inter "$T/script" 1440 900 >"$T/log" 2>&1 &
    hp=$!
    sleep .15
    HOME="$T" XDG_RUNTIME_DIR="$T/$1" WAYLAND_DISPLAY=wayland-0 VWIN_LOOK_DIR="$T/look" "$APP" &
    ap=$!
}
cat >"$T/script" <<END
410 click 792 482
630 click 704 383
900 click 540 345
1050 click 540 345
1320 click 490 608
65000 quit
END
run_editor before
sleep 63
kill -KILL "$ap"
wait "$ap" 2>/dev/null || :
wait "$hp"
cp "$T"/.vmedia-recovery-*/song.vmedia "$T/expected"
cat >"$T/script" <<END
620 chord 29 31
810 key 28
1200 chord 29 17
1600 quit
END
run_editor after
wait "$hp"
wait "$ap"
cmp "$T/expected" "$T/Downloads/Song.vmedia"
test ! -d "$T"/.vmedia-recovery-*
echo "Minute autosave, interrupted session, restore, manual save and cleanup passed"
