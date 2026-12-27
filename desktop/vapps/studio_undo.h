/* V-Media's undo history. DOC is the song as it is now. The steps before and after it are kept in blocks of 1 KB, and
   neighbouring steps share the blocks that are the same: a step is one edit, a few blocks of the 107. (Until 2026-12-27 each of
   the 128 steps was a whole song, 14 MB in all, moved by one place with every edit once there were that many.) */
#include <stddef.h>
enum { STEPS_BACK=128, STEP_BLOCK=1024, STEP_BLOCKS=(sizeof(struct song)+STEP_BLOCK-1)/STEP_BLOCK };
struct step_block { int users; char b[STEP_BLOCK]; };
struct step {
	struct step_block *part[STEP_BLOCKS];
	uint64_t sources[(SOURCES+63)/64];           /* the recordings it needs, a bit for each */
	int tracks,rate,key[TRACKS];
};
static struct step undo_steps[STEPS_BACK+1];
static struct song open_song;
#define DOC open_song

static void step_leave(struct step_block **p)
{
	if (*p && !--(*p)->users) free(*p);
	*p=NULL;
}

static void step_drop(struct step *t)
{
	for (int k=0;k<STEP_BLOCKS;k++) step_leave(t->part+k);
}

static size_t step_size(int k)
{
	size_t from=(size_t)k*STEP_BLOCK;
	return sizeof(struct song)-from<STEP_BLOCK?sizeof(struct song)-from:STEP_BLOCK;
}

static void needs(const struct song *s,uint64_t *bits)
{
	for (int i=0;i<s->tracks;i++) {
		if (!s->sequence[i].instrument) bits[s->own[i]/64]|=1ull<<s->own[i]%64;
		for (int k=0;k<PADS;k++) {
			int id=s->sequence[i].pad_sound[k]-PADS-1;
			if (id>=0) bits[id/64]|=1ull<<id%64;
		}
	}
	for (int i=0;i<s->n;i++) if (!s->sequence[s->clips[i].track].instrument) bits[s->clips[i].source/64]|=1ull<<s->clips[i].source%64;
}

/* DOC becomes step i. What it has in common with that step as it was, or with the one before, is not kept again. */
static void step_keep(int i)
{
	struct step *t=undo_steps+i;
	for (int k=0;k<STEP_BLOCKS;k++) {
		const char *from=(const char *)&DOC+(size_t)k*STEP_BLOCK;
		size_t n=step_size(k);
		if (t->part[k] && !memcmp(t->part[k]->b,from,n)) continue;
		step_leave(t->part+k);
		struct step_block *b=i?undo_steps[i-1].part[k]:NULL;
		if (b && !memcmp(b->b,from,n)) b->users++;
		else {
			if (!(b=malloc(sizeof *b))) abort();
			b->users=1;
			memcpy(b->b,from,n);
		}
		t->part[k]=b;
	}
	t->tracks=DOC.tracks; t->rate=DOC.format.rate;
	memcpy(t->key,DOC.key,sizeof t->key);
	memset(t->sources,0,sizeof t->sources);
	needs(&DOC,t->sources);
}

static void step_fetch(int i)
{
	for (int k=0;k<STEP_BLOCKS;k++) memcpy((char *)&DOC+(size_t)k*STEP_BLOCK,undo_steps[i].part[k]->b,step_size(k));
}

/* n bytes at `at` of the song of step i. */
static void step_poke(int i,size_t at,const void *p,size_t n)
{
	for (size_t j=0;j<n;j++,at++) {
		struct step_block **b=&undo_steps[i].part[at/STEP_BLOCK];
		if ((*b)->users>1) {
			struct step_block *own=malloc(sizeof *own);
			if (!own) abort();
			*own=**b;
			own->users=1;
			step_leave(b);
			*b=own;
		}
		(*b)->b[at%STEP_BLOCK]=((const char *)p)[j];
	}
}

/* Undo of an edit brings the selection back that it was made with. */
static void step_select(int i,Frame a,Frame b)
{
	step_poke(i,offsetof(struct song,a),&a,sizeof a);
	step_poke(i,offsetof(struct song,b),&b,sizeof b);
}
