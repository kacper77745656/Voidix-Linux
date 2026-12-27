/* Which channels saved networks were last heard on (chans.h). */
#include "chans.h"
#include <string.h>

static int add(uint32_t *f, int n, int max, uint32_t v)
{
	for (int i = 0; i < n; i++) if (f[i] == v) return n;
	if (n < max) f[n++] = v;
	return n;
}

void chans_learn(struct chans *c, const uint32_t *heard, int n)
{
	uint32_t f[CHANS_NET];
	int k = 0;
	for (int i = 0; i < n; i++) k = add(f, k, CHANS_NET, heard[i]);
	for (int i = 0; i < c->n; i++) k = add(f, k, CHANS_NET, c->f[i]);
	memcpy(c->f, f, k * sizeof f[0]);
	c->n = k;
}

int chans_quick(const struct chans *const *c, int n, uint32_t *out, int max)
{
	int k = 0;
	unsigned below = ~0u;
	for (;;) {
		const struct chans *b = NULL;   /* the most recently used of those not done yet */
		for (int i = 0; i < n; i++)
			if (c[i]->used && c[i]->used < below && (!b || c[i]->used > b->used)) b = c[i];
		if (!b) break;
		for (int i = 0; i < b->n; i++) k = add(out, k, max, b->f[i]);
		below = b->used;
	}
	for (int j = 0; j < n; j++)             /* heard, but never joined */
		if (!c[j]->used) for (int i = 0; i < c[j]->n; i++) k = add(out, k, max, c[j]->f[i]);
	return k;
}

int chans_good(const struct chans *c, uint32_t freq, int signal)
{
	if (signal < CHANS_STRONG) return 0;
	if (freq >= 4900) return 1;
	for (int i = 0; i < c->n; i++) if (c->f[i] >= 4900) return 0;
	return 1;
}
