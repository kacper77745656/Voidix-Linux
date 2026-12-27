#ifndef MUSIC_AUDIO_H
#define MUSIC_AUDIO_H
#include <stdatomic.h>
#include <stdint.h>
#include <limits.h>

/* Worker owns the decoder and ALSA handle until the completion notification.
 * Positions are microseconds at the original sample rate. */
enum { ONLY_HEADER=2 };                  /* probe: inspect() gets what the head of the file says (its cover), stream -1 */
struct playback {
	char path[PATH_MAX];
	int notify, probe;
	int decoding, output_fd, output_rate, channels;
	int64_t frames;
	int64_t start,end;
	int reached_end;
	_Atomic int64_t position, duration;
	atomic_int stop, pending;
	const char *error;
	void (*inspect)(void *context, void *format, int stream);
	void *context;
	int (*output)(void *context, double *samples, int frames, int rate, int channels);
};
void *music_play(void *data);
#endif
