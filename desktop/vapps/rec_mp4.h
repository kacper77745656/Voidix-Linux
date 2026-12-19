/* The Screen Recorder's MP4 file (2026-12-19), our own code, written from ISO/IEC 14496-12 (the ISO base media file
   format), 14496-15 (H.264 in it: avc1 and avcC) and the FLAC-in-ISO-BMFF encapsulation (fLaC and dfLa).

   The pictures and the sound go into one mdat box as they come (each picture and each FLAC frame is a sample of its own);
   the index (moov) is written at the end, so a file is only playable once mp4_end has run. Times are kept as they came:
   the pictures are as far apart as the screen changes were (a variable frame rate, 90 kHz clock). */
#ifndef REC_MP4_H
#define REC_MP4_H
#include <stddef.h>
#include <stdint.h>

struct mp4_track {
	uint64_t *off;                     /* each sample's place in the file */
	uint32_t *size;
	uint64_t *t;                       /* video: when it was taken (us from the start); audio: its length in frames */
	uint8_t *sync;                     /* video: a picture the player can start at (IDR) */
	size_t n, cap;
};

struct mp4 {
	int fd;
	int err;                           /* errno of the first failure */
	uint64_t pos;                      /* the file's length so far */
	unsigned char *buf;
	size_t used;
	uint64_t mdat;                     /* where the mdat box starts */
	int width, height;
	uint8_t sps[64], pps[64];          /* the parameter sets (NAL units without start codes) */
	size_t sps_len, pps_len;
	int sound;                         /* there is a sound track */
	struct mp4_track v, a;
};

int mp4_begin(struct mp4 *m, int fd, int width, int height, int sound);      /* 0 or -errno */
/* One coded picture as the encoder gave it (NAL units with start codes; parameter sets are taken out and kept for the
   index). `t_us` is its time from the start. */
void mp4_video(struct mp4 *m, const uint8_t *annexb, size_t n, int sync, uint64_t t_us);
void mp4_audio(struct mp4 *m, const uint8_t *frame, size_t n, uint32_t frames);
/* Writes the index and closes the file. `end_us` is the end of the recording (the last picture lasts until then);
   `streaminfo` is the FLAC STREAMINFO (when there is sound). 0 or -errno. */
int mp4_end(struct mp4 *m, uint64_t end_us, const uint8_t streaminfo[34]);
uint64_t mp4_bytes(const struct mp4 *m);

#endif
