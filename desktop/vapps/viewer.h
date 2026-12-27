#ifndef VAPPS_VIEWER_H
#define VAPPS_VIEWER_H

#include <stddef.h>

struct vk_canvas;
struct view_document {
	void *backend;
	double width, height;
	int pages;
};

extern const char viewer_name[], viewer_id[], viewer_empty[];
extern const int viewer_icon;                /* shown while no file is open */
/* room_w, room_h: the pixels there are for it (a big photo is read no bigger than it is shown). */
int view_open(struct view_document *doc, const char *file, double room_w, double room_h, char *error, size_t error_size);
int view_page(struct view_document *doc, int page);
/* The page on c, its top left corner at x, y (either can be outside), `scale` pixels for each of its own. */
void view_paint(struct view_document *doc, struct vk_canvas *c, int x, int y, double scale);
void view_close(struct view_document *doc);

#endif
