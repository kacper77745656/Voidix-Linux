/* Albums of one's own: songs in an order of their own, and each of them may sound different there (speed, pitch, room and
 * equalizer). Nothing of it goes into the audio files. While such a song plays, its sound takes the place of the player's:
 * the panels show and change it, and the player's own comes back with the next song.
 * They have a file of their own beside the library, whose format older versions of V-Music would refuse with them. */
struct sound { int on,speed,pitch,tape,quality,formants; struct controls fx; };      /* fx without volume and normalize */
static struct sound usual,*own_sound;           /* the player's sound, kept while a song uses its own (NULL: none does) */
static int albums_changed,albums_shut;          /* not saved yet; the file could not be read and is left alone */
static struct sound copied;                     /* by Copy sound */
static int has_copy;
static const char albums_head[]="V-Music albums 1\n";

static struct track *track_of(int album,int song)
{
	if (album<0) return NULL;
	struct album *a=albums+album;
	for (int i=0;i<a->count;i++) if (a->tracks[i].song==song) return a->tracks+i;
	return NULL;
}

static struct track *album_add(int album,int song)
{
	struct album *a=albums+album;
	struct track *t=track_of(album,song);
	if (t) return t;
	if (a->count==a->room) {
		int room=a->room?2*a->room:16;
		struct track *more=realloc(a->tracks,room*sizeof *more);
		if (!more) return NULL;
		a->tracks=more; a->room=room;
	}
	a->tracks[a->count]=(struct track){song,NULL};
	albums_changed=1;
	return a->tracks+a->count++;
}

/* ---- what is heard ---- */

static struct sound sound_now(void)
{
	struct sound s={1,speed,pitch,tape,quality,formants,knobs};
	s.fx.volume=s.fx.normalize=0;
	return s;
}

static void use_sound(const struct sound *s)
{
	int even=knobs.normalize;
	speed=s->speed; pitch=s->pitch; tape=s->tape; quality=s->quality; formants=s->formants;
	knobs=s->fx;
	knobs.normalize=even;
	change_volume();
}

/* The sound for the song that is chosen now. */
static void choose_sound(void)
{
	struct track *t=track_of(current_own,current);
	struct sound *next=t && t->sound && t->sound->on?t->sound:NULL,now=sound_now();
	if (!next && !own_sound) return;
	if (!own_sound) usual=now;
	own_sound=next;
	if (!next) next=&usual;
	if (memcmp(&now,next,sizeof now)) use_sound(next);
}

/* The same when it can have changed in the middle of the song. */
static void sound_switched(void)
{
	struct sound was=sound_now();
	choose_sound();
	if (playing && (was.speed!=speed || was.pitch!=pitch || was.tape!=tape || was.quality!=quality || was.formants!=formants))
		transport(now_item(),position,1);
}

/* What the panels changed goes to the song that has a sound of its own. */
static void keep_sound(void)
{
	if (!own_sound) return;
	struct sound s=sound_now();
	if (!memcmp(&s,own_sound,sizeof s)) return;
	*own_sound=s;
	albums_changed=1;
}

/* Gives a song of an album a sound (NULL: the player's again). album_done comes after it. */
static void set_sound(struct track *t,const struct sound *s)
{
	if (s) {
		if (!t->sound && !(t->sound=malloc(sizeof *s))) { say("Not enough memory."); return; }
		*t->sound=*s;
		t->sound->on=1;
	} else {
		free(t->sound);
		t->sound=NULL;
	}
	albums_changed=1;
}

static int adjusted(const struct controls *c)
{
	int n=0;
	for (int i=0;i<3;i++) n+=c->tone[i]!=0;
	for (int i=0;i<10;i++) n+=c->gain[i]!=0;
	for (int i=0;i<FINE;i++) n+=c->fine[i]!=0;
	for (int i=0;i<c->count;i++) n+=c->peaks[i].gain!=0;
	return n;
}

static void sound_text(char *out,size_t size,const struct sound *s)
{
	int n=0;
	*out=0;
#define ADD(...) do { if (n<(int)size) n+=snprintf(out+n,size-n,"%s",n?", ":""); if (n<(int)size) n+=snprintf(out+n,size-n,__VA_ARGS__); } while (0)
	if (s->speed!=100) ADD("%.2fx",s->speed*.01);
	if (s->tape && s->speed!=100) ADD("vinyl");
	if (!s->tape && s->pitch) ADD("%+d st",s->pitch);
	if (!s->fx.bypass && (adjusted(&s->fx) || s->fx.preamp)) ADD("EQ");
	if (s->fx.wet) ADD("reverb");
	if (s->fx.bass) ADD("bass");
	if (s->fx.width!=100 || s->fx.mono) ADD("stereo");
#undef ADD
	if (!n) snprintf(out,size,"Plain");
}

/* ---- the file ---- */

struct knob { int *at,min,max; };
/* The numbers of a sound in the order of the file, without its parametric bands. */
static int knobs_of(struct sound *s,struct knob *k)
{
	struct controls *c=&s->fx;
	struct knob first[]={{&s->on,0,1},{&s->speed,50,200},{&s->pitch,-12,12},{&s->tape,0,1},{&s->quality,0,1},{&s->formants,0,1},
		{&c->bass,0,12},{&c->width,0,200},{&c->mono,0,1},{&c->room,0,100},{&c->wet,0,100},{&c->preamp,-120,120},{&c->bypass,0,1}};
	int n=sizeof first/sizeof *first;
	memcpy(k,first,sizeof first);
	for (int i=0;i<3;i++) k[n++]=(struct knob){c->tone+i,-120,120};
	for (int i=0;i<10;i++) k[n++]=(struct knob){c->gain+i,-120,120};
	for (int i=0;i<FINE;i++) k[n++]=(struct knob){c->fine+i,-120,120};
	k[n++]=(struct knob){&c->count,0,PEAKS};
	return n;
}
enum { SOUND_KNOBS=14+3+10+FINE };

static int peaks_of(struct sound *s,struct knob *k)
{
	int n=0;
	for (int i=0;i<s->fx.count;i++) {
		struct peak *p=s->fx.peaks+i;
		k[n++]=(struct knob){&p->hz,20,20000}; k[n++]=(struct knob){&p->gain,-120,120}; k[n++]=(struct knob){&p->q,1,120};
	}
	return n;
}

static int read_knobs(char **at,const struct knob *k,int n)
{
	for (int i=0;i<n;i++) {
		char *end;
		long v=strtol(*at,&end,10);
		if (end==*at || v<k[i].min || v>k[i].max) return 0;
		*k[i].at=v; *at=end;
	}
	return 1;
}

static void albums_path(char *out,size_t size) { snprintf(out,size,"%s.albums",lib.path); }

static void save_albums(void)
{
	char path[PATH_MAX+32],temp[PATH_MAX+48];
	if (albums_shut || !writable) return;
	albums_path(path,sizeof path);
	snprintf(temp,sizeof temp,"%s.XXXXXX",path);
	int fd=mkstemp(temp);
	FILE *f=fd<0?NULL:fdopen(fd,"w");
	if (!f) { if (fd>=0) { close(fd); unlink(temp); } say("Could not save your albums. Check storage."); return; }
	fputs(albums_head,f);
	for (int a=0;a<nalbums;a++) {
		const char *cover=albums[a].cover?strrchr(albums[a].cover,'/')+1:"";
		fprintf(f,"A\t%s\t%s\n",cover,albums[a].name);
		for (int i=0;i<albums[a].count;i++) {
			struct track *t=albums[a].tracks+i;
			fprintf(f,"S\t%s\n",lib.songs[t->song].path);
			if (!t->sound) continue;
			struct knob k[SOUND_KNOBS+3*PEAKS];
			int n=knobs_of(t->sound,k);
			n+=peaks_of(t->sound,k+n);
			fputc('O',f);
			for (int j=0;j<n;j++) fprintf(f,"%c%d",j?' ':'\t',*k[j].at);
			fputc('\n',f);
		}
	}
	int ok=!ferror(f) && !fflush(f) && !fsync(fd);
	if (fclose(f) || !ok || rename(temp,path)) { unlink(temp); say("Could not save your albums. Check storage."); return; }
	albums_changed=0;
}

static int parse_albums(FILE *f)
{
	char line[PATH_MAX+1024];
	if (!fgets(line,sizeof line,f) || strcmp(line,albums_head)) return 0;
	struct track *track=NULL;
	while (fgets(line,sizeof line,f)) {
		if (!strchr(line,'\n')) return 0;
		line[strcspn(line,"\n")]=0;
		if (line[0] && line[1]!='\t') return 0;
		char *rest=line+2;
		if (line[0]=='A') {
			char *cover=strsep(&rest,"\t");
			if (nalbums==OWN || !rest || !*rest || strlen(rest)>=sizeof albums->name || strchr(cover,'/')) return 0;
			struct album *a=albums+nalbums++;
			*a=(struct album){0};
			strcpy(a->name,rest);
			if (*cover && asprintf(&a->cover,"%.*s%s",(int)(strrchr(lib.path,'/')+1-lib.path),lib.path,cover)<0) a->cover=NULL;
			track=NULL;
		} else if (line[0]=='S') {
			if (!nalbums) return 0;
			int id=library_find(&lib,rest);         /* (a song that an older version took out is simply not there) */
			track=id<0?NULL:album_add(nalbums-1,id);
		} else if (line[0]=='O') {
			struct sound s={0};
			struct knob k[SOUND_KNOBS+3*PEAKS];
			if (!read_knobs(&rest,k,knobs_of(&s,k)) || !read_knobs(&rest,k,peaks_of(&s,k))) return 0;
			if (track && (track->sound=malloc(sizeof s))) *track->sound=s;
			track=NULL;
		} else return 0;
	}
	return !ferror(f);
}

static void open_albums(void)
{
	char path[PATH_MAX+32];
	albums_path(path,sizeof path);
	FILE *f=fopen(path,"r");
	albums_shut=f?!parse_albums(f):errno!=ENOENT;
	if (f) fclose(f);
	albums_changed=0;
}

/* ---- changes ---- */

static void forget_cover(int id);

static void album_remove(int album,int song)
{
	struct album *a=albums+album;
	struct track *t=track_of(album,song);
	if (!t) return;
	free(t->sound);
	memmove(t,t+1,(a->tracks+--a->count-t)*sizeof *t);
	albums_changed=1;
}

/* After songs came, went or moved. */
static void album_done(int album)
{
	forget_cover(TRACKS+album);                     /* (without a picture of its own it shows the first song's) */
	save_albums();
	sound_switched();
	changes++;
	redraw();
}

/* Songs got other numbers, or are gone (now[] <0). */
static void albums_renumber(const int *now)
{
	for (int a=0;a<nalbums;a++) {
		int n=0;
		for (int i=0;i<albums[a].count;i++) {
			struct track t=albums[a].tracks[i];
			if (now[t.song]<0) { free(t.sound); albums_changed=1; continue; }
			t.song=now[t.song];
			albums[a].tracks[n++]=t;
		}
		albums[a].count=n;
	}
}

static int without_album(int *ids,int n,int album)
{
	for (int i=0;i<n;i++) {
		int a=album_of(ids[i]);
		if (a>=album) ids[i]=item_of(song_of(ids[i]),a==album?-1:a-1);
	}
	return n;
}

/* What plays of it goes on as the plain song. */
static void album_delete(int album)
{
	struct album *a=albums+album;
	for (int i=0;i<a->count;i++) free(a->tracks[i].sound);
	free(a->tracks);
	if (a->cover) { unlink(a->cover); free(a->cover); }
	memmove(a,a+1,(--nalbums-album)*sizeof *a);
	without_album(queue,queued,album);
	without_album(source,source_count,album);
	without_album(play_order,order_count,album);
	if (current_own==album) current_own=-1;
	else if (current_own>album) current_own--;
	albums_changed=1;
	for (int i=album;i<=nalbums;i++) forget_cover(TRACKS+i);
	save_albums();
	sound_switched();
}

/* The marked songs go before the track at `slot`. */
static void album_move(int album,int slot)
{
	struct album *a=albums+album;
	struct track *order=malloc((a->count+1)*sizeof *order);
	if (!order) return;
	int n=0;
	for (int part=0;part<3;part++) for (int i=0;i<a->count;i++) {
		int marked=lib.songs[a->tracks[i].song].marked;
		if (part==1?marked:!marked && (i<slot)==(part==0)) order[n++]=a->tracks[i];
	}
	int moved=memcmp(order,a->tracks,n*sizeof *order)!=0;
	memcpy(a->tracks,order,n*sizeof *order);
	free(order);
	if (moved) { albums_changed=1; album_done(album); }
}

/* The picture is copied: the album keeps it when the file in Downloads is gone. */
static int album_cover(int album,const char *path)
{
	struct vk_image *test=file_cover(path,8);
	if (!test) return 0;
	vk_image_free(test);
	char copy[PATH_MAX+32],buffer[65536];
	snprintf(copy,sizeof copy,"%s.cover-XXXXXX",lib.path);
	int in=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK),out=in<0?-1:mkstemp(copy),ok=out>=0;
	ssize_t n;
	while (ok && (n=read(in,buffer,sizeof buffer))) ok=n>0 && write(out,buffer,n)==n;
	if (ok) ok=!fsync(out);
	if (in>=0) close(in);
	if (out>=0) { close(out); if (!ok) unlink(copy); }
	char *name=ok?strdup(copy):NULL;
	if (!name) return 0;
	struct album *a=albums+album;
	char *old=a->cover;
	a->cover=name;
	albums_changed=1;
	save_albums();
	if (old) { if (!albums_changed) unlink(old); free(old); }
	forget_cover(TRACKS+album);
	return 1;
}
