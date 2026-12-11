/* Renders through the same backend and Cairo surface type as the native window. */
#include "viewer.h"
#include <cairo-pdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fixture(const char *path)
{
	cairo_surface_t *s = cairo_pdf_surface_create(path, 120, 80);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 1, 0, 0);
	cairo_rectangle(cr, 5, 5, 15, 15);
	cairo_fill(cr);
	cairo_show_page(cr);
	cairo_pdf_surface_set_size(s, 60, 100);
	cairo_set_source_rgb(cr, 0, 0, 1);
	cairo_rectangle(cr, 5, 5, 15, 15);
	cairo_fill(cr);
	cairo_show_page(cr);
	cairo_destroy(cr);
	cairo_surface_finish(s);
	int rc = cairo_surface_status(s) != CAIRO_STATUS_SUCCESS;
	cairo_surface_destroy(s);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "--fixture")) return fixture(argv[2]);
	if (argc < 3 || argc > 4) return 2;
	struct view_document doc = { 0 };
	char error[240] = "";
	if (view_open(&doc, argv[1], error, sizeof error)) {
		fprintf(stderr, "%s\n", error);
		view_close(&doc);
		return 1;
	}
	if (argc == 4 && view_page(&doc, atoi(argv[3]))) { view_close(&doc); return 2; }
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, (int)doc.width, (int)doc.height);
	cairo_t *cr = cairo_create(s);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_paint(cr);
	view_paint(&doc, cr, 1);
	cairo_destroy(cr);
	int rc = cairo_surface_write_to_png(s, argv[2]) != CAIRO_STATUS_SUCCESS;
	cairo_surface_destroy(s);
	view_close(&doc);
	return rc;
}
