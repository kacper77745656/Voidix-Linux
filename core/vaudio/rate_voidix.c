/* The sample-rate converter (libasound_module_rate_voidix.so, loaded by alsa-lib in the app; asound.conf names it).

   vaudio runs at 48000 Hz. Most music is 44100 Hz, so "plug" converts it in the app. alsa-lib's own converter draws
   straight lines between samples and keeps 16 bits: on a 10 kHz tone the false tones were only 20 dB below the
   music, 15 kHz lost 3.4 dB, and sound above the new range folded back into it (measured 2026-12-24).

   This one is a windowed-sinc filter (Kaiser window, about 120 dB) held as a table of phases. It is flat to 20 kHz, or
   to nine tenths of the range at lower rates, and closed at half the lower rate. Samples go in and out as 32 bits.

   alsa-lib always converts whole periods, so the exact ratio is that of the two period sizes: every period starts at
   phase 0 again and nothing drifts. Up to MAX_PHASES steps the table holds every phase needed; odd period sizes
   interpolate between its rows. The filter delays the sound by half its length (2 ms at 44100 Hz).

   The curve between two loud samples can pass full scale (by up to 1.3 dB in the songs measured), so the result goes
   through the limiter in limit.h instead of being cut off. */
#include "limit.h"
#include <alsa/asoundlib.h>
#include <alsa/pcm_rate.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PHASES 1024
#define MAX_TAPS   2048
#define BETA       12.26                 /* Kaiser window for 120 dB */

typedef float vec __attribute__((vector_size(16), aligned(4), may_alias));
typedef float wide __attribute__((vector_size(32), aligned(4), may_alias));

struct rate {
	unsigned channels, in, out;          /* the period ratio, reduced */
	unsigned phases, taps;               /* taps is a multiple of 8 */
	int between;                         /* the table does not hold every phase */
	float *table;                        /* phases + 1 rows of taps */
	float *line;                         /* per channel: taps - 1 old samples, then one period */
	size_t stride;
	double *mix;                         /* one converted period, interleaved, 1 = full scale */
	unsigned room;                       /* its frames */
	double rate;                         /* of the output */
	int limited;                         /* few enough channels for the limiter */
	struct limit limit;
};

static double bessel(double x)
{
	double sum = 1, term = 1;
	for (int k = 1; k < 200 && term > sum * 1e-17; k++) {
		term *= x / (2 * k) * (x / (2 * k));
		sum += term;
	}
	return sum;
}

static void rate_free(void *obj)
{
	struct rate *r = obj;
	free(r->table);
	free(r->line);
	free(r->mix);
	memset(r, 0, sizeof *r);
}

static void rate_close(void *obj)
{
	rate_free(obj);
	free(obj);
}

static int rate_init(void *obj, snd_pcm_rate_info_t *info)
{
	struct rate *r = obj;
	rate_free(r);
	unsigned a = info->in.period_size, b = info->out.period_size;
	if (!a || !b || !info->in.rate || !info->out.rate || !info->channels) return -EINVAL;
	while (b) { unsigned t = a % b; a = b; b = t; }
	r->in = info->in.period_size / a;
	r->out = info->out.period_size / a;
	r->channels = info->channels;
	r->between = r->out > MAX_PHASES;
	r->phases = r->between ? MAX_PHASES : r->out;

	double stop = (info->in.rate < info->out.rate ? info->in.rate : info->out.rate) / 2.;
	double pass = stop * .907 < 20000 ? stop * .907 : 20000;
	double taps = (120 - 8) / (2.285 * 2 * M_PI * (stop - pass) / info->in.rate);
	r->taps = taps > MAX_TAPS ? MAX_TAPS : ((unsigned)taps + 8) & ~7u;
	double cutoff = (pass + stop) / info->in.rate;          /* 1 = half the input rate */

	r->stride = r->taps - 1 + info->in.period_size;
	r->table = malloc(sizeof(float) * r->taps * (r->phases + 1));
	r->line = calloc(r->stride * r->channels, sizeof(float));
	r->room = info->out.period_size;
	r->mix = malloc(sizeof(double) * r->room * r->channels);
	r->limited = r->channels <= LIMIT_CHANNELS;
	r->rate = info->out.rate;
	if (r->limited) limit_reset(&r->limit, r->channels, r->rate);
	double *row = malloc(sizeof(double) * r->taps);
	if (!r->table || !r->line || !r->mix || !row) { free(row); rate_free(r); return -ENOMEM; }
	double half = r->taps / 2., top = bessel(BETA);
	for (unsigned p = 0; p <= r->phases; p++) {
		double sum = 0;
		for (unsigned k = 0; k < r->taps; k++) {
			double x = k - (half - 1) - (double)p / r->phases, w = 1 - x * x / (half * half);
			row[k] = (fabs(x) < 1e-9 ? cutoff : sin(M_PI * cutoff * x) / (M_PI * x)) * (w > 0 ? bessel(BETA * sqrt(w)) / top : 0);
			sum += row[k];
		}
		for (unsigned k = 0; k < r->taps; k++) r->table[(size_t)p * r->taps + k] = (float)(row[k] / sum);
	}
	free(row);
	return 0;
}

static void rate_reset(void *obj)
{
	struct rate *r = obj;
	if (r->line) memset(r->line, 0, sizeof(float) * r->stride * r->channels);
	if (r->limited) limit_reset(&r->limit, r->channels, r->rate);
}

/* The filter h over one channel (y NULL), or over two that go through together. */
static inline void filter(const float *h, const float *x, const float *y, unsigned taps, float *out)
{
#ifdef __AVX__
	if (y) {
		wide a = { 0 }, b = { 0 };
		for (unsigned k = 0; k < taps; k += 8) {
			wide w = *(const wide *)(h + k);
			a += w * *(const wide *)(x + k);
			b += w * *(const wide *)(y + k);
		}
		out[0] = a[0] + a[4] + (a[1] + a[5]) + (a[2] + a[6]) + (a[3] + a[7]);
		out[1] = b[0] + b[4] + (b[1] + b[5]) + (b[2] + b[6]) + (b[3] + b[7]);
		return;
	}
#endif
	for (int c = 0; c < (y ? 2 : 1); c++) {
		vec a = { 0 }, b = { 0 };
		for (unsigned k = 0; k < taps; k += 8) {
			a += *(const vec *)(h + k) * *(const vec *)(x + k);
			b += *(const vec *)(h + k + 4) * *(const vec *)(x + k + 4);
		}
		a += b;
		out[c] = a[0] + a[1] + a[2] + a[3];
		x = y;
	}
}

static int32_t whole(double v)
{
	v *= 2147483648.;
	return v >= INT32_MAX ? INT32_MAX : v <= INT32_MIN ? INT32_MIN : (int32_t)lrint(v);
}

static void rate_convert(void *obj, const snd_pcm_channel_area_t *dst_areas, snd_pcm_uframes_t dst_offset, unsigned dst_frames,
			 const snd_pcm_channel_area_t *src_areas, snd_pcm_uframes_t src_offset, unsigned src_frames)
{
	struct rate *r = obj;
	unsigned old = r->taps - 1;
	if (src_frames > r->stride - old || dst_frames > r->room) return;       /* never more than the periods given to rate_init */
	for (unsigned c = 0; c < r->channels; c++) {
		float *line = r->line + c * r->stride;
		const snd_pcm_channel_area_t *s = src_areas + c;
		const char *in = (const char *)s->addr + (s->first + s->step * src_offset) / 8;
		for (unsigned i = 0; i < src_frames; i++) line[old + i] = (float)*(const int32_t *)(in + (size_t)i * (s->step / 8));
	}
	for (unsigned c = 0; c < r->channels; c += 2) {                 /* two channels go through together */
		float *line = r->line + c * r->stride;
		int pair = c + 1 < r->channels;
		unsigned at = 0, phase = 0;                             /* position in the input: at + phase / r->out */
		for (unsigned i = 0; i < dst_frames; i++) {
			const float *x = line + (at < src_frames ? at : src_frames - 1), *y = pair ? x + r->stride : NULL;
			float v[2];
			if (!r->between) filter(r->table + (size_t)phase * r->taps, x, y, r->taps, v);
			else {
				double p = (double)phase * r->phases / r->out;
				unsigned q = (unsigned)p;
				const float *h = r->table + (size_t)q * r->taps;
				float hi[2];
				filter(h, x, y, r->taps, v);
				filter(h + r->taps, x, y, r->taps, hi);
				for (int k = 0; k <= pair; k++) v[k] += (hi[k] - v[k]) * (float)(p - q);
			}
			for (int k = 0; k <= pair; k++) r->mix[(size_t)i * r->channels + c + k] = v[k] * (1 / 2147483648.);
			phase += r->in;
			at += phase / r->out;
			phase %= r->out;
		}
	}
	for (unsigned c = 0; c < r->channels; c++) memmove(r->line + c * r->stride, r->line + c * r->stride + src_frames, sizeof(float) * old);
	if (r->limited) limit_run(&r->limit, r->mix, dst_frames);
	for (unsigned c = 0; c < r->channels; c++) {
		const snd_pcm_channel_area_t *d = dst_areas + c;
		char *out = (char *)d->addr + (d->first + d->step * dst_offset) / 8;
		for (unsigned i = 0; i < dst_frames; i++) *(int32_t *)(out + (size_t)i * (d->step / 8)) = whole(r->mix[(size_t)i * r->channels + c]);
	}
}

static snd_pcm_uframes_t scale(snd_pcm_uframes_t n, unsigned mul, unsigned div)
{
	return div ? (snd_pcm_uframes_t)(((unsigned long long)n * mul + div / 2) / div) : 0;
}

static snd_pcm_uframes_t input_frames(void *obj, snd_pcm_uframes_t n)
{
	struct rate *r = obj;
	return scale(n, r->in, r->out);
}

static snd_pcm_uframes_t output_frames(void *obj, snd_pcm_uframes_t n)
{
	struct rate *r = obj;
	return scale(n, r->out, r->in);
}

static int supported_rates(void *obj, unsigned *min, unsigned *max)
{
	(void)obj;
	*min = 4000;
	*max = 768000;
	return 0;
}

static int supported_formats(void *obj, uint64_t *in, uint64_t *out, unsigned *flags)
{
	(void)obj;
	*in = *out = 1ULL << SND_PCM_FORMAT_S32;
	*flags = 0;
	return 0;
}

static void dump(void *obj, snd_output_t *out)
{
	struct rate *r = obj;
	snd_output_printf(out, "Converter: Voidix windowed sinc (%u taps, ratio %u:%u)\n", r->taps, r->in, r->out);
}

int SND_PCM_RATE_PLUGIN_ENTRY(voidix)(unsigned version, void **objp, snd_pcm_rate_ops_t *ops);
int SND_PCM_RATE_PLUGIN_ENTRY(voidix)(unsigned version, void **objp, snd_pcm_rate_ops_t *ops)
{
	if (version < 0x010003) return -EINVAL;                /* older callers cannot be told that samples are 32 bits */
	struct rate *r = calloc(1, sizeof *r);
	if (!r) return -ENOMEM;
	*objp = r;
	*ops = (snd_pcm_rate_ops_t){
		.close = rate_close, .init = rate_init, .free = rate_free, .reset = rate_reset, .convert = rate_convert,
		.input_frames = input_frames, .output_frames = output_frames, .version = SND_PCM_RATE_PLUGIN_VERSION,
		.get_supported_rates = supported_rates, .dump = dump, .get_supported_formats = supported_formats,
	};
	return 0;
}
