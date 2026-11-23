/* (2026-11-23) kms_in_formats (desktop/vcomp/kms.c): the layouts (modifiers) a plane takes for one picture format, read from
   its IN_FORMATS blob, as vcomp now does to make its screen buffers in the screen's own (tiled) layout. Made-up blobs:
   a list like an Intel screen's (XRGB8888 with linear, X-tiled, 4-tiled and a compressed one; ARGB8888 without the
   compressed one; a format that has no modifiers), a format whose index needs the second 64-bit window (offset 64),
   a format not in the list, and broken blobs (too short, offsets past the end). Usage: sh tests/vcomp/in-formats.sh */
#include "kms.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <drm/drm_fourcc.h>

static int pass, fail;
static void check(int ok, const char *what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (ok) pass++; else fail++; }

/* A blob: nf formats (fmts), nm modifier entries (mods). */
static size_t make(uint8_t *buf, const uint32_t *fmts, int nf, const struct drm_format_modifier *mods, int nm)
{
	struct drm_format_modifier_blob h = { 1, 0, (uint32_t)nf, sizeof h, (uint32_t)nm, 0 };
	h.modifiers_offset = (uint32_t)((sizeof h + 4 * (size_t)nf + 7) & ~(size_t)7);
	memset(buf, 0, 8192);
	memcpy(buf, &h, sizeof h);
	memcpy(buf + sizeof h, fmts, 4 * (size_t)nf);
	memcpy(buf + h.modifiers_offset, mods, sizeof *mods * (size_t)nm);
	return h.modifiers_offset + sizeof *mods * (size_t)nm;
}

static int has(const uint64_t *l, int n, uint64_t m) { for (int i = 0; i < n; i++) if (l[i] == m) return 1; return 0; }

int main(void)
{
	static uint8_t buf[8192];
	uint64_t out[16];
	const uint64_t CCS = fourcc_mod_code(INTEL, 16);
	uint32_t f1[3] = { DRM_FORMAT_XRGB8888, DRM_FORMAT_ARGB8888, DRM_FORMAT_NV12 };
	struct drm_format_modifier m1[4] = {
		{ 0x7, 0, 0, DRM_FORMAT_MOD_LINEAR },          /* all three */
		{ 0x3, 0, 0, I915_FORMAT_MOD_X_TILED },        /* XRGB, ARGB */
		{ 0x3, 0, 0, I915_FORMAT_MOD_4_TILED },
		{ 0x1, 0, 0, CCS },                            /* XRGB only */
	};
	size_t len = make(buf, f1, 3, m1, 4);
	int n = kms_in_formats(buf, len, DRM_FORMAT_XRGB8888, out, 16);
	check(n == 4 && has(out, n, DRM_FORMAT_MOD_LINEAR) && has(out, n, I915_FORMAT_MOD_X_TILED) && has(out, n, I915_FORMAT_MOD_4_TILED) && has(out, n, CCS),
	      "XRGB8888: linear, X-tiled, 4-tiled and the compressed one");
	n = kms_in_formats(buf, len, DRM_FORMAT_ARGB8888, out, 16);
	check(n == 3 && !has(out, n, CCS), "ARGB8888: three, not the compressed one");
	n = kms_in_formats(buf, len, DRM_FORMAT_NV12, out, 16);
	check(n == 1 && out[0] == DRM_FORMAT_MOD_LINEAR, "NV12: linear only");
	n = kms_in_formats(buf, len, DRM_FORMAT_RGB565, out, 16);
	check(n == 0, "a format not in the list: none");
	n = kms_in_formats(buf, len, DRM_FORMAT_XRGB8888, out, 2);
	check(n == 2, "at most max are given");
	/* 70 formats: XRGB8888 at index 66 is in the second window (offset 64, bit 2) */
	uint32_t f2[70];
	for (int i = 0; i < 70; i++) f2[i] = fourcc_code('T', 'S', (char)('0' + i / 10), (char)('0' + i % 10));
	f2[66] = DRM_FORMAT_XRGB8888;
	struct drm_format_modifier m2[3] = {
		{ ~0ull, 0, 0, I915_FORMAT_MOD_Y_TILED },       /* formats 0..63 only */
		{ 1ull << 2, 64, 0, I915_FORMAT_MOD_4_TILED },  /* format 66 */
		{ 1ull << 3, 64, 0, I915_FORMAT_MOD_X_TILED },  /* format 67 */
	};
	len = make(buf, f2, 70, m2, 3);
	n = kms_in_formats(buf, len, DRM_FORMAT_XRGB8888, out, 16);
	check(n == 1 && out[0] == I915_FORMAT_MOD_4_TILED, "a format past the first 64: its window's bit is read");
	check(kms_in_formats(buf, 10, DRM_FORMAT_XRGB8888, out, 16) == -1, "a blob shorter than its header: not valid");
	check(kms_in_formats(buf, len - 8, DRM_FORMAT_XRGB8888, out, 16) == -1, "modifiers past the end: not valid");
	struct drm_format_modifier_blob h;
	memcpy(&h, buf, sizeof h);
	h.formats_offset = 1u << 30;
	memcpy(buf, &h, sizeof h);
	check(kms_in_formats(buf, len, DRM_FORMAT_XRGB8888, out, 16) == -1, "formats past the end: not valid");
	printf("%d passed, %d failed\n", pass, fail);
	return fail != 0;
}
