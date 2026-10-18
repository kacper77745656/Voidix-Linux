/* Text for the shell: the compositor's own text code (vcomp/text.c: HarfBuzz shapes, FreeType draws, only our Inter files),
   drawn into a picture with transparency. See vk.h. */
#include "vk.h"
#include "text.h"
#include <stdlib.h>

struct vk_font { struct text *t; };

struct vk_font *vk_font_open(const char *dir)
{
	struct vk_font *f = malloc(sizeof *f);
	if (!f) return NULL;
	f->t = text_open(dir);
	if (!f->t) { free(f); return NULL; }
	return f;
}

void vk_font_close(struct vk_font *f)
{
	if (!f) return;
	text_close(f->t);
	free(f);
}

int vk_text_width(struct vk_font *f, int weight, int px, const char *utf8)
{
	return text_width(f->t, weight == VK_SEMIBOLD ? TEXT_SEMIBOLD : TEXT_REGULAR, px, utf8);
}

int vk_text(struct vk_canvas *c, struct vk_font *f, int weight, int px, int x, int top, int box_h, const char *utf8,
            uint32_t col, int maxw)
{
	int wt = weight == VK_SEMIBOLD ? TEXT_SEMIBOLD : TEXT_REGULAR;
	int base = top + text_baseline(f->t, wt, px, box_h);
	struct rect clip = { 0, 0, c->w, c->h };
	return text_draw_argb(f->t, c->pix, c->w, c->h, wt, px, x, base, utf8, col, clip, maxw);
}
