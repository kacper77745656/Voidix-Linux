/* "key = value" files: one setting per line, repeatable keys, # comments.
 * Used for recipe info files and package metadata. Never executed. */
#include "vx.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

void kv_add(struct kvlist *l, const char *key, const char *val)
{
	if (l->n == l->cap) l->v = xrealloc(l->v, (l->cap = l->cap ? l->cap * 2 : 16) * sizeof *l->v);
	l->v[l->n].key = xstrdup(key);
	l->v[l->n].val = xstrdup(val);
	l->n++;
}

int kv_parse(struct kvlist *l, const char *text, const char *origin)
{
	char *copy = xstrdup(text), *next;
	int lineno = 0, ok = 0;
	for (char *line = copy; line; line = next) {
		next = strchr(line, '\n');
		if (next) *next++ = 0;
		lineno++;
		/* '#' always starts a comment; values never need one. */
		char *hash = strchr(line, '#');
		if (hash) *hash = 0;
		char *s = trim(line);
		if (!*s) continue;
		char *eq = strchr(s, '=');
		if (!eq) { warn("%s:%d: expected 'key = value'", origin, lineno); ok = -1; continue; }
		*eq = 0;
		char *k = trim(s), *v = trim(eq + 1);
		int good = *k != 0;
		for (char *c = k; *c; c++)
			if (!(isalnum((unsigned char)*c) || *c == '-' || *c == '_')) good = 0;
		if (!good) { warn("%s:%d: bad key '%s'", origin, lineno, k); ok = -1; continue; }
		kv_add(l, k, v);
	}
	free(copy);
	return ok;
}

const char *kv_get(const struct kvlist *l, const char *key)
{
	for (size_t i = 0; i < l->n; i++)
		if (!strcmp(l->v[i].key, key)) return l->v[i].val;
	return NULL;
}

/* All values of a repeatable key; values may also hold several
 * space-separated words ("needs = a b c"). */
void kv_all(const struct kvlist *l, const char *key, struct strlist *out)
{
	for (size_t i = 0; i < l->n; i++) {
		if (strcmp(l->v[i].key, key)) continue;
		char *copy = xstrdup(l->v[i].val), *save = NULL;
		for (char *w = strtok_r(copy, " \t", &save); w; w = strtok_r(NULL, " \t", &save))
			if (!sl_has(out, w)) sl_add(out, w);
		free(copy);
	}
}

char *kv_format(const struct kvlist *l)
{
	size_t len = 1;
	for (size_t i = 0; i < l->n; i++) len += strlen(l->v[i].key) + strlen(l->v[i].val) + 4;
	char *s = xmalloc(len), *p = s;
	for (size_t i = 0; i < l->n; i++) p += sprintf(p, "%s = %s\n", l->v[i].key, l->v[i].val);
	*p = 0;
	return s;
}

void kv_free(struct kvlist *l)
{
	for (size_t i = 0; i < l->n; i++) { free(l->v[i].key); free(l->v[i].val); }
	free(l->v);
	l->v = NULL; l->n = l->cap = 0;
}
