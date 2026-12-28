/* JSON for Workshop: what Claude Code and our MCP helper write, one value per line, read into a tree; and text built up in a
 * buffer. The reader is Mistral's (~/browser/src/json/reader.c, RFC 8259, fuzzed there) with a tree in place of its events.
 */
#ifndef WORKSHOP_JSON_H
#define WORKSHOP_JSON_H
#include <stddef.h>

enum { WJ_NULL, WJ_TRUE, WJ_FALSE, WJ_NUMBER, WJ_STRING, WJ_ARRAY, WJ_OBJECT };
struct wj {
	int type;
	const char *key;               /* in an object; "" else */
	const char *str;               /* a string's text or a number's spelling, "" else; never NULL. A character 0 in it is U+FFFD */
	struct wj *child, *next;       /* the first thing in it; the next one beside it */
};
/* NULL: not JSON (or no memory, or deeper than 64). Bytes that are not UTF-8 are read as U+FFFD. wj_free takes the root (or NULL). */
struct wj *wj_parse(const char *text, size_t n);
void wj_free(struct wj *root);
/* These take NULL for "not there" and pass it on, so they can be put inside each other. */
const struct wj *wj_get(const struct wj *o, const char *key);
const char *wj_str(const struct wj *o, const char *key);              /* a member's text or number; "" if it has none */
double wj_num(const struct wj *o, const char *key, double other);     /* other: not there or not a number */
int wj_is(const struct wj *o, const char *key, const char *str);      /* is that member this text? */
int wj_true(const struct wj *o, const char *key);
int wj_count(const struct wj *a);

/* A text that grows. p always ends with 0 (or is NULL while empty). bad: memory ran out, and it is not to be used. */
struct wbuf { char *p; size_t n, cap; int bad; };
void wb_add(struct wbuf *b, const char *s, size_t n);
void wb_free(struct wbuf *b);
void wb_cut(struct wbuf *b, size_t n);                                /* takes n bytes away at the start */
/* %s text, %q text as a JSON string with its quotes, %d int, %l long long, %j a struct wj as JSON (NULL: null), %% */
void wb_f(struct wbuf *b, const char *fmt, ...);
#endif
