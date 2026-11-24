/* wdocx: Writer's export to Word (.docx). See wdocx.c. */
#ifndef VAPPS_WDOCX_H
#define VAPPS_WDOCX_H
#include "wdoc.h"

/* The document as a .docx file (malloc'd bytes, *n of them), or NULL if memory ran out. pal: Writer's colours (0x00RRGGBB);
   head_pt: the sizes of headings 1-3 in points. */
unsigned char *wd_docx(const struct wdoc *d, const uint32_t pal[WD_NCOLOURS], const int head_pt[3], size_t *n);

#endif
