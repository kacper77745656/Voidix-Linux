/* A small JSON reader (RFC 8259 subset: no surrogate-pair escapes needed
   for LUKS2, but \uXXXX is decoded to UTF-8). See json.h. */
#include "json.h"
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
