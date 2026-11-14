#!/bin/sh
# (2026-11-14) vcomp tells apps the GPU's RENDER node (renderD128), not the screen node it has open (card0): sandboxed apps only
# have the render node, and Mesa found nothing when told card0 (LibreWolf drew on the CPU). This checks gpu_render_node_of()
# on a made-up sysfs tree: the render node next to card0 is found, a GPU without one gives -1 (vcomp then keeps card0).
# Usage: sh tests/vcomp/rendernode.sh   (from anywhere; builds desktop/vcomp/devnode.c with the host compiler)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
trap 'rm -rf $T' EXIT
mkdir -p $T/sys/devices/pci0000:00/0000:00:02.0/drm/card0 $T/sys/devices/pci0000:00/0000:00:02.0/drm/renderD128 $T/sys/dev/char
echo 226:0 > $T/sys/devices/pci0000:00/0000:00:02.0/drm/card0/dev
echo 226:128 > $T/sys/devices/pci0000:00/0000:00:02.0/drm/renderD128/dev
mkdir -p $T/sys/devices/platform/simple-framebuffer.0/drm/card1
echo 226:1 > $T/sys/devices/platform/simple-framebuffer.0/drm/card1/dev
mkdir $T/sys/dev/char/226:0 $T/sys/dev/char/226:1
ln -s ../../../devices/pci0000:00/0000:00:02.0 $T/sys/dev/char/226:0/device
ln -s ../../../devices/platform/simple-framebuffer.0 $T/sys/dev/char/226:1/device
cat > $T/t.c <<'C'
#include <stdio.h>
#include <sys/sysmacros.h>
int gpu_render_node_of(const char *sys, unsigned ma, unsigned mi, unsigned long long *dev);
int main(int argc, char **argv)
{
	unsigned long long d = 0;
	int bad = 0;
	if (gpu_render_node_of(argv[1], 226, 0, &d) || major(d) != 226 || minor(d) != 128) { printf("FAIL card0: %d %u:%u\n", gpu_render_node_of(argv[1], 226, 0, &d), major(d), minor(d)); bad = 1; }
	else printf("ok   card0 -> 226:128\n");
	d = 7;
	if (gpu_render_node_of(argv[1], 226, 1, &d) != -1 || d != 7) { printf("FAIL card1 (no render node) changed or found\n"); bad = 1; }
	else printf("ok   card1 (no render node) -> -1\n");
	if (gpu_render_node_of(argv[1], 226, 9, &d) != -1) { printf("FAIL unknown device\n"); bad = 1; }
	else printf("ok   unknown device -> -1\n");
	return bad;
}
C
cc -Wall -fsanitize=address,undefined -I"$HERE/../../desktop/vcomp" -o $T/t $T/t.c "$HERE/../../desktop/vcomp/devnode.c"
$T/t $T/sys
