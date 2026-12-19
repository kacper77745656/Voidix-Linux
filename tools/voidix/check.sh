#!/bin/sh
# Checks what the desktop build and the headless tests need on this machine. Usage: sh tools/voidix/check.sh [PREFIX]  (default /usr)
# Prints OK or MISSING for each item and a list of what is missing at the end. Changes nothing.
P=${1:-/usr}
miss=""
ok() { echo "OK       $1"; }
no() { echo "MISSING  $1"; miss="$miss $1"; }
tool() { command -v "$1" >/dev/null 2>&1 && ok "tool $1" || no "tool $1"; }
for t in cc make perl tar; do tool $t; done
[ -x "$P/bin/wayland-scanner" ] && ok "wayland-scanner" || no "wayland-scanner ($P/bin)"
INC="-I$P/include -I$P/include/libdrm"
for h in wayland-server.h wayland-client.h xf86drm.h libinput.h xcb/xcb.h xcb/composite.h xcb/xfixes.h xcb/res.h EGL/egl.h GLES2/gl2.h gbm.h alsa/asoundlib.h libavfilter/avfilter.h libavcodec/avcodec.h libavformat/avformat.h libswresample/swresample.h; do
  echo "#include <$h>" | cc $INC $MUSIC_CFLAGS -E -x c - >/dev/null 2>&1 && ok "header $h" || no "header $h"
done
for l in wayland-server xcb xcb-composite xcb-xfixes xcb-res drm asound avfilter avformat avcodec swresample avutil; do
  echo 'int main(void){return 0;}' | cc -x c - -L$P/lib $MUSIC_LDFLAGS -l$l -o /dev/null 2>/dev/null && ok "library $l" || no "library $l"
done
echo 'int main(void){return 0;}' | cc -x c - -fsanitize=address,undefined -o /dev/null 2>/dev/null && ok "asan/ubsan (only the asan test mode needs it)" || no "asan/ubsan (only the asan test mode needs it)"
echo
[ -z "$miss" ] && echo "ALL OK: the desktop build and the headless tests can run here." || echo "MISSING:$miss"
