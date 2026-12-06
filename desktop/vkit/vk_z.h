/* vk_z: our own deflate, the compression of PNG and zip files (RFC 1950 and 1951), in place of zlib (desktop review,
   2026-12-07; maintainer: "as light as possible"). Inflating reads PNG icons, pictures and wallpapers (vk_png.c); deflating
   writes screenshots (Snipping) and .docx / .xlsx files (vzip.c). The compressor is greedy LZ77 with hash chains of 32,
   as zlib's level 3, and a Huffman table of its own for each block (or the fixed one, or no compression, whichever is
   smallest). */
#ifndef VKIT_VK_Z_H
#define VKIT_VK_Z_H
#include <stddef.h>
#include <stdint.h>

uint32_t vk_crc32(uint32_t crc, const void *data, size_t n);        /* start with 0 */
uint32_t vk_adler32(uint32_t adler, const void *data, size_t n);    /* start with 1 */

/* Inflate `in` into `out` (at most `outmax` bytes). `zlib`: the data has zlib's header and check (PNG); else it is raw
   (zip). Returns the number of bytes written, or -1 if the data is damaged, cut short or more than `outmax`. */
long vk_inflate(const void *in, size_t n, void *out, size_t outmax, int zlib);

/* Deflate `n` bytes; with zlib's header and check if `zlib`. Returns malloc'd bytes (*outn of them), NULL if memory ran out. */
uint8_t *vk_deflate(const void *in, size_t n, size_t *outn, int zlib);

#endif
