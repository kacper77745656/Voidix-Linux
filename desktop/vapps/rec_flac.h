/* The Screen Recorder's FLAC encoder (2026-12-19), our own code: the sound of a screen recording is kept lossless in the
   MP4 file, the same bits the speakers got (vaudio's mix: 16-bit stereo 48000 Hz). Written from the FLAC format
   (RFC 9639): fixed blocks of 4096 frames, each channel pair coded as left/right, left/side, side/right or mid/side
   (whichever is smallest), each channel as a constant, verbatim or fixed-predictor subframe (orders 0 to 4) with
   partitioned Rice coding. No LPC: screen sound compresses well enough this way, and the code stays small. */
#ifndef REC_FLAC_H
#define REC_FLAC_H
#include <stddef.h>
#include <stdint.h>

#define FLAC_BLOCK 4096                /* frames per FLAC frame (85 ms) */
#define FLAC_RATE 48000
#define FLAC_MAX_FRAME (FLAC_BLOCK * 2 * 3 + 64)   /* more than a frame can take (verbatim 17-bit side channel) */

struct flac {
	uint32_t rate; /* zero selects the recorder default */
	uint64_t frame_no;                 /* FLAC frames written */
	uint64_t samples;                  /* sound frames (left + right) coded */
	uint32_t min_size, max_size;       /* of the FLAC frames (bytes) */
};

void flac_init(struct flac *f);
/* One FLAC frame of n sound frames (n <= FLAC_BLOCK; less than FLAC_BLOCK only for the last), interleaved left/right,
   into out (at least FLAC_MAX_FRAME bytes). Returns its length in bytes. */
size_t flac_frame(struct flac *f, const int16_t *pcm, uint32_t n, uint8_t *out);
/* The STREAMINFO block's 34 bytes (after the frames: they hold the sizes and the length). */
void flac_streaminfo(const struct flac *f, uint8_t out[34]);

#endif
