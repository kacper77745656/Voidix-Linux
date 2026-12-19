/* The Screen Recorder's sound (2026-12-19): listening to what the speakers get (vaudio's VA_HELLO_MONITOR, see
   core/vaudio/proto.h) and writing it as a WAV file. Our own code.

   The sound is vaudio's mix: every app, stereo 48000 Hz, before device volume. Use the 32-bit monitor for high-resolution WAV and the original monitor for 16-bit video audio. vaudio sends nothing while nothing plays; rs_take fills those gaps with silence by
   the time stamps, so the sound stays in step with the clock (CLOCK_MONOTONIC) and with the video. */
#ifndef REC_SOUND_H
#define REC_SOUND_H
#include <stdint.h>
#include <stdio.h>

#define RS_RATE 48000
#define RS_CHANNELS 2

struct rs {
	int fd;                       /* the connection; watch it, call rs_take when it is readable */
	struct va_ring *ring;
	size_t maplen;
	uint32_t frames;
	int wide;
	long long t0;                 /* the recording's start (CLOCK_MONOTONIC ns): frame 0 */
	uint64_t out;                 /* frames handed on so far (silence included) */
	long long last_signal_ns;     /* last batch with a nonzero sample, zero until sound arrives */
	int lost;                     /* vaudio said the app did not read in time at least once */
};

/* Connect to vaudio ($VAUDIO_SOCKET or /run/vaudio/sock) and start listening; t0 is frame 0's time. 0, or -errno
   (EACCES: not allowed; ENOENT/ECONNREFUSED: no sound). */
int rs_open(struct rs *s, long long t0);
int rs_open32(struct rs *s, long long t0);
/* Read what has come; hands it on in order through put (silence for the gaps). Returns 0, or -1 if vaudio has gone. */
typedef void (*rs_put)(void *ud, const int16_t *frames, uint32_t n);
typedef void (*rs_put32)(void *ud, const int32_t *frames, uint32_t n);
int rs_take(struct rs *s, rs_put put, void *ud);
int rs_take32(struct rs *s, rs_put32 put, void *ud);
/* Silence up to time `until` (ns), for the end of a recording. */
void rs_pad_to(struct rs *s, long long until, rs_put put, void *ud);
void rs_pad_to32(struct rs *s, long long until, rs_put32 put, void *ud);
void rs_close(struct rs *s);
long long rs_now_ns(void);

/* A WAV file being written: PCM 16-, 24- or 32-bit stereo 48000. If it grows past 4 GiB it becomes RF64 at the end (the place for that
   is kept by a JUNK chunk at the start, the EBU's way). */
struct wav {
	int fd;
	unsigned bits;
	uint64_t bytes;               /* sound data so far */
	unsigned char buf[65536];
	size_t used;
	int err;                      /* errno of the first failed write */
};
int wav_begin_bits(struct wav *w, int fd, unsigned bits);
int wav_begin(struct wav *w, int fd);          /* 0 or -errno */
void wav_put(void *w, const int16_t *frames, uint32_t n);
void wav_put32(void *w, const int32_t *frames, uint32_t n);
int wav_end(struct wav *w);                    /* finishes and closes; 0 or -errno */

/* "Recording N.ext" in dir (made if needed): the next number after the highest there. Returns an open fd (O_EXCL) and the
   name, or -1 (errno). */
int rec_new_file(const char *dir, const char *prefix, const char *ext, char *name, size_t namelen);
int rec_mkdirs(const char *path);

#endif
