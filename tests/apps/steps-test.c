/* The undo history (desktop/vapps/steps.c) against whole copies: random changes, steps back and forward. */
#include "steps.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX 40
static unsigned long seed = 1;
static unsigned rnd(unsigned n) { seed = seed * 6364136223846793005ul + 1442695040888963407ul; return (unsigned)(seed >> 33) % n; }

static struct step_doc copy(const struct step_doc *d)
{
	struct step_doc c = *d;
	for (int k = 0; k < STEP_PARTS; k++) {
		c.part[k].p = d->part[k].n ? malloc(d->part[k].n) : NULL;
		if (d->part[k].n) memcpy(c.part[k].p, d->part[k].p, d->part[k].n);
	}
	return c;
}
static int same(const struct step_doc *a, const struct step_doc *b)
{
	if (a->mark[0] != b->mark[0] || a->mark[1] != b->mark[1]) return 0;
	for (int k = 0; k < STEP_PARTS; k++)
		if (a->part[k].n != b->part[k].n || (a->part[k].n && memcmp(a->part[k].p, b->part[k].p, a->part[k].n))) return 0;
	return 1;
}
static void change(struct step_doc *d)                 /* some bytes of a part cut out, some put in */
{
	int k = (int)rnd(STEP_PARTS);
	size_t n = d->part[k].n, at = rnd((unsigned)n + 1), cut = rnd(8) ? rnd(9) : rnd((unsigned)n + 1), add = rnd(8) ? rnd(9) : rnd(3000);
	if (at + cut > n) cut = n - at;
	char *p = malloc(n - cut + add + 1);
	if (at) memcpy(p, d->part[k].p, at);
	for (size_t i = 0; i < add; i++) p[at + i] = (char)('a' + rnd(3));
	if (n - at - cut) memcpy(p + at + add, d->part[k].p + at + cut, n - at - cut);
	free(d->part[k].p);
	d->part[k].p = p;
	d->part[k].n = n - cut + add;
	d->mark[0] = rnd(1000); d->mark[1] = rnd(1000);
}

int main(void)
{
	long taken = 0;
	for (int round = 0; round < 300; round++) {
		struct steps back = { 0 }, on = { 0 };
		struct step_doc now = { 0 }, was[1200], will[1200];
		int nw = 0, nf = 0;
		for (int i = 0; i < 400; i++) {
			unsigned what = rnd(10);
			if (what < 6) {
				struct step_doc c = copy(&now);
				was[nw++] = copy(&now);
				if (steps_add(&back, &c, MAX, (size_t)-1)) return 1;
				steps_clear(&on);
				while (nf) step_doc_free(&will[--nf]);
				change(&now);
			} else {
				struct steps *from = what < 8 ? &back : &on, *to = what < 8 ? &on : &back;
				struct step_doc *a = what < 8 ? was : will, *b = what < 8 ? will : was, got, c;
				int *na = what < 8 ? &nw : &nf, *nb = what < 8 ? &nf : &nw;
				if (!from->n) continue;
				c = copy(&now);
				b[(*nb)++] = now;
				if (!steps_take(from, &got) || !*na || !same(&got, &a[*na - 1])) { printf("round %d step %d: not the same\n", round, i); return 1; }
				step_doc_free(&a[--*na]);
				if (steps_add(to, &c, MAX, (size_t)-1)) return 1;
				now = got;
				taken++;
			}
			if (back.n > MAX || on.n > MAX) { printf("too many steps\n"); return 1; }
		}
		steps_clear(&back); steps_clear(&on);
		step_doc_free(&now);
		while (nw) step_doc_free(&was[--nw]);
		while (nf) step_doc_free(&will[--nf]);
	}
	/* The memory: sixty small changes of a megabyte take little more than one copy; the newest stays however big it is. */
	struct steps h = { 0 };
	struct step_doc d = { 0 };
	d.part[0].n = 1 << 20;
	d.part[0].p = calloc(1, d.part[0].n);
	for (int i = 0; i < 60; i++) { struct step_doc c = copy(&d); steps_add(&h, &c, 60, (size_t)-1); d.part[0].p[i * 1000 + 7] = 'x'; }
	if (h.n != 60 || h.bytes > (1 << 20) + 60 * 400) { printf("%d steps take %zu bytes\n", h.n, h.bytes); return 1; }
	struct step_doc c = copy(&d);
	steps_add(&h, &c, 60, 1000);
	if (h.n != 1) { printf("%d steps stayed\n", h.n); return 1; }
	steps_clear(&h);
	step_doc_free(&d);
	printf("steps: ok (%ld steps back and forward)\n", taken);
	return 0;
}
