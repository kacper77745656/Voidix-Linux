/* Letters on the GPU (milestone 8, step 4b). HarfBuzz places the letters and FreeType draws each glyph once (text.c); the
   glyph pictures (coverage values, one byte per pixel) are kept in one big picture on the GPU, the atlas, and a line of text
   is drawn as one small quad per letter that picks its glyph out of the atlas and colours it. Same letters, same places and
   same smooth edges as the CPU drawing had (text.c's text_draw); only the blending is done by the GPU.

   The atlas is filled glyph by glyph in rows ("shelves"). When it is full (or the table of glyphs is), it is emptied and
   filled again as letters are asked for. A line that was being worked out when that happened is worked out again, so
   its letters are never taken from the wrong place. */
#define _GNU_SOURCE
#include "gpu.h"
#include "gpu_text.h"
#include "../vkit/vk_grow.h"
#include <GLES2/gl2.h>
#include <stdlib.h>
#include <string.h>

/* (review 2026-12-06: was 2048 x 2048, 4 MB, and a table of 8192 entries of 40 bytes, 320 KB. vcomp draws only titles, the
   Alt+Tab list and the test box: 1024 x 1024 holds well over a thousand glyphs at scale 2, and when it is full it is only
   emptied and filled again.) */
#define ATLAS 1024                  /* the atlas is ATLAS x ATLAS pixels (1 MB) */
#define SLOTS 4096                  /* hash table size: emptied at 3/4 of it, 3072 glyphs (24 bytes each, 96 KB) */

struct aent { uint64_t key; uint16_t ax, ay, w, h; int16_t left, top; uint8_t used; };

struct gpu_atlas {
	unsigned tex;
	int cx, cy, rowh;               /* where the next glyph goes, and the height of the row being filled */
	int count;
	unsigned resets;                /* how many times it was emptied */
	struct aent tab[SLOTS];
};

int gpu_atlas_open(struct gpu *g)
{
	struct gpu_atlas *a = calloc(1, sizeof *a);
	if (!a) return -1;
	GLuint t = 0;
	glGenTextures(1, &t);
	glBindTexture(GL_TEXTURE_2D, t);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_ALPHA, ATLAS, ATLAS, 0, GL_ALPHA, GL_UNSIGNED_BYTE, NULL);
	if (glGetError()) { glDeleteTextures(1, &t); free(a); return -1; }
	a->tex = t;
	g->atlas = a;
	return 0;
}

void gpu_atlas_close(struct gpu *g)
{
	if (!g->atlas) return;
	GLuint t = g->atlas->tex;
	if (t) glDeleteTextures(1, &t);
	free(g->atlas);
	g->atlas = NULL;
}

static void atlas_reset(struct gpu_atlas *a)
{
	memset(a->tab, 0, sizeof a->tab);
	a->cx = a->cy = a->rowh = 0;
	a->count = 0;
	a->resets++;
}

static struct aent *find(struct gpu_atlas *a, uint64_t key)
{
	unsigned i = (unsigned)((key * 0x9e3779b97f4a7c15ull) >> 40) % SLOTS;
	for (;;) {
		if (!a->tab[i].used || a->tab[i].key == key) return &a->tab[i];
		i = (i + 1) % SLOTS;
	}
}

/* The atlas entry of a glyph; made (drawn by FreeType, put into the atlas) the first time. NULL if it cannot be. */
static struct aent *glyph_entry(struct gpu *g, struct text *t, int weight, int px, uint32_t id)
{
	struct gpu_atlas *a = g->atlas;
	uint64_t key = ((uint64_t)weight << 56) | ((uint64_t)(unsigned)px << 32) | id;
	struct aent *e = find(a, key);
	if (e->used) return e;
	int w, h, left, top;
	const uint8_t *cov = text_glyph_bitmap(t, weight, px, id, &w, &h, &left, &top);
	if (cov && (w > ATLAS - 2 || h > ATLAS - 2)) cov = NULL;
	if (a->count >= SLOTS * 3 / 4) { atlas_reset(a); e = find(a, key); }
	int ax = 0, ay = 0;
	if (cov) {
		if (a->cx + w + 1 > ATLAS) { a->cy += a->rowh + 1; a->cx = 0; a->rowh = 0; }
		if (a->cy + h + 1 > ATLAS) {                    /* full: start again */
			atlas_reset(a);
			e = find(a, key);
		}
		ax = a->cx; ay = a->cy;
		a->cx += w + 1;
		if (h > a->rowh) a->rowh = h;
		glBindTexture(GL_TEXTURE_2D, a->tex);
		glTexSubImage2D(GL_TEXTURE_2D, 0, ax, ay, w, h, GL_ALPHA, GL_UNSIGNED_BYTE, cov);
	}
	e->used = 1;
	e->key = key;
	e->ax = (uint16_t)ax; e->ay = (uint16_t)ay;
	e->w = (uint16_t)(cov ? w : 0); e->h = (uint16_t)(cov ? h : 0);
	e->left = (int16_t)(left < -32768 ? -32768 : left > 32767 ? 32767 : left);
	e->top = (int16_t)(top < -32768 ? -32768 : top > 32767 ? 32767 : top);
	a->count++;
	return e;
}

int gpu_text(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const char *utf8, uint32_t rgb, float alpha,
             struct rect clip, int maxw)
{
	/* Sized to the longest line drawn so far (before 2026-12-06: 55 KB for 513 glyphs; titles have far fewer): a letter
	   makes at most one glyph, and a cut line one more for its "…". */
	static struct text_pos *pos;
	static int pos_cap;
	int width = 0;
	if (!g->atlas || !t) return 0;
	size_t len = strlen(utf8);
	int room = len + 1 < TEXT_MAX_GLYPHS ? (int)len + 1 : TEXT_MAX_GLYPHS;
	struct text_pos *gp = vk_grow(pos, &pos_cap, room, sizeof *pos);
	if (!gp) return 0;
	pos = gp;
	unsigned n = text_layout(t, weight, px, 0, 0, utf8, maxw, pos, (unsigned)room, &width);
	gpu_text_pos(g, t, weight, px, x, baseline, pos, n, rgb, alpha, clip);
	return width;
}

void gpu_text_pos(struct gpu *g, struct text *t, int weight, int px, int x, int baseline, const struct text_pos *pos, unsigned n,
                  uint32_t rgb, float alpha, struct rect clip)
{
	static float *v;
	static int v_cap;
	if (!g->atlas || !t || !n) return;
	float *gv = vk_grow(v, &v_cap, (int)n * 6 * 4, sizeof *v);
	if (!gv) return;
	v = gv;
	unsigned nv = 0;
	const float inv = 1.0f / ATLAS;
	for (int pass = 0; pass < 2; pass++) {
		unsigned r0 = g->atlas->resets;
		nv = 0;
		for (unsigned i = 0; i < n; i++) {
			struct aent *e = glyph_entry(g, t, weight, px, pos[i].id);
			if (!e || !e->w) continue;
			float x0 = (float)(x + pos[i].x + e->left), y0 = (float)(baseline + pos[i].y - e->top);
			float x1 = x0 + e->w, y1 = y0 + e->h;
			float u0 = e->ax * inv, v0 = e->ay * inv, u1 = (e->ax + e->w) * inv, v1 = (e->ay + e->h) * inv;
			const float q[24] = { x0, y0, u0, v0,   x1, y0, u1, v0,   x0, y1, u0, v1,
			                      x1, y0, u1, v0,   x1, y1, u1, v1,   x0, y1, u0, v1 };
			memcpy(v + (size_t)nv * 4, q, sizeof q);
			nv += 6;
		}
		if (g->atlas->resets == r0) break;              /* the atlas was emptied meanwhile: do the line again */
	}
	if (!nv) return;
	const struct gprog *p = &g->p_text;
	gpu_use(g, p);
	glUniform4f(p->color, ((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f, alpha);
	glUniform4f(p->clip, (float)clip.x, (float)clip.y, (float)clip.w, (float)clip.h);
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, g->atlas->tex);
	glUniform1i(p->tex, 0);
	glEnableVertexAttribArray(0);
	glEnableVertexAttribArray(1);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 16, v);
	glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 16, v + 2);
	glDrawArrays(GL_TRIANGLES, 0, (GLsizei)nv);
}
