/* A peak limiter that leaves sound alone until it would clip (shared by the rate converter and V-Music).

   Loud songs touch full scale. Converted to another rate, boosted by an equalizer or decoded from MP3 they pass it, and
   cutting those peaks off crackles. This looks LIMIT_AHEAD frames ahead (1.3 ms at 48000 Hz) and bends the level of all
   channels down before the peak and back afterwards. While nothing passes full scale, the output is the input, bit for
   bit, LIMIT_AHEAD frames later. */
#ifndef VAUDIO_LIMIT_H
#define VAUDIO_LIMIT_H
#include <math.h>
#include <string.h>

#define LIMIT_AHEAD    64
#define LIMIT_CHANNELS 8

struct limit {
	int channels, at;
	int since, steady;                   /* frames since a peak passed full scale; frames the level has been back at 1 */
	double release, level, sum;
	double need[LIMIT_AHEAD], past[LIMIT_AHEAD], delay[LIMIT_AHEAD][LIMIT_CHANNELS];
};

static void limit_reset(struct limit *l, int channels, double rate)
{
	memset(l, 0, sizeof *l);
	l->channels = channels;
	l->since = l->steady = LIMIT_AHEAD;
	l->release = 1 - exp(-1 / (rate * .05));
	l->level = 1;
	l->sum = LIMIT_AHEAD;
	for (int i = 0; i < LIMIT_AHEAD; i++) l->need[i] = l->past[i] = 1;
}

/* n interleaved frames in place; 1 is full scale. */
static void limit_run(struct limit *l, double *x, int n)
{
	for (int i = 0; i < n; i++, x += l->channels) {
		double peak = 0, low = 1;
		for (int c = 0; c < l->channels; c++) if (fabs(x[c]) > peak) peak = fabs(x[c]);
		double need = peak > 1 ? .999999 / peak : 1;
		if (need < 1) l->since = 0;
		else if (l->since <= LIMIT_AHEAD) l->since++;
		if (l->since <= LIMIT_AHEAD) {
			low = need;                                     /* the lowest from the frame that leaves now to the newest */
			for (int k = 0; k < LIMIT_AHEAD; k++) if (l->need[k] < low) low = l->need[k];
		}
		l->level = low < l->level ? low : l->level + (1 - l->level) * l->release;
		if (l->level > low) l->level = low;
		if (l->level > 1 - 1e-6) l->level = 1;
		l->sum += l->level - l->past[l->at];
		l->past[l->at] = l->level;
		l->need[l->at] = need;
		if (l->level < 1) l->steady = 0;
		else if (l->steady < LIMIT_AHEAD) l->steady++;
		if (l->steady == LIMIT_AHEAD) l->sum = LIMIT_AHEAD;     /* no rounding left over */
		double gain = l->sum / LIMIT_AHEAD;                     /* the average makes a ramp that has arrived when the peak does */
		for (int c = 0; c < l->channels; c++) {
			double out = l->delay[l->at][c] * gain;
			l->delay[l->at][c] = x[c];
			x[c] = out;
		}
		l->at = (l->at + 1) % LIMIT_AHEAD;
	}
}
#endif
