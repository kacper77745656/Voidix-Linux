/* one side of the comparison: built with the old and with the new term.c (SIDE = o or n) */
#ifdef GUARD
#include <stddef.h>
void *g_malloc(size_t), *g_calloc(size_t,size_t); void g_free(void *);
#include <stdlib.h>
#define malloc g_malloc
#define calloc g_calloc
#define free g_free
#endif
#include "term.c"
#define J2(a,b) a##b
#define J(a,b) J2(a,b)
#define F(x) J(SIDE,x)
void *F(_new)(int c,int r,int sb) { struct term *t=(malloc)(sizeof *t); return term_init(t,c,r,sb)?NULL:t; }
void F(_free)(void *p) { term_free(p); (free)(p); }
void F(_write)(void *p,const char *b,size_t n) { term_write(p,b,n); }
int F(_size)(void *p,int c,int r) { return term_resize(p,c,r); }
void F(_view)(void *p,int n) { term_scroll_view(p,n); }
void F(_clean)(void *p) { struct term *t=p; memset(t->dirty,0,t->rows); }
/* all that can be seen of it, as bytes */
size_t F(_dump)(void *p,unsigned char *o)
{
	struct term *t=p; unsigned char *s=o; int v[]={t->cols,t->rows,t->using_alt,t->x,t->y,t->wrapnext,t->top,t->bot,t->origin,t->autowrap,t->insert,t->cursor_visible,t->app_cursor,t->app_keypad,t->bracketed_paste,t->g[0],t->g[1],t->gl,(int)t->last_ch,t->sb_count,t->view,t->state,(int)t->uneed,(int)t->replylen,(int)t->pen.fg,(int)t->pen.bg,t->pen.attr};
	memcpy(o,v,sizeof v); o+=sizeof v; memcpy(o,t->reply,t->replylen); o+=t->replylen; memcpy(o,t->dirty,t->rows); o+=t->rows; memcpy(o,t->tabs,t->cols); o+=t->cols;
	for (int y=0;y<t->rows;y++) { const struct cell *c=term_row(t,y); for (int x=0;x<t->cols;x++) { uint32_t w[4]={c[x].ch,c[x].fg,c[x].bg,c[x].attr}; memcpy(o,w,16); o+=16; } }
	return o-s;
}
void F(_replied)(void *p) { ((struct term *)p)->replylen=0; }
