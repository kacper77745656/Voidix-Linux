#ifndef VAPPS_VIEWER_H
#define VAPPS_VIEWER_H

#include <cairo.h>
#include <stddef.h>

struct view_document {
	void *backend;
	double width, height;
	int pages;
};

extern const char viewer_name[], viewer_id[], viewer_empty[];
extern const int viewer_icon;                /* shown while no file is open */
int view_open(struct view_document *doc, const char *file, char *error, size_t error_size);
int view_page(struct view_document *doc, int page);
void view_paint(const struct view_document *doc, cairo_t *cr, double scale);
void view_close(struct view_document *doc);

#endif
