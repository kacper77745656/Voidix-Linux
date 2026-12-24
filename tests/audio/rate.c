/* Sound quality of the rate conversion between an app and vaudio (see rate.sh).
   rate play RATE FORMAT(16|32) PERIOD HZ DB SECONDS     a stereo tone through ALSA's default device
   rate check FILE HZ DB MAXLOSS MAXREST                 the 32-bit 48000 Hz mix holds the tone: at most MAXLOSS dB off its
                                                         level, and everything that is not the tone at most MAXREST dBFS
   rate silent FILE MAXREST                              nothing louder than MAXREST dBFS (a tone that has to be filtered out) */
#include <alsa/asoundlib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int play(char **v)
{
	unsigned rate = atoi(v[0]);
	int wide = atoi(v[1]) == 32;
	snd_pcm_uframes_t period = atoi(v[2]), buffer = period * 4;
	double hz = atof(v[3]), level = pow(10, atof(v[4]) / 20) * (wide ? 2147483647. : 32767.);
	long total = atof(v[5]) * rate;
	snd_pcm_t *pcm;
	snd_pcm_hw_params_t *hw;
	snd_pcm_hw_params_alloca(&hw);
	if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, 0) < 0 || snd_pcm_hw_params_any(pcm, hw) < 0 ||
	    snd_pcm_hw_params_set_access(pcm, hw, SND_PCM_ACCESS_RW_INTERLEAVED) < 0 ||
	    snd_pcm_hw_params_set_format(pcm, hw, wide ? SND_PCM_FORMAT_S32_LE : SND_PCM_FORMAT_S16_LE) < 0 ||
	    snd_pcm_hw_params_set_channels(pcm, hw, 2) < 0 || snd_pcm_hw_params_set_rate(pcm, hw, rate, 0) < 0 ||
	    snd_pcm_hw_params_set_period_size_near(pcm, hw, &period, NULL) < 0 ||
	    snd_pcm_hw_params_set_buffer_size_near(pcm, hw, &buffer) < 0 || snd_pcm_hw_params(pcm, hw) < 0) return 1;
	for (long i = 0; i < total;) {
		int32_t b32[2048];
		int16_t *b16 = (int16_t *)b32;
		int n = 0;
		for (; n < 1024 && i < total; n++, i++) {
			long x = lrint(level * sin(2 * M_PI * hz * i / rate));
			if (wide) b32[2 * n] = b32[2 * n + 1] = x;
			else b16[2 * n] = b16[2 * n + 1] = x;
		}
		for (int k = 0; k < n;) {
			snd_pcm_sframes_t r = snd_pcm_writei(pcm, (char *)b32 + k * (wide ? 8 : 4), n - k);
			if (r < 0 && snd_pcm_recover(pcm, r, 1) < 0) return 1;
			if (r > 0) k += r;
		}
	}
	snd_pcm_drain(pcm);
	return snd_pcm_close(pcm) < 0;
}

/* The tone's own part of n frames: a cos + b sin. */
static void fit(const int32_t (*x)[2], int n, double w, double *a, double *b)
{
	double cc = 0, ss = 0, cs = 0, xc = 0, xs = 0;
	for (int i = 0; i < n; i++) {
		double c = cos(w * i), q = sin(w * i), v = x[i][0] / 2147483648.;
		cc += c * c; ss += q * q; cs += c * q; xc += v * c; xs += v * q;
	}
	double d = cc * ss - cs * cs;
	*a = (xc * ss - xs * cs) / d;
	*b = (xs * cc - xc * cs) / d;
}

/* alsa-lib rounds the ratio to whole periods, so odd period sizes move the pitch a little: find the real frequency. */
static double settle(const int32_t (*x)[2], double w)
{
	for (int n = 1000; n <= 16000; n *= 2) {
		double a, b, c, d;
		fit(x, n, w, &a, &b);
		fit(x + n, n, w, &c, &d);
		w += remainder(atan2(-d, c) - atan2(-b, a) - w * n, 2 * M_PI) / n;
	}
	return w;
}

static double dbfs(double x) { return 20 * log10(x + 1e-12); }

int main(int argc, char **argv)
{
	if (argc == 8 && !strcmp(argv[1], "play")) return play(argv + 2);
	int tone = argc == 7;
	if (!tone && argc != 4) return 2;
	enum { SKIP = 9600, N = 36000 };                       /* leave out the start and look at 0.75 s */
	static int32_t raw[48000 * 10][2];
	FILE *f = fopen(argv[2], "rb");
	size_t got = f ? fread(raw, 8, 48000 * 10, f) : 0, s = 0;
	while (s < got && !raw[s][0]) s++;
	s += SKIP;
	if (s + N > got) { printf("too short (%zu frames)", got); return 1; }
	double asked = tone ? 2 * M_PI * atof(argv[3]) / 48000 : 0, w = asked, rest = 0, a = 0, b = 0;
	if (tone) {
		w = settle(raw + s, asked);
		fit(raw + s, N, w, &a, &b);
	}
	for (int i = 0; i < N; i++) {
		double e = raw[s + i][0] / 2147483648. - a * cos(w * i) - b * sin(w * i);
		rest += e * e;
		if (raw[s + i][0] != raw[s + i][1]) { printf("left and right differ"); return 1; }
	}
	rest = dbfs(sqrt(2 * rest / N));
	if (!tone) { printf("%.1f dBFS left", rest); return rest > atof(argv[3]); }
	double loss = dbfs(hypot(a, b)) - atof(argv[4]);
	double pitch = (w / asked - 1) * 100;
	printf("level %+.3f dB, rest %.1f dBFS, pitch %+.4f%%", loss, rest, pitch);
	return fabs(pitch) > .06 || fabs(loss) > atof(argv[5]) || rest > atof(argv[6]);
}
