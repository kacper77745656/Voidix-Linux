/* The peak limiter: cc -O2 tests/audio/limit.c -lm -o LIMIT && ./LIMIT */
#include "../../core/vaudio/limit.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

enum { N = 96000 };
static double in[N][2], out[N][2];
static struct limit l;

static void run(void)
{
	limit_reset(&l, 2, 48000);
	memcpy(out, in, sizeof in);
	for (int at = 0, n; at < N; at += n) {                  /* blocks of any size give the same */
		n = 1 + rand() % 1500;
		if (n > N - at) n = N - at;
		limit_run(&l, out[at], n);
	}
}

int main(void)
{
	for (int i = 0; i < N; i++) for (int c = 0; c < 2; c++) in[i][c] = rand() / (RAND_MAX / 2.) - 1;
	in[5000][0] = 1; in[5001][1] = -1;
	run();
	assert(!memcmp(in, out + LIMIT_AHEAD, sizeof in - sizeof in[0] * LIMIT_AHEAD));   /* full scale is not touched */

	for (int i = 0; i < N; i++) for (int c = 0; c < 2; c++) in[i][c] = .9 * sin(i * .05);
	for (int i = 30000; i < 30300; i++) in[i][0] *= 1.6;    /* one loud moment, on one side */
	run();
	double worst = 0, jump = 0, last = 1;
	int back = 0;
	for (int i = 0; i + LIMIT_AHEAD < N; i++) {
		double *o = out[i + LIMIT_AHEAD];
		if (fabs(o[0]) > worst) worst = fabs(o[0]);
		if (fabs(in[i][1]) < .05) continue;
		double g = o[1] / in[i][1];
		assert(fabs(g - o[0] / in[i][0]) < 1e-12);           /* both sides move together: the image stays */
		if (fabs(g - last) > jump) jump = fabs(g - last);
		last = g;
		if (g != 1) back = i;
	}
	assert(worst <= 1 && worst > .99);
	assert(jump < .04);                                      /* a ramp, not a step */
	assert(back > 30300 && back < 80000);                    /* exactly 1 again */

	for (int i = 0; i < N; i++) for (int c = 0; c < 2; c++) in[i][c] = 3 * (rand() / (RAND_MAX / 2.) - 1);
	run();
	for (int i = 0; i < N; i++) assert(fabs(out[i][0]) <= 1 && fabs(out[i][1]) <= 1);
	puts("PASS: limiter leaves sound up to full scale alone, holds peaks below it and returns to exactly 1");
	return 0;
}
