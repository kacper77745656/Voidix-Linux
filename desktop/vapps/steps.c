/* steps: see steps.h. */
#include "steps.h"
#include "vk_grow.h"
#include <stdlib.h>
#include <string.h>

/* n bytes: `front` of them as in the next step's, then `p` (those between), then `back` as at the next step's end. */
struct step { struct { char *p; size_t n, front, back; } part[STEP_PARTS]; size_t mark[2]; };

static size_t kept(const struct step *s)
{
	size_t n = sizeof *s;
	for (int k = 0; k < STEP_PARTS; k++) n += s->part[k].n - s->part[k].front - s->part[k].back;
	return n;
}

static void drop(struct step *s) { for (int k = 0; k < STEP_PARTS; k++) free(s->part[k].p); }
void step_doc_free(struct step_doc *d) { for (int k = 0; k < STEP_PARTS; k++) { free(d->part[k].p); d->part[k].p = NULL; d->part[k].n = 0; } }

void steps_clear(struct steps *h)
{
	for (int i = 0; i < h->n; i++) drop(&h->s[i]);
	free(h->s);
	*h = (struct steps){ 0 };
}

static size_t same_front(const char *a, const char *b, size_t n)
{
	size_t i = 0;
	while (n - i >= 256 && !memcmp(a + i, b + i, 256)) i += 256;
	while (i < n && a[i] == b[i]) i++;
	return i;
}

static size_t same_back(const char *a, const char *b, size_t n)     /* a, b: the ends */
{
	size_t i = 0;
	while (n - i >= 256 && !memcmp(a - i - 256, b - i - 256, 256)) i += 256;
	while (i < n && a[-1 - (ptrdiff_t)i] == b[-1 - (ptrdiff_t)i]) i++;
	return i;
}

/* s, whole until now, keeps only what d (the step after it) does not have. */
static void shorten(struct step *s, const struct step_doc *d)
{
	for (int k = 0; k < STEP_PARTS; k++) {
		size_t n = s->part[k].n, m = d->part[k].n, all = n < m ? n : m;
		if (!all) continue;
		size_t front = same_front(s->part[k].p, d->part[k].p, all);
		size_t back = same_back(s->part[k].p + n, d->part[k].p + m, all - front), left = n - front - back;
		char *p = left ? malloc(left) : NULL;
		if (left && !p) continue;                       /* (stays whole) */
		if (left) memcpy(p, s->part[k].p + front, left);
		free(s->part[k].p);
		s->part[k].p = p;
		s->part[k].front = front;
		s->part[k].back = back;
	}
}

int steps_add(struct steps *h, struct step_doc *d, int max, size_t room)
{
	struct step *g = vk_grow(h->s, &h->cap, h->n + 1, sizeof *g);
	if (!g) { step_doc_free(d); return -1; }
	h->s = g;
	if (h->n) {
		struct step *last = &h->s[h->n - 1];
		h->bytes -= kept(last);
		shorten(last, d);
		h->bytes += kept(last);
	}
	struct step *s = &h->s[h->n++];
	*s = (struct step){ .mark = { d->mark[0], d->mark[1] } };
	for (int k = 0; k < STEP_PARTS; k++) { s->part[k].p = d->part[k].p; s->part[k].n = d->part[k].n; }
	h->bytes += kept(s);
	*d = (struct step_doc){ 0 };
	int old = 0;
	while (old < h->n - 1 && (h->n - old > max || h->bytes > room)) { h->bytes -= kept(&h->s[old]); drop(&h->s[old++]); }
	if (old) memmove(h->s, h->s + old, sizeof *h->s * (size_t)(h->n -= old));
	return 0;
}

int steps_take(struct steps *h, struct step_doc *d)
{
	if (!h->n) return 0;
	struct step *s = &h->s[h->n - 1], *next = s - 1;
	char *p[STEP_PARTS] = { NULL };
	if (h->n > 1) {                                         /* the one before it becomes whole */
		for (int k = 0; k < STEP_PARTS; k++) if (next->part[k].n && !(p[k] = malloc(next->part[k].n))) {
			while (k--) free(p[k]);
			return 0;
		}
		h->bytes -= kept(next);
		for (int k = 0; k < STEP_PARTS; k++) {
			size_t n = next->part[k].n, front = next->part[k].front, back = next->part[k].back;
			if (front) memcpy(p[k], s->part[k].p, front);
			if (n - front - back) memcpy(p[k] + front, next->part[k].p, n - front - back);
			if (back) memcpy(p[k] + n - back, s->part[k].p + s->part[k].n - back, back);
			free(next->part[k].p);
			next->part[k].p = p[k];
			next->part[k].front = next->part[k].back = 0;
		}
		h->bytes += kept(next);
	}
	h->bytes -= kept(s);
	*d = (struct step_doc){ .mark = { s->mark[0], s->mark[1] } };
	for (int k = 0; k < STEP_PARTS; k++) { d->part[k].p = s->part[k].p; d->part[k].n = s->part[k].n; }
	h->n--;
	return 1;
}
