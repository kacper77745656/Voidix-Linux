#define _GNU_SOURCE
#include "viewer.h"
#include "vk.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char viewer_name[] = "PDF Viewer", viewer_id[] = "pdf";
const char viewer_empty[] = "Drop a PDF here from Files.";
const int viewer_icon = VK_ICON_TEXT;

typedef struct _PopplerDocument PopplerDocument;
typedef struct _PopplerPage PopplerPage;
typedef struct _GError GError;

/* The GLib API is stable. Load it only when opening a document so an empty window needs no PDF engine. */
static struct {
	void *lib;
	PopplerDocument *(*open_fd)(int, const char *, GError **);
	int (*count)(PopplerDocument *);
	PopplerPage *(*page)(PopplerDocument *, int);
	void (*size)(PopplerPage *, double *, double *);
	void (*render)(PopplerPage *, cairo_t *);
	void (*unref)(void *);
	PopplerDocument *doc;
	PopplerPage *current;
} pdf;

static int load(void)
{
	pdf.lib = dlopen("libpoppler-glib.so.8", RTLD_NOW | RTLD_LOCAL);
	if (!pdf.lib) return -1;
	pdf.open_fd = dlsym(pdf.lib, "poppler_document_new_from_fd");
	pdf.count = dlsym(pdf.lib, "poppler_document_get_n_pages");
	pdf.page = dlsym(pdf.lib, "poppler_document_get_page");
	pdf.size = dlsym(pdf.lib, "poppler_page_get_size");
	pdf.render = dlsym(pdf.lib, "poppler_page_render");
	pdf.unref = dlsym(pdf.lib, "g_object_unref");
	return pdf.open_fd && pdf.count && pdf.page && pdf.size && pdf.render && pdf.unref ? 0 : -1;
}

int view_open(struct view_document *doc, const char *file, char *error, size_t cap)
{
	if (load()) {
		snprintf(error, cap, "The PDF rendering library is unavailable.");
		return -1;
	}
	int fd = open(file, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	struct stat st;
	if (fd < 0) {
		snprintf(error, cap, "Cannot open the PDF: %s.", strerror(errno));
		return -1;
	}
	if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
		close(fd);
		snprintf(error, cap, "Choose a regular PDF file.");
		return -1;
	}
	pdf.doc = pdf.open_fd(fd, NULL, NULL);    /* Poppler owns fd even when opening fails */
	if (!pdf.doc || (doc->pages = pdf.count(pdf.doc)) < 1 || view_page(doc, 0)) {
		snprintf(error, cap, "Could not open this PDF. It may be damaged or require a password.");
		doc->pages = 0;
		return -1;
	}
	doc->backend = pdf.doc;
	return 0;
}

int view_page(struct view_document *doc, int page)
{
	PopplerPage *p = pdf.page(pdf.doc, page);
	if (!p) return -1;
	double w, h;
	pdf.size(p, &w, &h);
	if (!isfinite(w) || !isfinite(h) || w < 1 || h < 1 || w > 1e6 || h > 1e6) {
		pdf.unref(p);
		return -1;
	}
	if (pdf.current) pdf.unref(pdf.current);
	pdf.current = p;
	doc->width = w;
	doc->height = h;
	return 0;
}

void view_paint(const struct view_document *doc, cairo_t *cr, double scale)
{
	cairo_scale(cr, scale, scale);
	cairo_rectangle(cr, 0, 0, doc->width, doc->height);
	cairo_set_source_rgb(cr, 1, 1, 1);
	cairo_fill(cr);
	pdf.render(pdf.current, cr);
}

void view_close(struct view_document *doc)
{
	if (pdf.current) pdf.unref(pdf.current);
	if (pdf.doc) pdf.unref(pdf.doc);
	if (pdf.lib) dlclose(pdf.lib);
	memset(&pdf, 0, sizeof pdf);
	*doc = (struct view_document){ 0 };
}
