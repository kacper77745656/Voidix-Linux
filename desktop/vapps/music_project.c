/* Songs made in V-Media, for V-Music. Such a file has the recordings, the clips and the notes in it, but no finished sound:
   it is mixed here while it plays, by the code that V-Media itself plays and exports with. */
#include "arrange.h"
#include "music_audio.h"
#include "music_project.h"
#include <errno.h>
#include <math.h>
#include "studio_patches.h"

struct listener {
	struct playback *p;
	int channels;
	Frame skip,left;         /* frames still to leave out, and to play */
};

static int heard(void *ctx,const unsigned char *buf,int n)
{
	struct listener *l=ctx;
	double samples[2048];
	if (l->p->stop) return 0;
	int skip=l->skip<n?l->skip:n;
	l->skip-=skip;
	buf+=skip*l->channels*4;
	n-=skip;
	if (n>l->left) n=l->left;
	for (int i=0;i<n*l->channels;i++) samples[i]=sample32(buf+4*i,32)/2147483648.;
	if (n && !l->p->output(l->p->context,samples,n,l->p->output_rate,l->channels)) return 0;
	l->left-=n;
	return l->left>0;
}

static void tell(struct playback *p,char event)
{
	if (p->notify<0) return;
	while (write(p->notify,&event,1)<0 && errno==EINTR) {}
}

static const char *mix(struct playback *p,const struct session *session,struct song *song)
{
	static int listed;                       /* (one song is mixed at a time) */
	if (!listed) { read_bank(getenv("HOME")); listed=1; }
	if (!resolve_patches(song)) return "This song needs sounds that are not installed. Open it in V-Media.";
	struct effects fx=effects_on(song->fx);
	int rate=song->format.rate,speed=fx.v[SPEED];
	Frame total=mixed_length(song->length,&fx,rate),from=llround(p->start*1e-6*rate);
	if (from>=total) return NULL;
	/* The echoes and rooms of the two seconds before are heard too, so those are mixed as well and left out. */
	Frame a=(Frame)((long double)from*speed/100)-2*(Frame)rate;
	if (a>song->length-1) a=song->length-1;
	if (a<0) a=0;
	struct listener l={p,song->format.channels,from-(a?duration(a,speed):0),total-from};
	Frame end=p->end>p->start?llround(p->end*1e-6*rate):total;
	int part=end<total;
	if (part) l.left=end-from;
	/* 32 bits, whatever the song exports as: nothing is rounded on the way to V-Music's own effects. */
	song->format.bits=32;
	song->format.stride=4*song->format.channels;
	struct cut whole={.length=song->length};
	struct arrangement arrangement={.session=session,.song=song,.a=a,.b=song->length};
	struct render r={.s=&song->format,.cut=&whole,.a=a,.b=song->length,.fx=fx,.input=arrange_double,.context=&arrangement,.floating=1};
	int ok=process_audio(&r,heard,&l);
	if (part && !l.left) p->reached_end=1;
	return ok || !l.left?NULL:"Cannot play this V-Media song.";
}

void *project_play(void *data)
{
	struct playback *p=data;
	struct session session;
	struct song song;
	p->error=NULL;
	if (p->probe==ONLY_HEADER) return NULL;          /* no cover in it */
	if (access(p->path,R_OK)) p->error="File unavailable. Check Downloads.";
	else if (!project_load(p->path,&session,&song)) p->error="Cannot read this V-Media song.";
	else {
		struct effects fx=effects_on(song.fx);
		p->output_rate=song.format.rate;
		p->channels=song.format.channels;
		p->duration=song.length?llround(mixed_length(song.length,&fx,song.format.rate)*1e6/song.format.rate):0;
		if (!song.length) p->error="This V-Media song is empty.";
		else if (!p->probe) { tell(p,'+'); p->error=mix(p,&session,&song); }
		release_sources(&session);
	}
	if (!p->output) tell(p,'!');
	return NULL;
}
