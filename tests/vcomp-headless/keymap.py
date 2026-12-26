#!/usr/bin/python3 -I
"""The keyboard maps vcomp sends to apps and the table of our own programs, compared with xkbcommon's UK and US layouts, key by
key and with Shift. usage: python3 -I tests/vcomp-headless/keymap.py     (needs a C compiler and libxkbcommon; a second)"""
import ctypes as c, os, subprocess, sys, tempfile
R = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
T = tempfile.mkdtemp(dir="/var/tmp")
open(T + "/t.c", "w").write("""
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "keymap.h"
#include "keyboard.h"
int main(int n, char **a) {
	int us = !strcmp(a[2], "us");
	if (*a[1] == 'm') { char *b = malloc(vcomp_keymap_size + 200); if (us) { unsigned long z = vcomp_keymap_us(b); if (strlen(b) + 1 != z || z > vcomp_keymap_size + 200) return 1; fputs(b, stdout); } else fputs(vcomp_keymap, stdout); }
	else for (unsigned k = 0; k <= KEY_MAX; k++) { const uint32_t *r = keyboard_row(k, us); uint32_t s = r[1] ? r[1] : r[0] >= 'a' && r[0] <= 'z' ? r[0] - 32 : r[0]; if (r[0]) printf("%u %u %u\\n", k, r[0], s); }
	return 0; }""")
subprocess.run(["cc", "-Wall", "-Wextra", "-Wno-unused-parameter", "-I" + R + "/desktop/vcomp", "-I" + R + "/core/lib", "-o", T + "/t", T + "/t.c",
                R + "/desktop/vcomp/keymap_gb.c", R + "/desktop/vcomp/keymap_us.c"], check=True)
x = c.CDLL("libxkbcommon.so.0")
for f in "xkb_context_new xkb_keymap_new_from_names xkb_keymap_new_from_string xkb_state_new".split(): getattr(x, f).restype = c.c_void_p
x.xkb_state_key_get_utf32.restype = c.c_uint32
class Names(c.Structure): _fields_ = [(n, c.c_char_p) for n in "rules model layout variant options".split()]
ctx = c.c_void_p(x.xkb_context_new(0)); bad = 0
def types(km, key, shift):
    st = c.c_void_p(x.xkb_state_new(c.c_void_p(km))); x.xkb_state_update_mask(st, shift, 0, 0, 0, 0, 0)
    r = x.xkb_state_key_get_utf32(st, key + 8); x.xkb_state_unref(st); return r
for layout in "gb", "us":
    real = x.xkb_keymap_new_from_names(ctx, c.byref(Names(b"evdev", b"pc105", layout.encode(), b"", b"")), 0)
    ours = x.xkb_keymap_new_from_string(ctx, subprocess.run([T + "/t", "m", layout], stdout=subprocess.PIPE, check=True).stdout, 1, 0)
    if not real or not ours: print("FAIL", layout, "map does not load", real, ours); bad = 1; continue
    x.xkb_keymap_layout_get_name.restype = c.c_char_p
    names = [x.xkb_keymap_layout_get_name(c.c_void_p(m), 0).decode() for m in (real, ours)]
    diff = [(k, s) for k in range(1, 248) for s in (0, 1) if types(real, k, s) != types(ours, k, s)]
    own = [tuple(map(int, l.split())) for l in subprocess.run([T + "/t", "t", layout], stdout=subprocess.PIPE).stdout.decode().splitlines()]
    # the number pad: ours always types numbers, xkb only with Num Lock
    odd = [(k, chr(a), chr(b)) for k, a, b in own if not 71 <= k <= 83 and (types(real, k, 0), types(real, k, 1)) != (a, b)]
    ok = not diff and not odd and names[0] == names[1] and len(own) > 45
    print("ok  " if ok else "FAIL", layout, names, "apps differ in", diff, "- our programs differ in", odd, "-", len(own), "keys"); bad |= not ok
subprocess.run(["rm", "-rf", T]); sys.exit(bad)
