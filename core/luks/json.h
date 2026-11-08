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

/* Building and changing a tree (used to rewrite the LUKS2 metadata).
   json_print makes compact JSON text (malloc'd, NULL on error). json_clone
   copies a whole node (without its siblings). json_new_str makes a string
   node. json_set_str sets/creates a string member of an object. json_put adds
   (or replaces) a member of an object, taking over the node. json_take removes
   a member and returns it (NULL if missing). Arrays of strings: json_arr_add,
   json_arr_del. */
char *json_print(const struct jnode *n);
struct jnode *json_clone(const struct jnode *n);
struct jnode *json_new_str(const char *s);
int json_set_str(struct jnode *obj, const char *key, const char *val);
int json_put(struct jnode *obj, const char *key, struct jnode *val);
struct jnode *json_take(struct jnode *obj, const char *key);
int json_arr_add(struct jnode *arr, const char *s);
void json_arr_del(struct jnode *arr, const char *s);

/* Base64 (standard alphabet). Returns decoded length or -1. */
long base64_decode(const char *in, uint8_t *out, size_t max);
/* Encode (standard alphabet, padded) into a malloc'd string. */
char *base64_encode(const uint8_t *in, size_t n);

#endif
