/* wdoc: the document of the word processor Writer (milestone 9b), without any window. The text, the look of every letter
 * (bold, italic, underline, size, colour), the look of every paragraph (alignment, line spacing, list, heading), editing,
 * undo, and the two file formats: .vxd (Writer's own, with binary data for embedded pictures) and .txt.
 *
 * The text is one UTF-8 buffer in which every paragraph ends with a newline, the last one too, so there is always at least
 * one paragraph and the buffer never ends without a newline. A position (offset) is a byte offset and is always the start of
 * a character; the furthest a caret can go is len - 1 (before the last newline). Every byte has a style (all the bytes of
 * a character have the same one); the style of a newline is the look of the paragraph mark, which is what an empty paragraph
 * is measured with.
 *
 * Everything that comes in (typed, pasted, from a file) is cleaned: bytes that are not valid UTF-8 become U+FFFD, control
 * characters other than tab and newline are dropped, carriage returns and the unicode line / paragraph separators become
 * newlines. A .vxd file is read strictly: anything it does not understand is refused with a message, nothing is half-loaded.
 */
#ifndef VAPPS_WDOC_H
#define VAPPS_WDOC_H
#include <stddef.h>
#include <stdint.h>
#include "steps.h"

#define WD_MAX_TEXT (16u << 20)          /* bytes of text */
#define WD_MAX_PARAS 100000
#define WD_UNDO_MAX 100
#define WD_UNDO_BYTES (48u << 20)        /* memory the undo steps may take together */
#define WD_NCOLOURS 8
#define WD_DEF_SIZE 12
#define WD_MIN_SIZE 6
#define WD_MAX_SIZE 96

enum { WD_BOLD = 1, WD_ITALIC = 2, WD_UNDER = 4 };
struct wd_style { uint8_t flags, size, col, image; };            /* size in points, col: index of the colour (0 is the normal text colour) */

enum { WA_LEFT, WA_CENTER, WA_RIGHT, WA_JUSTIFY };
enum { WL_NONE, WL_BULLET, WL_NUMBER };
#define WD_DEF_SPACING 115                                /* percent: 100, 115, 150 or 200 */
struct wd_para { int start; uint8_t align, spacing, list, head; uint8_t cols, cell, page, reserved; };   /* head: 0 normal, 1..3 headings */

/* Each table cell is an editable paragraph. Complete rows are contiguous.
 * An inline U+FFFC carries a 1-based image index. The undo steps share the
 * immutable encoded bytes, and saves include only referenced images. */
#define WD_IMAGES 64
#define WD_MAX_PICTURES 4096    /* including repeated placements */
#define WD_MEDIA_MAX (24u << 20)
#define WD_OBJECT "\xef\xbf\xbc"
struct wd_image { unsigned char *data; size_t len; int width, height; };
struct wdoc {
	char *buf;
	struct wd_style *sty;
	size_t len, cap;
	struct wd_para *para;
	int npara, cap_para;
	unsigned version;                /* goes up with every change */
	int modified;
	struct steps undo, redo;
	int undo_key;
	struct wd_image images[WD_IMAGES];
	size_t media_bytes;
};

struct wdoc *wd_new(void);
int wd_table(struct wdoc *d, size_t pos, int rows, int cols);
void wd_image_size(const struct wd_image *im, int available, int *w, int *h);
int wd_picture(struct wdoc *d, size_t pos, const void *bytes, size_t len, int width, int height);
int wd_break(struct wdoc *d, size_t pos);
void wd_free(struct wdoc *d);
extern const struct wd_style WD_DEFAULT_STYLE;

/* ---- looking ---- */
int wd_u8len(const unsigned char *s, size_t n);                 /* length of the valid UTF-8 character at s, 0 if invalid */
uint32_t wd_cp(const struct wdoc *d, size_t pos);               /* the character at pos */
int wd_para_of(const struct wdoc *d, size_t pos);               /* the paragraph that has pos in it (pos at a newline: that paragraph) */
size_t wd_para_end(const struct wdoc *d, int p);                /* where paragraph p's newline is */
size_t wd_prev(const struct wdoc *d, size_t pos);
size_t wd_next(const struct wdoc *d, size_t pos);               /* never beyond len - 1 */
size_t wd_word_prev(const struct wdoc *d, size_t pos);
size_t wd_word_next(const struct wdoc *d, size_t pos);          /* the start of the next word (like Ctrl+Right) */
void wd_word_at(const struct wdoc *d, size_t pos, size_t *from, size_t *to);   /* the word (or the spaces, or the sign) at pos */
struct wd_style wd_style_at(const struct wdoc *d, size_t pos);  /* what a letter typed at pos looks like */
char *wd_text(const struct wdoc *d, size_t from, size_t to, size_t *n);   /* a copy (malloc'd, NUL at the end) */
size_t wd_words(const struct wdoc *d, size_t from, size_t to);   /* words in [from, to), one paragraph or several whole ones */
int wd_has_format(const struct wdoc *d);                        /* anything that a .txt file cannot keep */
/* Literal UTF-8 search. Backward searches start strictly before start. SIZE_MAX means no match. */
size_t wd_find(const struct wdoc *d, const char *text, size_t start, int match_case, int backward);
/* Replace a matching selection or all non-overlapping matches. The replacement takes the first
   matched character's style. Returns the count, or -1 without changing the document on failure. */
int wd_replace(struct wdoc *d, const char *find, const char *replace, int match_case, int all,
               size_t *caret, size_t *anchor);

/* ---- changing ---- */
/* Put text in at pos. `sty`: one style for all of it, or (per_byte) one for each byte of `text`. Returns how many bytes went
   in (after cleaning) or -1 if the document would get too big. */
int wd_insert(struct wdoc *d, size_t pos, const char *text, size_t n, const struct wd_style *sty, int per_byte);
/* Take [from, to) out (the last newline stays). Returns how many bytes went. */
size_t wd_delete(struct wdoc *d, size_t from, size_t to);
enum { WD_FLAG_ON, WD_FLAG_OFF, WD_SIZE, WD_COLOUR };
void wd_apply(struct wdoc *d, size_t from, size_t to, int what, int val);
enum { WP_ALIGN, WP_SPACING, WP_LIST, WP_HEAD };
/* The paragraphs that [from, to] touches (a selection that ends at the start of a paragraph does not touch it). */
void wd_para_range(const struct wdoc *d, size_t from, size_t to, int *p0, int *p1);
void wd_para_set(struct wdoc *d, int p0, int p1, int what, int val);

/* ---- undo: call wd_checkpoint before each change. `key` is non-zero for typing, so a run of typing is one step. ---- */
void wd_checkpoint(struct wdoc *d, size_t caret, size_t anchor, int key);
void wd_undo_break(struct wdoc *d);
int wd_undo(struct wdoc *d, size_t *caret, size_t *anchor);     /* *caret, *anchor: where they are now; set to where they were */
int wd_redo(struct wdoc *d, size_t *caret, size_t *anchor);

/* ---- files ---- */
enum { WF_TXT, WF_VXD };
/* Replace the document with the file's content. On failure the document is untouched and `err` says what is wrong. */
int wd_load(struct wdoc *d, const char *data, size_t n, int kind, char *err, size_t errlen);
char *wd_save(const struct wdoc *d, int kind, size_t *n);       /* malloc'd; NULL if out of memory */

#endif
