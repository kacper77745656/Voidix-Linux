/* A test app for vaudio: plays a constant level (or a sine) through ALSA's default device, so through the plug-in.
   usage: client [-r RATE] [-c CHANNELS] [-l LEVEL] [-t SECONDS] [-d DELAY_SECONDS] [-S] [-N] [-D]
     -l LEVEL  constant sample value (default 1000)    -S  start the stream but never write (must end in an xrun)
     -d DELAY  wait before opening                     -N  do not drain at the end (just close)
     -D        print the delay reported after the first write
   Exit code 0 = played as asked; prints "played N frames in X ms". */
#include <alsa/asoundlib.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static long long ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
	unsigned rate = 48000, ch = 2;
	int level = 1000, drain = 1, nowrite = 0, showdelay = 0;
	double secs = 1, delay = 0;
	int o;
	while ((o = getopt(argc, argv, "r:c:l:t:d:SND")) != -1) {
		switch (o) {
		case 'r': rate = (unsigned)atoi(optarg); break;
		case 'c': ch = (unsigned)atoi(optarg); break;
		case 'l': level = atoi(optarg); break;
		case 't': secs = atof(optarg); break;
		case 'd': delay = atof(optarg); break;
		case 'S': nowrite = 1; break;
		case 'N': drain = 0; break;
		case 'D': showdelay = 1; break;
		default: return 2;
		}
	}
	if (delay > 0) usleep((useconds_t)(delay * 1e6));
	snd_pcm_t *pcm;
	long long t0 = ms();
	int e = snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0);
	if (e < 0) { printf("open failed: %s\n", snd_strerror(e)); return 1; }
	if ((e = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, ch, rate, 1, 200000)) < 0) {
		printf("set_params failed: %s\n", snd_strerror(e));
		return 1;
	}
	long long total = (long long)(secs * rate), done = 0;
	enum { CHUNK = 480 };
	short buf[CHUNK * 8];
	for (unsigned i = 0; i < CHUNK * ch; i++) buf[i] = (short)level;
	if (nowrite) {
		if ((e = snd_pcm_prepare(pcm)) < 0 || (e = snd_pcm_start(pcm)) < 0) { printf("start failed: %s\n", snd_strerror(e)); return 1; }
		usleep(900000);
		snd_pcm_sframes_t n = snd_pcm_writei(pcm, buf, CHUNK);
		printf("write after starving: %s\n", n < 0 ? snd_strerror((int)n) : "ok (no xrun!)");
		return n == -EPIPE ? 0 : 1;
	}
	while (done < total) {
		snd_pcm_sframes_t want = total - done < CHUNK ? total - done : CHUNK;
		snd_pcm_sframes_t n = snd_pcm_writei(pcm, buf, (snd_pcm_uframes_t)want);
		if (n < 0) {
			n = snd_pcm_recover(pcm, (int)n, 1);
			if (n < 0) { printf("write failed: %s\n", snd_strerror((int)n)); return 1; }
			continue;
		}
		done += n;
		if (showdelay) {
			snd_pcm_sframes_t d = 0;
			snd_pcm_delay(pcm, &d);
			printf("delay after %lld frames: %ld\n", done, (long)d);
			showdelay = 0;
		}
	}
	if (drain) snd_pcm_drain(pcm);
	snd_pcm_close(pcm);
	printf("played %lld frames in %lld ms\n", done, ms() - t0);
	return 0;
}
