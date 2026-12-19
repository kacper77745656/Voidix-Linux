#ifndef EDITWAV_H
#define EDITWAV_H
#include <stdint.h>
#include <sys/stat.h>

/* All intervals are half-open and measured in whole interleaved frames. */
typedef int64_t Frame;
struct span { Frame start, count; };
struct cut {
	Frame length, a, b;
	int n;
	struct span parts[129];
};
struct source {
	int fd, channels, bits, stride, rate;
	Frame offset, frames;
	struct stat original;
};
int wav_read(struct source *s, const char *path);
int slice(struct cut *out, const struct cut *in, Frame a, Frame b, int remove);
int stream(const struct source *s, const struct cut *c, Frame a, Frame b,
           int (*sink)(void *, const unsigned char *, int), void *ctx);
typedef int (*wave_sink)(void *, const unsigned char *, int);
typedef int (*wave_render)(void *, wave_sink, void *);
int write_wave(const struct source *, Frame, const char *, wave_render, void *);
int export_wave(const struct source *s, const struct cut *c, const char *path);
int32_t sample32(const unsigned char *p, int bits);
#endif
