/* The Screen Recorder's H.264 headers (2026-12-19). Our own code: the sequence and picture parameter sets and the slice
   headers the GPU's encoder is given (VA-API "packed headers"), so the stream says exactly what we chose; the GPU writes
   only the picture data. The stream is H.264 High profile, 4:2:0 8-bit, CABAC, one reference picture, P pictures only
   (nothing is reordered: a picture can be shown as soon as it is decoded), BT.709 colours in the limited range.

   Every header is a NAL unit with its start code (00 00 00 01) and emulation prevention, as the GPU expects it. */
#ifndef REC_H264_H
#define REC_H264_H
#include <stddef.h>
#include <stdint.h>

#define H264_FRAME_NUM_BITS 8          /* log2_max_frame_num: frame_num counts the pictures since the last IDR (so at most 256
                                          between two IDR pictures). Short, so no header ever holds 16 zero bits in a row */

struct h264_seq {
	int width, height;                 /* the picture (any size; the coded one is rounded up to 16 and cropped) */
	int level_idc;                     /* 51 = level 5.1, ... (h264_level) */
};

struct h264_slice {
	int idr;                           /* an IDR picture (an I picture that starts a new sequence) */
	int idr_id;                        /* idr_pic_id: differs between two IDR pictures in a row */
	unsigned frame_num;
	int qp;                            /* the picture's quantiser (1..51) */
};

/* A bit writer for one NAL unit. */
struct h264_bits {
	uint8_t *buf;
	size_t cap, bits;                  /* (bits written so far) */
	int err;                           /* the buffer was too small */
};

/* The lowest level that allows this size at `fps` pictures a second (one reference picture). */
int h264_level(int width, int height, double fps);
/* Each returns the length in bits (the start code included), 0 if buf is too small. */
size_t h264_write_sps(const struct h264_seq *q, uint8_t *buf, size_t cap);
size_t h264_write_pps(uint8_t *buf, size_t cap);
/* The slice header only: the GPU adds the picture data after it. */
size_t h264_write_slice_header(const struct h264_slice *sl, uint8_t *buf, size_t cap);

/* For tests and the MP4 file: the bits of a header, back without the emulation prevention bytes. */
size_t h264_unescape(const uint8_t *in, size_t n, uint8_t *out);

#endif
