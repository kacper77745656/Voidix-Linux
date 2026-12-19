#!/bin/sh
# Test drive-to-drive drag and drop without accessing a real disk. Only the
# removable-volume backend is substituted: Files, fops and the compositor
# are the normal native build. Usage: sh tests/files/media-drag.sh
set -eu
B=${B:-$HOME/vwork/plain}
T=$(mktemp -d /tmp/voidix-media-drag.XXXXXX)
mkdir -p "$T/sock" "$T/home/Documents" "$T/home/Downloads" "$T/home/Gallery" "$T/one" "$T/two"
printf 'test audio\n' > "$T/home/music.wav"
# A drive can be mounted by dropping onto it, and ejected from the sidebar.
cat > "$T/stub.c" <<'C'
#include "media.h"
#include "fops.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct media *media;
int media_count;
void media_scan(void)
{
	if (media) return;
	media_count = 2;
	media = calloc(2, sizeof *media);
	for (int i = 0; i < 2; i++) {
		snprintf(media[i].mountpoint, sizeof media[i].mountpoint, "%s/%s",
		         getenv("MEDIA_TEST_DIR"), i ? "two" : "one");
		snprintf(media[i].label, sizeof media[i].label, "Test drive %d", i + 1);
	}
}
struct media *media_for(const char *p)
{
	for (int i = 0; i < media_count; i++)
		if (fops_inside(media[i].mountpoint, p)) return &media[i];
	return NULL;
}
int media_mount(struct media *m) { m->mounted = 1; return 0; }
int media_eject(struct media *m) { m->mounted = 0; return 0; }
int media_watch(void) { return -1; }
int media_event(int fd) { (void)fd; return 0; }
int media_pin(const char *p) { return open(p, O_RDONLY | O_DIRECTORY); }
C
cc -I"$B/desktop/vapps" -c "$T/stub.c" -o "$T/stub.o"
make -s -C "$B/desktop" -f Makefile -f - MEDIA_TEST="$T" "$T/vfiles" <<'MAKE'
$(MEDIA_TEST)/vfiles: vapps/files.o vapps/fops.o $(VAPPS_LIB) $(MEDIA_TEST)/stub.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ -L$(DEPS)/lib -lwayland-client -lm
MAKE
cat > "$T/script" <<'HH'
1500 click 1400 900
2000 down 418 369
2100 move 430 381
2200 move 380 410
2300 move 320 447
2400 move 320 448
2500 up
3500 click 320 447
4000 down 418 255
4100 move 430 267
4200 move 375 370
4300 move 320 495
4400 move 320 496
4500 up
5500 click 320 495
6000 down 418 255
6100 move 430 267
6200 move 375 240
6300 move 320 224
6400 move 320 225
6500 up
7500 quit
HH
HH_SCALE=2 HH_NO_GRAB=1 "$B/hh" "$T/sock" /usr/share/fonts/inter "$T/script" 2880 1800 > "$T/hh.log" 2>&1 &
hp=$!
sleep 0.6
env -i PATH=/usr/bin:/bin XDG_RUNTIME_DIR="$T/sock" WAYLAND_DISPLAY=wayland-0 VFILES_HOME="$T/home" MEDIA_TEST_DIR="$T" VFILES_DEBUG=1 "$T/vfiles" > "$T/vf.log" 2>&1 &
fp=$!
wait "$hp"
kill "$fp" 2>/dev/null || true
for dest in "$T/one/music.wav" "$T/two/music.wav" "$T/home/Documents/music.wav"; do
	if ! cmp -s "$T/home/music.wav" "$dest"; then
		echo "FAIL: copy missing or different (test data in $T)"
		exit 1
	fi
done
echo "PASS: home to USB, USB to USB, USB to home; original files preserved"
