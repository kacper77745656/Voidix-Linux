/* A test app for vaudio's recording: reads the default ALSA device (the Voidix plug-in) and writes what it gets to a file.
   usage: rec [-t SECONDS] [-o FILE] [-n NAP_MS_BEFORE_READING] [-P]
     -t SECONDS  how long to record (default 1)      -o FILE  write the raw 16-bit stereo 48000 frames here
     -n MS       sleep this long after the stream has started, before the first read (the ring overflows: expect an overrun)
     -P          after a read error, try snd_pcm_prepare once more and say what it returned
   Output (one line each): "open failed: ERRNO-NAME TEXT", "recorded N frames", "read failed: ERRNO-NAME TEXT",
   "overrun seen: recovered", "prepare after the error: ERRNO-NAME". Exit code 0 = recorded as asked, 3 = open failed,
   4 = read failed. */
#include <alsa/asoundlib.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static const char *ename(int e)
{
	switch (e < 0 ? -e : e) {
	case EACCES: return "EACCES";
	case ENODEV: return "ENODEV";
	case EPIPE: return "EPIPE";
	case EBUSY: return "EBUSY";
	case EIO: return "EIO";
	default: return "OTHER";
	}
}

int main(int argc, char **argv)
{
	double secs = 1;
	const char *out = NULL;
	int nap = 0, again = 0, o;
	while ((o = getopt(argc, argv, "t:o:n:P")) != -1) {
		switch (o) {
		case 't': secs = atof(optarg); break;
		case 'o': out = optarg; break;
		case 'n': nap = atoi(optarg); break;
		case 'P': again = 1; break;
		default: return 2;
		}
	}
	snd_pcm_t *pcm;
	int e = snd_pcm_open(&pcm, "default", SND_PCM_STREAM_CAPTURE, 0);
	if (e < 0) { printf("open failed: %s %s\n", ename(e), snd_strerror(e)); return 3; }
	if ((e = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, 48000, 1, 200000)) < 0) {
		printf("set_params failed: %s %s\n", ename(e), snd_strerror(e));
		return 3;
	}
	FILE *f = out ? fopen(out, "wb") : NULL;
	if ((e = snd_pcm_prepare(pcm)) < 0 || (e = snd_pcm_start(pcm)) < 0) { printf("start failed: %s %s\n", ename(e), snd_strerror(e)); return 3; }
	if (nap > 0) usleep((useconds_t)nap * 1000);
	long long total = (long long)(secs * 48000), done = 0;
	short buf[480 * 2];
	int overrun = 0;
	while (done < total) {
		snd_pcm_sframes_t n = snd_pcm_readi(pcm, buf, 480);
		if (n == -EPIPE && nap > 0 && !overrun) {                         /* the overrun the test asked for: recover and go on */
			overrun = 1;
			if ((e = snd_pcm_prepare(pcm)) < 0 || (e = snd_pcm_start(pcm)) < 0) { printf("recover failed: %s %s\n", ename(e), snd_strerror(e)); return 4; }
			printf("overrun seen: recovered\n");
			nap = 0;
			continue;
		}
		if (n < 0) {
			printf("read failed: %s %s\n", ename((int)n), snd_strerror((int)n));
			if (again) {
				int p = snd_pcm_prepare(pcm);
				printf("prepare after the error: %s\n", p < 0 ? ename(p) : "ok");
			}
			if (f) fclose(f);
			return 4;
		}
		if (f) fwrite(buf, 4, (size_t)n, f);
		done += n;
	}
	if (f) fclose(f);
	snd_pcm_close(pcm);
	printf("recorded %lld frames\n", done);
	return 0;
}
