/* vbase: the Database's document (2026-11-24, maintainer: "lightweight versions of Microsoft's ... databases"; his choices:
 * tables with typed columns, forms, search / filter / sort with saved views; saved as our own .vxb, a table exported as .csv),
 * without any window.
 *
 * A database holds tables; a table has fields (columns) of a type and records (rows). Every value is kept as text in a
 * normal form: TEXT as typed, NUMBER as a plain number ("12.5"), DATE as YYYY-MM-DD (typed as 24/11/2026 or 2026-11-24, shown
 * the UK way), YES/NO as "1" or "0", CHOICE as one of the field's choices; "" is empty for every type. vb_check turns what was
 * typed into that form, or says what is wrong.
 *
 * A view is a saved way of looking at one table: a search (records with the text in any field), one condition on a field
 * (contains, is, more than, less than) and an order (a field, up or down). vb_query gives the records a view shows.
 */
#ifndef VAPPS_VBASE_H
#define VAPPS_VBASE_H
#include <stddef.h>

#define VB_MAX_TABLES 32
#define VB_MAX_FIELDS 32
#define VB_MAX_VIEWS 64
#define VB_MAX_RECORDS 200000
#define VB_NAME 64
#define VB_VALUE 1024

enum { VT_TEXT, VT_NUMBER, VT_DATE, VT_YESNO, VT_CHOICE, VT_COUNT };
extern const char *const vb_type_name[VT_COUNT];        /* "Text", "Number", "Date", "Yes/No", "Choice" */

struct vb_field {
	char name[VB_NAME];
	int type;
	char choices[512];           /* "Red,Green,Blue" (CHOICE only) */
	char desc[128];              /* Design view's Description (a note) */
	char defval[128];            /* Default Value: what a new record starts with (in normal form), "" none */
	int required;                /* Required: typing may not leave it empty */
};
struct vb_table {
	char name[VB_NAME];
	struct vb_field f[VB_MAX_FIELDS];
	int nf;
	char ***rec;                 /* rec[i][k]: record i's value of field k (malloc'd strings, never NULL) */
	int nrec, cap;
};

enum { VO_CONTAINS, VO_IS, VO_MORE, VO_LESS, VO_COUNT };
extern const char *const vb_op_name[VO_COUNT];          /* "contains", "is", "more than", "less than" */
struct vb_view {
	char name[VB_NAME];
	int table;
	char search[128];
	int ffield;                  /* the condition's field, -1 none */
	int fop;
	char fval[128];
	int sfield;                  /* the order's field, -1 as entered */
	int sdesc;
};

struct vbase {
	struct vb_table t[VB_MAX_TABLES];
	int nt;
	struct vb_view v[VB_MAX_VIEWS];
	int nv;
};

struct vbase *vb_new(void);                             /* one table, "Table 1", with a Text field "Name" */
void vb_free(struct vbase *b);

int vb_add_table(struct vbase *b, const char *name);    /* index, -1 if full */
void vb_del_table(struct vbase *b, int t);              /* (and its views) */
int vb_add_field(struct vb_table *t, const char *name, int type);   /* index, -1 if full */
void vb_del_field(struct vb_table *t, int k);
/* Change a field's type: values that do not fit the new type become empty. Returns how many were emptied. */
int vb_set_type(struct vb_table *t, int k, int type);
/* The table's fields become nf[0..n-1] (the Fields editor): orig[k] is the old field the new field k was, -1 for a new one.
   Values move with their fields and are converted to a new type (those that do not fit become empty). Returns how many
   values were emptied, -1 if out of memory (nothing changed then). */
int vb_reshape(struct vb_table *t, const struct vb_field *nf, const int *orig, int n);
int vb_add_record(struct vb_table *t);                  /* a new record (fields start with their default value); index or -1 */
void vb_del_record(struct vb_table *t, int i);
int vb_set(struct vb_table *t, int i, int k, const char *value);    /* a value already in normal form; 0 or -1 */

/* What was typed for a field, in normal form (into out); 0, or -1 with err saying what is wrong. */
int vb_check(const struct vb_field *f, const char *typed, char *out, size_t n, char *err, size_t el);
/* A value as shown: dates as 24/11/2026, yes/no as Yes / No. */
void vb_show(const struct vb_field *f, const char *value, char *out, size_t n);

/* The records the view shows, in its order: their indexes into *idx (malloc'd); returns the count, -1 if out of memory. */
int vb_query(const struct vbase *b, const struct vb_view *v, int **idx);

char *vb_save(const struct vbase *b, size_t *n);
int vb_load(struct vbase *b, const char *data, size_t n, char *err, size_t el);
char *vb_csv(const struct vbase *b, int t, size_t *n);  /* the table as CSV (RFC 4180), shown values, a heading row */

#endif
