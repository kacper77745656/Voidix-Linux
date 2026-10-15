/* A small JSON reader, enough for LUKS2 headers. */
#ifndef VOIDIX_JSON_H
#define VOIDIX_JSON_H
#include <stdint.h>
#include <stddef.h>

enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };

struct jnode {
	int type;
	char *key;              /* member name when inside an object */
	char *str;              /* J_STR value, J_NUM text */
	long long num;          /* J_NUM / J_BOOL value */
	struct jnode *child;    /* first element / member */
	struct jnode *next;     /* next sibling */
};

/* Parse text (NUL-terminated); NULL on error. Free with json_free. */
struct jnode *json_parse(const char *text);
void json_free(struct jnode *n);
struct jnode *json_get(const struct jnode *obj, const char *key);
/* Member as a string (NULL if missing or not a string). */
const char *json_str(const struct jnode *obj, const char *key);
/* Member as an integer: accepts numbers and decimal strings (LUKS2 stores
   64-bit values as strings). Returns -1 if missing or invalid. */
long long json_int(const struct jnode *obj, const char *key);

/* Base64 (standard alphabet). Returns decoded length or -1. */
long base64_decode(const char *in, uint8_t *out, size_t max);

#endif
