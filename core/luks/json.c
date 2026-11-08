/* A small JSON reader (RFC 8259 subset: no surrogate-pair escapes needed
   for LUKS2, but \uXXXX is decoded to UTF-8). See json.h. */
#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct parser { const char *p; int depth; };

static void ws(struct parser *s)
{
	while (*s->p == ' ' || *s->p == '\t' || *s->p == '\n' || *s->p == '\r') s->p++;
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static char *parse_string(struct parser *s)
{
	if (*s->p != '"') return NULL;
	const char *start = ++s->p;
	size_t cap = 16, n = 0;
	(void)start;
	char *out = malloc(cap);
	if (!out) return NULL;
	for (;;) {
		char c = *s->p++;
		if (n + 5 > cap) {
			cap *= 2;
			char *t = realloc(out, cap);
			if (!t) { free(out); return NULL; }
			out = t;
		}
		if (c == '"') break;
		if ((unsigned char)c < 0x20) { free(out); return NULL; }
		if (c != '\\') { out[n++] = c; continue; }
		c = *s->p++;
		switch (c) {
		case '"': case '\\': case '/': out[n++] = c; break;
		case 'b': out[n++] = '\b'; break;
		case 'f': out[n++] = '\f'; break;
		case 'n': out[n++] = '\n'; break;
		case 'r': out[n++] = '\r'; break;
		case 't': out[n++] = '\t'; break;
		case 'u': {
			unsigned u = 0;
			for (int i = 0; i < 4; i++) {
				int h = hexval(*s->p++);
				if (h < 0) { free(out); return NULL; }
				u = u * 16 + h;
			}
			if (u < 0x80) out[n++] = u;
			else if (u < 0x800) { out[n++] = 0xc0 | (u >> 6); out[n++] = 0x80 | (u & 63); }
			else { out[n++] = 0xe0 | (u >> 12); out[n++] = 0x80 | ((u >> 6) & 63); out[n++] = 0x80 | (u & 63); }
			break;
		}
		default: free(out); return NULL;
		}
	}
	out[n] = 0;
	return out;
}

static struct jnode *parse_value(struct parser *s);

static struct jnode *parse_container(struct parser *s, int obj)
{
	struct jnode *n = calloc(1, sizeof *n), **tail;
	if (!n) return NULL;
	n->type = obj ? J_OBJ : J_ARR;
	tail = &n->child;
	s->p++;
	ws(s);
	if (*s->p == (obj ? '}' : ']')) { s->p++; return n; }
	for (;;) {
		char *key = NULL;
		ws(s);
		if (obj) {
			key = parse_string(s);
			if (!key) goto fail;
			ws(s);
			if (*s->p++ != ':') { free(key); goto fail; }
		}
		struct jnode *v = parse_value(s);
		if (!v) { free(key); goto fail; }
		v->key = key;
		*tail = v;
		tail = &v->next;
		ws(s);
		if (*s->p == ',') { s->p++; continue; }
		if (*s->p == (obj ? '}' : ']')) { s->p++; return n; }
		goto fail;
	}
fail:
	json_free(n);
	return NULL;
}

static struct jnode *parse_value(struct parser *s)
{
	if (++s->depth > 32) return NULL;
	ws(s);
	struct jnode *n = NULL;
	char c = *s->p;
	if (c == '{' || c == '[') n = parse_container(s, c == '{');
	else if (c == '"') {
		char *str = parse_string(s);
		if (str && (n = calloc(1, sizeof *n))) { n->type = J_STR; n->str = str; }
		else free(str);
	} else if (c == '-' || (c >= '0' && c <= '9')) {
		const char *start = s->p;
		if (*s->p == '-') s->p++;
		while ((*s->p >= '0' && *s->p <= '9') || *s->p == '.' || *s->p == 'e' || *s->p == 'E' ||
		       *s->p == '+' || *s->p == '-') s->p++;
		if ((n = calloc(1, sizeof *n))) {
			n->type = J_NUM;
			n->str = strndup(start, s->p - start);
			n->num = strtoll(start, NULL, 10);
		}
	} else if (!strncmp(s->p, "true", 4) || !strncmp(s->p, "false", 5) || !strncmp(s->p, "null", 4)) {
		if ((n = calloc(1, sizeof *n))) {
			n->type = c == 'n' ? J_NULL : J_BOOL;
			n->num = c == 't';
			s->p += c == 'f' ? 5 : 4;
		}
	}
	s->depth--;
	return n;
}

struct jnode *json_parse(const char *text)
{
	struct parser s = { text, 0 };
	struct jnode *n = parse_value(&s);
	if (!n) return NULL;
	ws(&s);
	if (*s.p) { json_free(n); return NULL; }
	return n;
}

void json_free(struct jnode *n)
{
	while (n) {
		struct jnode *next = n->next;
		json_free(n->child);
		free(n->key);
		free(n->str);
		free(n);
		n = next;
	}
}

struct jnode *json_get(const struct jnode *obj, const char *key)
{
	if (!obj || obj->type != J_OBJ) return NULL;
	for (struct jnode *c = obj->child; c; c = c->next)
		if (c->key && !strcmp(c->key, key)) return c;
	return NULL;
}

const char *json_str(const struct jnode *obj, const char *key)
{
	struct jnode *n = json_get(obj, key);
	return n && n->type == J_STR ? n->str : NULL;
}

long long json_int(const struct jnode *obj, const char *key)
{
	struct jnode *n = json_get(obj, key);
	if (!n) return -1;
	if (n->type == J_NUM) return n->num;
	if (n->type != J_STR || !n->str[0]) return -1;
	long long v = 0;
	for (const char *p = n->str; *p; p++) {
		if (*p < '0' || *p > '9' || v > (1LL << 58)) return -1;
		v = v * 10 + (*p - '0');
	}
	return v;
}

long base64_decode(const char *in, uint8_t *out, size_t max)
{
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	unsigned acc = 0;
	int bits = 0;
	size_t n = 0;
	for (; *in && *in != '='; in++) {
		const char *p = strchr(tbl, *in);
		if (!p || !*in) return -1;
		acc = (acc << 6) | (unsigned)(p - tbl);
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			if (n >= max) return -1;
			out[n++] = (acc >> bits) & 0xff;
		}
	}
	return (long)n;
}

char *base64_encode(const uint8_t *in, size_t n)
{
	static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char *out = malloc((n + 2) / 3 * 4 + 1), *o = out;
	if (!out) return NULL;
	for (size_t i = 0; i < n; i += 3) {
		unsigned v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
		*o++ = tbl[v >> 18];
		*o++ = tbl[(v >> 12) & 63];
		*o++ = i + 1 < n ? tbl[(v >> 6) & 63] : '=';
		*o++ = i + 2 < n ? tbl[v & 63] : '=';
	}
	*o = 0;
	return out;
}

/* ---- writing ------------------------------------------------------------ */

struct sb { char *p; size_t n, cap; int bad; };

static void sb_add(struct sb *b, const char *s, size_t n)
{
	if (b->bad) return;
	if (b->n + n + 1 > b->cap) {
		size_t c = b->cap ? b->cap : 256;
		while (c < b->n + n + 1) c *= 2;
		char *t = realloc(b->p, c);
		if (!t) { b->bad = 1; return; }
		b->p = t;
		b->cap = c;
	}
	memcpy(b->p + b->n, s, n);
	b->n += n;
	b->p[b->n] = 0;
}

static void sb_str(struct sb *b, const char *s)
{
	sb_add(b, "\"", 1);
	for (; *s; s++) {
		unsigned char c = *s;
		char t[8];
		if (c == '"' || c == '\\') { t[0] = '\\'; t[1] = c; sb_add(b, t, 2); }
		else if (c == '\n') sb_add(b, "\\n", 2);
		else if (c == '\r') sb_add(b, "\\r", 2);
		else if (c == '\t') sb_add(b, "\\t", 2);
		else if (c < 0x20) { int k = snprintf(t, sizeof t, "\\u%04x", c); sb_add(b, t, k); }
		else sb_add(b, (const char *)&c, 1);
	}
	sb_add(b, "\"", 1);
}

static void sb_node(struct sb *b, const struct jnode *n)
{
	switch (n->type) {
	case J_NULL: sb_add(b, "null", 4); break;
	case J_BOOL: if (n->num) sb_add(b, "true", 4); else sb_add(b, "false", 5); break;
	case J_NUM: {
		char t[32];
		if (n->str && n->str[0]) sb_add(b, n->str, strlen(n->str));
		else { int k = snprintf(t, sizeof t, "%lld", n->num); sb_add(b, t, k); }
		break;
	}
	case J_STR: sb_str(b, n->str ? n->str : ""); break;
	case J_ARR:
		sb_add(b, "[", 1);
		for (const struct jnode *c = n->child; c; c = c->next) {
			sb_node(b, c);
			if (c->next) sb_add(b, ",", 1);
		}
		sb_add(b, "]", 1);
		break;
	case J_OBJ:
		sb_add(b, "{", 1);
		for (const struct jnode *c = n->child; c; c = c->next) {
			sb_str(b, c->key ? c->key : "");
			sb_add(b, ":", 1);
			sb_node(b, c);
			if (c->next) sb_add(b, ",", 1);
		}
		sb_add(b, "}", 1);
		break;
	}
}

char *json_print(const struct jnode *n)
{
	struct sb b = { 0 };
	sb_add(&b, "", 0);
	if (n) sb_node(&b, n);
	if (b.bad) { free(b.p); return NULL; }
	return b.p;
}

struct jnode *json_clone(const struct jnode *n)
{
	if (!n) return NULL;
	struct jnode *c = calloc(1, sizeof *c), **tail;
	if (!c) return NULL;
	c->type = n->type;
	c->num = n->num;
	if (n->key && !(c->key = strdup(n->key))) goto fail;
	if (n->str && !(c->str = strdup(n->str))) goto fail;
	tail = &c->child;
	for (const struct jnode *k = n->child; k; k = k->next) {
		struct jnode *kc = json_clone(k);
		if (!kc) goto fail;
		*tail = kc;
		tail = &kc->next;
	}
	return c;
fail:
	json_free(c);
	return NULL;
}

struct jnode *json_new_str(const char *s)
{
	struct jnode *n = calloc(1, sizeof *n);
	if (!n) return NULL;
	n->type = J_STR;
	if (!(n->str = strdup(s))) { free(n); return NULL; }
	return n;
}

struct jnode *json_take(struct jnode *obj, const char *key)
{
	if (!obj || obj->type != J_OBJ) return NULL;
	for (struct jnode **p = &obj->child; *p; p = &(*p)->next) {
		if ((*p)->key && !strcmp((*p)->key, key)) {
			struct jnode *n = *p;
			*p = n->next;
			n->next = NULL;
			return n;
		}
	}
	return NULL;
}

int json_put(struct jnode *obj, const char *key, struct jnode *val)
{
	if (!obj || obj->type != J_OBJ || !val) { json_free(val); return -1; }
	free(val->key);
	if (!(val->key = strdup(key))) { json_free(val); return -1; }
	json_free(json_take(obj, key));
	struct jnode **p = &obj->child;
	while (*p) p = &(*p)->next;
	val->next = NULL;
	*p = val;
	return 0;
}

int json_set_str(struct jnode *obj, const char *key, const char *val)
{
	struct jnode *n = json_new_str(val);
	return n ? json_put(obj, key, n) : -1;
}

int json_arr_add(struct jnode *arr, const char *s)
{
	if (!arr || arr->type != J_ARR) return -1;
	for (struct jnode *c = arr->child; c; c = c->next)
		if (c->type == J_STR && !strcmp(c->str, s)) return 0;
	struct jnode *n = json_new_str(s), **p = &arr->child;
	if (!n) return -1;
	while (*p) p = &(*p)->next;
	*p = n;
	return 0;
}

void json_arr_del(struct jnode *arr, const char *s)
{
	if (!arr || arr->type != J_ARR) return;
	for (struct jnode **p = &arr->child; *p;) {
		if ((*p)->type == J_STR && !strcmp((*p)->str, s)) {
			struct jnode *n = *p;
			*p = n->next;
			n->next = NULL;
			json_free(n);
		} else p = &(*p)->next;
	}
}
