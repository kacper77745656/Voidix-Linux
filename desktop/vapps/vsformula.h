#ifndef VAPPS_VSFORMULA_H
#define VAPPS_VSFORMULA_H

#include "vsheet.h"

enum vs_category { VS_MATH, VS_STATS, VS_LOGIC, VS_TEXT, VS_LOOKUP, VS_DATE, VS_INFO, VS_FINANCE };

struct vs_function {
	const char *name, *arguments, *description;
	enum vs_category category;
};

const struct vs_function *vs_function_at(size_t index);
const struct vs_function *vs_function_find(const char *name);
const char *vs_category_name(enum vs_category category);

struct val { int t, isbool; double n; char s[256]; };
enum { VS_SCALAR, VS_CELL_REF, VS_RANGE_REF };
struct vs_arg { int ref; struct vs_range range; struct val value; };
struct vs_formula_env {
	void *context;
	void (*read)(void *, int row, int col, struct val *);
	int row, col;                      /* the cell containing the formula */
};

void vs_function_eval(const struct vs_function *fn, const struct vs_formula_env *env,
                      const struct vs_arg *args, int n, struct val *out);
int vs_function_xlfn(const struct vs_function *fn);
void vs_val_error(struct val *v, const char *error);
void vs_val_number(struct val *v, double number);
int vs_val_to_num(struct val *v, double *number);
void vs_val_to_text(const struct val *v, char *out, size_t capacity);

#endif
