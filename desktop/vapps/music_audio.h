#ifndef MUSIC_AUDIO_H
#define MUSIC_AUDIO_H
#include <stdatomic.h>
#include <stdint.h>
#include <limits.h>

/* Worker owns the decoder and ALSA handle until the completion notification.
 * Positions are microseconds at the original sample rate. */
struct playback {
	char path[PATH_MAX];
	int notify, probe;
	int decoding, output_fd, output_rate, channels;
	int64_t frames;
	int64_t start;
	_Atomic int64_t position, duration;
	atomic_int stop, pending;
	const char *error;
};
void *music_play(void *data);
#endif
