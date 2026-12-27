/* steps: the undo history of a document (2026-12-26; Writer, Spreadsheet and Database).
 *
 * A step is the whole document as it was. Until now each was kept whole: a hundred steps of a long text took a hundred times
 * its memory. But two neighbours are the same except for what was changed, so only the newest step is kept whole, and each
 * older one only as what lies between the front and the back it shares with the step after it.
 *
 * A document is up to STEP_PARTS blocks of bytes, each compared by itself (Writer: the letters, their looks, the paragraphs).
 */
#ifndef VAPPS_STEPS_H
#define VAPPS_STEPS_H
#include <stddef.h>

#define STEP_PARTS 3

struct step_doc {
	struct { char *p; size_t n; } part[STEP_PARTS];     /* malloc'd, or NULL and 0 */
	size_t mark[2];                                     /* what else belongs to it (where the caret was) */
};
struct steps { struct step *s; int n, cap; size_t bytes; };     /* all zero: no steps yet */

/* The document as it was: the newest step now. Its memory belongs to the history afterwards. The oldest steps go when there are
   more than `max` or they take more than `room` bytes together (the newest always stays). 0, or -1: no memory, d was freed. */
int steps_add(struct steps *h, struct step_doc *d, int max, size_t room);
int steps_take(struct steps *h, struct step_doc *d);        /* the newest step, given back whole: 1; 0: none, or no memory */
void steps_clear(struct steps *h);
void step_doc_free(struct step_doc *d);

#endif
