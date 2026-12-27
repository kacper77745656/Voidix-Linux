/* vzip: writes a .zip file in memory, the container of .docx and .xlsx (Office Open XML). Every entry is compressed with
 * deflate (our own, vkit/vk_z.c) when that makes it smaller, else stored. No folders, no zip64 (entries and the whole file stay below 4 GB).
 * Used by Writer's export to Word (wdocx.c) and the Spreadsheet's export to Excel. */
#ifndef VAPPS_VZIP_H
#define VAPPS_VZIP_H
#include <stddef.h>

struct vzip { unsigned char *buf; size_t len, cap; unsigned char *dir; size_t dlen, dcap; int n, failed; };

void vzip_init(struct vzip *z);
void vzip_add(struct vzip *z, const char *name, const void *data, size_t n);
/* Ends the file: returns the bytes (malloc'd, the caller frees them) and their number, or NULL if memory ran out. */
unsigned char *vzip_finish(struct vzip *z, size_t *n);

/* A growing text buffer for the XML parts. */
struct vbuf { char *p; size_t len, cap; int failed; };
void vbuf_put(struct vbuf *b, const char *s, size_t n);
void vbuf_puts(struct vbuf *b, const char *s);
void vbuf_printf(struct vbuf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void vbuf_esc(struct vbuf *b, const char *s);               /* our own files: backslash, tab and newline as \\ \t \n; NULL: nothing */
void vbuf_xml(struct vbuf *b, const char *s, size_t n);     /* text with & < > " escaped */

#endif
