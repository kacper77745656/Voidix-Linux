#define _GNU_SOURCE
/* V-Music. Library and transport share one window in the app sandbox. */
#include "vui.h"
#include "music_library.h"
#include "music_audio.h"
#include "music_project.h"
#include "music_vinyl.h"
#include "vk_page.h"
#include <dirent.h>
#include <emmintrin.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static struct vui ui;
static struct library lib;
#include "music_text.h"
enum category { ALL, ALBUMS, ARTISTS, GENRES, ADDED, FAVOURITES, RECENT, RATED };
static const char *categories[]={"Songs","Albums","Artists","Genres","Recently added","Favourites","Recently played","Top rated"};
enum { BY_TITLE, BY_ARTIST, BY_ALBUM, BY_ADDED, BY_RATING, BY_PLAYS, BY_PLAYED, BY_TRACK, BY_LENGTH };
static int category, group=-1, sort_by, backwards, collapsed, side_scroll, repeat, shuffle, volume=100;
static int source[TRACKS],source_count;           /* what plays, in the order of its list */
static int play_order[TRACKS],order_count,cursor=-1,drawer;     /* the same, shuffled when that is on */
static int following;                             /* the song came by itself or by Next (1) or Previous (-1) */
static char origin[300]="Songs";
static int queue[TRACKS], queued, queue_scroll, queue_drag=-1;
static char search[192], edit_title[256], edit_artist[192], edit_album[192], edit_cover[PATH_MAX];
static int popup, menu_x, menu_y;
static int tools_scroll, count_play;
static int playlist=-1, rating, current=-1, selected=-1, offset, visible[TRACKS], nvisible;
static int groups[TRACKS], ngroups, group_size[TRACKS];     /* the albums, artists or genres: a song of each, and by it how many */
static int64_t visible_time;
static int anchor=-1, picked[TRACKS], npicked;    /* where a range starts; the songs a menu or a drag is about */
static int carry=-1, carrying, carry_x, carry_y;  /* songs taken to a playlist or the queue */
static unsigned changes=1;                        /* counts changes to the library, for collect() */
static int list_room;                             /* the height of the song list (px) */
static int missing=-1;                            /* how many songs have no file, -1: not looked for */
static enum page { SONGS, CREATE, RENAME, MEMBERSHIP, DELETE_LIST, IMPORT, CHOOSE, NOW, SETTINGS, INFO, QUEUE, EQUALIZER, SPEED } page;
static char entry[80], notice[256];
static int writable, dirty, unsaved, add_after=-1;
static struct dirent **files;
static int file_count,picking;
static struct playback audio;
static int events[2], work[2], active, playing, dragging, probe, capture_pause;
static int64_t position, duration;
static struct vinyl_clock vinyl_clock;
static pthread_t thread;

/* A thread's or a tag reader's work with one file, whichever kind it is. */
static void *play_file(void *data)
{
	struct playback *p=data;
	return music_project(p->path)?project_play(p):music_play(p);
}

#include "music_tags.h"
#define SCL(n) ((n)*ui.s)
static void redraw(void) { vwin_redraw(ui.win); }
static void say(const char *msg) { snprintf(notice,sizeof notice,"%s",msg); redraw(); }
static void save(void)
{
	dirty=!writable || !library_save(&lib);
	unsaved=0;
	changes++;
	redraw();
}

static const char *group_name(int i)
{
	struct song *s=&lib.songs[i];
	const char *name=category==ALBUMS?s->album:category==ARTISTS?s->artist:s->genre;
	return *name?name:"Unknown";
}

static int matches(int i)
{
	struct song *s=&lib.songs[i];
	if (rating && s->rating<rating) return 0;
	if (category==FAVOURITES && s->rating!=5) return 0;
	if (category==RATED && s->rating<4) return 0;
	if (category==RECENT && !s->played) return 0;
	if (group>=0 && strcasecmp(group_name(group),group_name(i))) return 0;
	if (playlist>=0 && !(s->lists&(UINT64_C(1)<<playlist))) return 0;
	/* Every word, wherever it is. */
	for (const char *p=search;;) {
		char word[sizeof search];
		p+=strspn(p," ");
		int n=strcspn(p," ");
		if (!n) return 1;
		snprintf(word,sizeof word,"%.*s",n,p);
		if (!like(s->title,word) && !like(s->artist,word) && !like(s->album,word) && !like(s->genre,word)) return 0;
		p+=n;
	}
}

static int compare(const void *left,const void *right)
{
	int a=*(const int *)left,b=*(const int *)right;
	const struct song *x=&lib.songs[a],*y=&lib.songs[b];
	int track=(x->track?x->track:INT_MAX)-(y->track?y->track:INT_MAX), order=0;
	switch (sort_by) {
	case BY_TITLE: order=by_name(x->title,y->title); break;
	case BY_ARTIST: order=by_name(x->artist,y->artist); break;
	case BY_ALBUM: order=by_name(x->album,y->album); break;
	case BY_ADDED: order=b-a; break;
	case BY_RATING: order=y->rating-x->rating; break;
	case BY_PLAYS: order=(x->plays<y->plays)-(x->plays>y->plays); break;
	case BY_PLAYED: order=(x->played<y->played)-(x->played>y->played); break;
	case BY_TRACK: order=track; break;
	case BY_LENGTH: order=(x->duration>y->duration)-(x->duration<y->duration); break;
	}
	if (order) return backwards?-order:order;
	if (sort_by==BY_ARTIST) order=by_name(x->album,y->album);
	if (!order && (sort_by==BY_ARTIST || sort_by==BY_ALBUM)) order=track;
	return order?order:a-b;
}

static int compare_group(const void *left,const void *right)
{
	const char *x=group_name(*(const int *)left),*y=group_name(*(const int *)right);
	int order=by_name(x,y);
	if (!order) order=strcasecmp(x,y);
	return order?order:compare(left,right);
}

static int grid(void) { return category>=ALBUMS && category<=GENRES && group<0; }

/* The songs of the view in their order, and in a grid its groups. Until 2026-12-22 every picture did this again. */
static void collect(void)
{
	static struct view { unsigned changes; int category,group,playlist,rating,sort_by,backwards; char search[sizeof search]; } last;
	struct view now;
	memset(&now,0,sizeof now);
	now.changes=changes; now.category=category; now.group=group; now.playlist=playlist; now.rating=rating;
	now.sort_by=sort_by; now.backwards=backwards;
	strcpy(now.search,search);
	if (!memcmp(&now,&last,sizeof now)) return;
	last=now;
	nvisible=ngroups=0;
	visible_time=0;
	for (int i=0;i<lib.count;i++) if (matches(i)) { visible[nvisible++]=i; visible_time+=lib.songs[i].duration; }
	if (grid()) {
		memcpy(groups,visible,nvisible*sizeof *groups);
		qsort(groups,nvisible,sizeof *groups,compare_group);
		for (int i=0;i<nvisible;i++) {
			if (!ngroups || strcasecmp(group_name(groups[ngroups-1]),group_name(groups[i]))) {
				groups[ngroups]=groups[i];
				group_size[groups[ngroups++]]=0;
			}
			group_size[groups[ngroups-1]]++;
		}
		if (sort_by>BY_ALBUM) qsort(groups,ngroups,sizeof *groups,compare);
		else if (backwards) for (int i=0;i<ngroups/2;i++) {
			int swap=groups[i];
			groups[i]=groups[ngroups-1-i]; groups[ngroups-1-i]=swap;
		}
	}
	qsort(visible,nvisible,sizeof *visible,compare);
}

static void show(enum page next)
{
	if (next!=IMPORT) picking=0;
	if (next!=SONGS || page!=SONGS) drawer=0;
	page=next; popup=tools_scroll=0; missing=-1;
	offset=0;
	notice[0]=0;
	vui_focus(&ui,-1);
	if (next==CREATE || next==RENAME) {
		snprintf(entry,sizeof entry,"%s",next==RENAME?lib.names[playlist]:"");
		vui_focus_next(&ui);
	}
	redraw();
}

/* Chooses this song alone (-1: none). */
static void mark_only(int id)
{
	for (int i=0;i<lib.count;i++) lib.songs[i].marked=i==id;
	selected=anchor=id;
}

/* The chosen songs of the view, in its order. */
static void pick(void)
{
	collect();
	npicked=0;
	for (int i=0;i<nvisible;i++) if (lib.songs[visible[i]].marked) picked[npicked++]=visible[i];
}

static void view(int list)
{
	playlist=list; category=ALL; group=-1; sort_by=backwards=0; search[0]=0;
	rating=0;
	mark_only(-1);
	show(SONGS);
}

#include "music_engine.h"
static void load_lyrics(void);

/* Puts what plays in order again: `id` goes on, and with shuffle the others come after it by chance. */
static void arrange(int id)
{
	order_count=source_count;
	memcpy(play_order,source,source_count*sizeof *source);
	cursor=-1;
	for (int i=0;i<order_count;i++) if (play_order[i]==id) cursor=i;
	if (shuffle) {
		int first=cursor>=0;
		if (first) { play_order[cursor]=play_order[0]; play_order[0]=id; cursor=0; }
		for (int i=order_count-1;i>first;i--) {
			int j=first+rand()%(i-first+1),swap=play_order[i];
			play_order[i]=play_order[j]; play_order[j]=swap;
		}
	}
	queue_scroll=0;
}

static void play_list(int id)
{
	collect();
	snprintf(origin,sizeof origin,"%s",group>=0?group_name(group):playlist>=0?lib.names[playlist]:categories[category]);
	source_count=nvisible;
	memcpy(source,visible,nvisible*sizeof *visible);
	arrange(id);
}

static void launch(void)
{
	if (active || (!playing && !probe) || current<0) return;
	eventfd_t old;
	eventfd_read(halted,&old);
	audio=(struct playback){.notify=events[1],.probe=probe,.start=position,.position=position,.duration=duration};
	snprintf(audio.path,sizeof audio.path,"%s",lib.songs[current].path);
	if (!probe) {
		change_volume();
		if (!order_count) play_list(current);
		int follow=queued || repeat || cursor+1<order_count;
		engine.follow=follow || loop_b>loop_a;
		engine.sent=engine.unsent=engine.initialized=0;
		engine.last=position;
		engine.gain=lib.songs[current].gain;
		engine.voidengine=quality && !tape;
		engine.voice=formants;
		engine.tempo=speed*.01;
		engine.ratio=tape?engine.tempo:exp2(pitch/12.);
		rendering=engine.voidengine && (engine.tempo!=1 || engine.ratio!=1);
		engine.fade=loop_b>loop_a?0:crossfade;
		audio.end=loop_b;
		audio.context=&engine;
		audio.output=audio_output;
	}
	if (pthread_create(&thread,NULL,probe?play_file:run_player,&audio)) {
		playing=0;
		rendering=0;
		say("Could not start the audio worker.");
	} else active=1;
}

/* A changed request supersedes any pending seek while the old worker stops. */
static void transport(int id,int64_t at,int play)
{
	vinyl_clock.ready=0;
	capture_pause=following=0;
	if (active) halt();
	probe=id>=0 && !play && (current!=id || !duration);
	if (current!=id) loop_a=loop_b=-1;
	if (current!=id) duration=id<0?0:lib.songs[id].duration;
	int switched=current!=id;
	current=id;
	if (switched) load_lyrics();
	position=at;
	playing=play && id>=0;
	dragging=0;
	if (switched || !at) count_play=playing && !at;
	if (playing || probe) { notice[0]=0; launch(); }
	redraw();
}

static void step(int direction,int wrap)
{
	if (direction>0 && queued) {
		int id=queue[0];
		memmove(queue,queue+1,--queued*sizeof *queue);
		transport(id,0,1);
		following=1;
		return;
	}
	if (!order_count) play_list(current);
	if (!order_count) return;
	int i=cursor+direction;
	if (wrap || repeat==1) i=(i+order_count)%order_count;
	if (i>=0 && i<order_count) {
		cursor=i;
		transport(play_order[i],0,1);
		following=direction;
	}
}

/* The start of the song first, then the song before it. */
static void previous(void)
{
	if (current>=0 && position>3000000) transport(current,0,playing);
	else step(-1,1);
}

static void toggle(void)
{
	if (current<0 || (!playing && !order_count && !matches(current))) {
		collect();
		if (nvisible) { transport(visible[0],0,1); return; }
		say("No songs in this view.");
	}
	else {
		int pause=playing && active && !audio.stop;
		transport(current,position,!playing);
		capture_pause=pause;
	}
}

static void note_play(void)
{
	if (!count_play || current<0 || audio.probe) return;
	count_play=0;
	struct song *song=&lib.songs[current];
	song->plays++;
	song->played=time(NULL);
	save();
}

/* Where the song is by now. */
static void hear(void)
{
	if (!active || audio.stop || audio.probe) return;
	duration=audio.duration;
	if (!dragging) position=audio.position;
}

/* The audio thread says once that the song goes on, and again when a picture has shown it (seen). None is made while the
   window cannot be seen, and the turning record looks by itself: nothing wakes this thread then. */
static void seen(void) { if (!vinyl_clock.ready) audio.pending=0; }

static void update(struct vwin *w,int fd,void *ud)
{
	static int failed;                       /* songs in a row that did not play */
	(void)ud;
	char c;
	if (read(fd,&c,1)!=1) return;
	if (c=='+') {
		int plays=audio.position>audio.start;
		if (audio.stop || !plays) audio.pending=0;
		if (audio.stop) return;
		if (plays) { note_play(); failed=0; }
		hear();
		vwin_redraw_moving(w);
		return;
	}
	pthread_join(thread,NULL);
	active=0;
	if (audio.stop) {
		if (engine.pcm) close_output(0);
		if (capture_pause && !dragging) {
			position=audio.position;
			if (duration && position>=duration) position=0;
			redraw();
		}
		capture_pause=0;
		launch();
		return;
	}
	if (audio.probe) {
		probe=0;
		duration=audio.duration;
		if (audio.error) say(audio.error);
		redraw();
		return;
	}
	if (!audio.error) note_play();
	playing=0;
	position=0;
	dragging=0;
	if (audio.error) {
		/* A song that is gone does not stop the ones after it. */
		char lost[sizeof notice];
		snprintf(lost,sizeof lost,"%s",audio.error);
		if (following && audio.error!=no_output && repeat!=2 && failed++<50) {
			snprintf(lost,sizeof lost,"Skipped %s. %s",lib.songs[current].title,audio.error);
			step(following,0);
		}
		say(lost);
	}
	else if (audio.reached_end && loop_a>=0) transport(current,loop_a,1);
	else if (repeat==2) transport(current,0,1);
	else step(1,0);
	if (!active && engine.pcm) close_output(1);
	redraw();
}

static void rate(int id,int value)
{
	if (id<0) return;
	lib.songs[id].rating=value;
	save();
}

/* Tags are read a few at a time between two pictures: a big folder shows at once and fills in, and the window answers.
 * A byte in a pipe of its own brings the next turn, and nothing runs when they are read. */
static int reading=-1,read_count;            /* the next song to look at; -1: done */
static int covers_asked;                     /* another picture is wanted for the covers that did not fit in the last one */

static void read_later(int id)
{
	if (reading<0) {
		if (write(work[1],"",1)!=1) return;
		reading=id; read_count=0;
	} else if (id<reading) reading=id;
}

static void read_some(struct vwin *w,int fd,void *data)
{
	static long long shown;
	(void)w; (void)data;
	char c;
	if (read(fd,&c,1)!=1) return;
	if (covers_asked) { covers_asked=0; redraw(); }
	if (reading<0) return;
	long long now=vwin_now_ms(),end=now+10;
	while (reading<lib.count && now<end) {
		read_count+=read_tags(&lib.songs[reading++]);
		now=vwin_now_ms();
	}
	if (reading<lib.count && write(work[1],"",1)==1) {
		if (!read_count || now-shown<250) return;
	} else {
		reading=-1;
		if (read_count || unsaved) save();
	}
	shown=now;
	changes++;
	redraw();
}

static int import_path(const char *path,int play)
{
	if (access(path,R_OK)) { say("Cannot read this file. Drag it here from Files."); return 0; }
	int before=lib.count,id=library_add(&lib,path);
	if (id<0) { say("Cannot add file. Check the format or library size."); return 0; }
	if (lib.count!=before) { library_forget(&lib,path); unsaved=1; }
	changes++;
	if (play) read_tags(&lib.songs[id]);
	else read_later(id);
	if (playlist>=0 && !(lib.songs[id].lists&(UINT64_C(1)<<playlist))) { lib.songs[id].lists|=UINT64_C(1)<<playlist; unsaved=1; }
	if (play) { play_list(id); transport(id,0,1); }
	else if (current<0) transport(id,0,0);
	return 1;
}

static int supported(const struct dirent *d)
{
	if (picking) {
		const char *ext=strrchr(d->d_name,'.');
		return d->d_name[0]!='.' && (d->d_type==DT_DIR || (ext &&
		       (!strcasecmp(ext,".jpg") || !strcasecmp(ext,".jpeg") || !strcasecmp(ext,".png"))));
	}
	return d->d_name[0]!='.' && (d->d_type==DT_DIR || music_file(d->d_name));
}

#include "music_folders.h"

static int drop(struct vwin *w,const char *path)
{
	(void)w;
	if (!path) return page==SONGS;
	if (page!=SONGS) return 0;
	struct stat st;
	int before=lib.count;
	if (stat(path,&st) || !S_ISDIR(st.st_mode)) {
		if (import_path(path,0)) { rating=0; say("Added to library."); }
	} else {
		int ok=scan_folder(path,0,0);
		rating=0;
		char message[96];
		int n=lib.count-before;
		snprintf(message,sizeof message,"Added %d song%s.%s",n,n==1?"":"s",ok?"":" Some files could not be added.");
		say(message);
	}
	return 0;
}

static void add_files(int which)
{
	int n=0;
	for (int i=0;i<file_count;i++) if (which<0 || i==which) {
		char path[PATH_MAX+256];
		snprintf(path,sizeof path,"%s/%s",folder,files[i]->d_name);
		if (files[i]->d_type==DT_DIR) {
			if (which>=0 && strlen(path)<PATH_MAX) { browse_path(path); return; }
		} else if (picking) {
			if (strlen(path)>=sizeof edit_cover) { say("Path too long."); return; }
			strcpy(edit_cover,path); picking=0; show(INFO); return;
		} else n+=import_path(path,0);
	}
	save();
	view(playlist);
	if (!n) say("No songs added. Check the file names and library size.");
	else if (which<0 && n<file_count) say("Some files could not be added.");
}

static void commit_name(void)
{
	if (!entry[strspn(entry," ")] || strpbrk(entry,"\r\n\t")) { say("Enter a playlist name."); return; }
	for (int i=0;i<lib.nlists;i++) {
		if ((page!=RENAME || playlist!=i) && !strcasecmp(lib.names[i],entry)) {
			say("That playlist name is in use.");
			return;
		}
	}
	if (page==CREATE && lib.nlists>=LISTS) { say("The library already has 64 playlists."); return; }
	int id=page==RENAME?playlist:lib.nlists++;
	strcpy(lib.names[id],entry);
	if (page==CREATE && add_after>=0) {
		for (int i=0;i<npicked;i++) lib.songs[picked[i]].lists|=UINT64_C(1)<<id;
		show(MEMBERSHIP);
	} else view(id);
	save();
}

static void cancel_page(void)
{
	if (picking) { picking=0; show(INFO); return; }
	show(page==CREATE && add_after>=0?MEMBERSHIP:SONGS);
}

/* The song of row `to` is chosen and in sight. With `range` so are the ones from the last one chosen alone. */
static void go_to(int to,int range)
{
	if (!nvisible) return;
	to=to<0?0:to>=nvisible?nvisible-1:to;
	int from=to,top=to*SCL(52);
	if (range) for (int i=0;i<nvisible;i++) if (visible[i]==anchor) from=i;
	int keep=visible[from];
	mark_only(visible[to]);
	for (int i=from<to?from:to;i<=(from>to?from:to);i++) lib.songs[visible[i]].marked=1;
	anchor=keep;
	if (offset>top) offset=top;
	if (offset<top+SCL(52)-list_room) offset=top+SCL(52)-list_room;
	redraw();
}

static int row_of(int id)
{
	collect();
	for (int i=0;i<nvisible;i++) if (visible[i]==id) return i;
	return -1;
}

/* Up, Down and the like in the song list. */
static int list_key(unsigned k,int mods)
{
	if (page!=SONGS || grid()) return 0;
	int at=row_of(selected),step=list_room/SCL(52)-1;
	if (step<1) step=1;
	if (k==KEY_ENTER || k==KEY_KPENTER) {
		if (at>=0) { play_list(selected); transport(selected,0,1); }
		return 1;
	}
	if (k==KEY_DELETE && playlist>=0) {
		pick();
		for (int i=0;i<npicked;i++) lib.songs[picked[i]].lists&=~(UINT64_C(1)<<playlist);
		if (!npicked) return 1;
		save();
		collect();
		if (nvisible) go_to(at,0);
		say("Removed from the playlist.");
		return 1;
	}
	if (k==KEY_UP) at=at<0?0:at-1;
	else if (k==KEY_DOWN) at++;
	else if (k==KEY_PAGEUP) at-=step;
	else if (k==KEY_PAGEDOWN) at+=step;
	else if (k==KEY_HOME) at=0;
	else if (k==KEY_END) at=nvisible-1;
	else return 0;
	go_to(at,mods&VW_SHIFT);
	return 1;
}

static void key(struct vwin *w,unsigned k,uint32_t ch,int mods)
{
	hear();
	if ((mods&VW_CTRL) && k==KEY_W) { vwin_close(w); return; }
	if (k==KEY_STOP) { transport(current,0,0); return; }
	if (k==KEY_PLAYPAUSE) { toggle(); return; }
	if (k==KEY_NEXTSONG || k==KEY_PREVIOUSSONG) { if (k==KEY_NEXTSONG) step(1,1); else previous(); return; }
	if (k==KEY_ESC) {
		if (popup) { popup=0; redraw(); }
		else if (drawer) { drawer=0; redraw(); }
		else if (ui.focus>=0 && page==SONGS) { vui_focus(&ui,-1); search[0]=0; redraw(); }
		else cancel_page();
		return;
	}
	if ((mods&VW_CTRL) && k==KEY_F) { show(SONGS); vui_focus_next(&ui); return; }
	if (page==INFO || (page==SONGS && ui.focus>=0)) {
		int found=page==SONGS && (k==KEY_ENTER || k==KEY_KPENTER || k==KEY_DOWN);
		if (k==KEY_ENTER || found) vui_focus(&ui,-1);
		else vui_key(&ui,k,ch,mods);
		if (found && !grid()) go_to(row_of(selected),0);
		return;
	}
	if (page==CREATE || page==RENAME) {
		if (k==KEY_ENTER) commit_name();
		else vui_key(&ui,k,ch,mods);
		return;
	}
	if (popup) return;
	if (mods&VW_CTRL) {
		if (k==KEY_LEFT) previous();
		if (k==KEY_RIGHT) step(1,1);
		if (k==KEY_A && page==SONGS && !grid()) {
			collect();
			for (int i=0;i<nvisible;i++) lib.songs[visible[i]].marked=1;
			redraw();
		}
		if (k==KEY_O) browse();
		if (k==KEY_N) { add_after=-1; show(CREATE); }
	} else if (list_key(k,mods)) return;
	else if (k==KEY_SPACE) toggle();
	else if ((k==KEY_LEFT || k==KEY_RIGHT) && current>=0 && duration) {
		int64_t at=position+(k==KEY_LEFT?-5000000:5000000);
		transport(current,at<0?0:at>=duration?duration-1:at,playing);
	} else if (k==KEY_EQUAL || k==KEY_MINUS || k==KEY_KPPLUS || k==KEY_KPMINUS) {
		volume+=k==KEY_MINUS || k==KEY_KPMINUS?-5:5;
		if (volume<0) volume=0;
		if (volume>100) volume=100;
		change_volume();
	}
	else if (k>=KEY_1 && k<=KEY_5) rate(current,k-KEY_1+1);
	else if (k==KEY_0) rate(current,0);
}

static void scroll(struct vwin *w,int x,int y,int dy)
{
	static int rest;
	int s=ui.s;
	if (w->w>=640*s && w->h>=340*s && x>=w->w-175*s && y>=w->h-50*s) {       /* over the volume: 5% a notch */
		int turn=(rest+=dy)/(2*s),was=volume;
		rest-=turn*2*s;
		volume=volume-turn<0?0:volume-turn>100?100:volume-turn;
		if (volume!=was) change_volume();
		return;
	}
	rest=0;
	if (drawer==EQUALIZER) { ui.scroll+=dy; redraw(); }       /* (the wheel also changes a band's width) */
	else vui_scroll(&ui,dy);
}

static void pointer(struct vwin *w,int what,int x,int y,int button)
{
	hear();
	int s=w->scale, W=w->w/s, H=w->h/s, x0=246*s, x1=(W-246)*s;
	if (what==VW_PTR_DOWN && button==BTN_LEFT && duration && current>=0 &&
	    x>=x0-6*s && x<=x1+6*s && W>=850 && H>=500 && abs(y-(H-24)*s)<=12*s && !popup) dragging=1;
	if (dragging) {
		if (what==VW_PTR_LEAVE) { dragging=0; redraw(); return; }
		position=x<=x0?0:x>=x1?duration-1:(int64_t)((long double)duration*(x-x0)/(x1-x0));
		if (what==VW_PTR_UP) transport(current,position,playing);
		redraw();
		return;
	}
	if (carry>=0 && what==VW_PTR_MOVE && ui.down && !carrying && abs(x-carry_x)+abs(y-carry_y)>8*s) {
		if (!lib.songs[carry].marked) mark_only(carry);
		pick();
		carrying=npicked>0;
	}
	vui_pointer(&ui,what,x,y,button);
	if (what==VW_PTR_LEAVE || (what==VW_PTR_UP && !carrying)) carry=-1;
	if (what==VW_PTR_LEAVE) carrying=0;
}

static struct vui_rect rect(int x,int y,int width,int h)
{
	return (struct vui_rect){SCL(x),SCL(y),SCL(width),SCL(h)};
}

static void text(int x,int y,int width,int height,const char *str,int size,uint32_t col,int center)
{
	int weight=size>=15?VK_SEMIBOLD:VK_REGULAR;
	int pad=center?(SCL(width)-vk_text_width(ui.font,weight,SCL(size),str))/2:0;
	vui_text(&ui,SCL(x)+(pad>0?pad:0),SCL(y),SCL(height),str,SCL(size),col,weight,SCL(width));
}

static int button(int x,int y,int width,const char *label,int kind)
{
	return vui_button(&ui,rect(x,y,width,34),label,kind,1);
}

static int row(int x,int y,int width,int height,int selected_row)
{
	return vui_row(&ui,rect(x,y,width,height),selected_row,SCL(9));
}

/* The stars are small ten-vertex outlines, filled in horizontal spans. */
static void star(float x,float y,float r,uint32_t col,int fill)
{
	float px[10],py[10];
	for (int i=0;i<10;i++) {
		float a=i*M_PI/5, d=(i&1)?r*.49f:r;
		px[i]=x+sin(a)*d;
		py[i]=y-cos(a)*d;
	}
	if (fill) for (int j=(int)(y-r);j<=y+r;j++) {
		float crossings[10];
		int n=0;
		for (int k=0;k<10;k++) {
			int l=(k+1)%10;
			if ((py[k]>j)==(py[l]>j)) continue;
			float t=px[k]+(px[l]-px[k])*(j-py[k])/(py[l]-py[k]);
			int i=n++;
			while (i && crossings[i-1]>t) { crossings[i]=crossings[i-1]; i--; }
			crossings[i]=t;
		}
		for (int k=0;k+1<n;k+=2)
			vk_rrect(ui.cv,crossings[k],j,crossings[k+1]-crossings[k],1,0,col);
	}
	for (int i=0;i<10;i++) vk_line(ui.cv,px[i],py[i],px[(i+1)%10],py[(i+1)%10],1.25f*ui.s,col);
}

/* The empty ones show while the pointer is over them or what they belong to (shown). */
static void stars(int id,int x,int y,int pitch,int shown)
{
	int hover=vui_over(&ui,rect(x,y,5*pitch,32));
	for (int n=1;n<=5;n++) {
		int value=lib.songs[id].rating;
		int yes=n<=value;

		if (row(x,y,pitch,32,0)) rate(id,n==value?0:n);
		if (hover || shown || yes) star(SCL(x+pitch/2)-ui.ox,SCL(y+16)+ui.shy-ui.oy,SCL(pitch*.35f),yes?VK_RGB(0xf2c778):hover?C_TEXT2:C_OFF,yes);
		x+=pitch;
	}
}

/* The pages for playlists and for adding music, w wide at x, down to `bottom`. The strip above them has the name and the way back. */
static void panel(int x,int w,int bottom)
{
	if (page==CHOOSE) {
		text(x,58,w,30,lib.names[playlist],15,C_TEXT,0);
		if (!lib.count) text(x,96,w,40,"Add music first, then choose the songs here.",14,C_TEXT2,0);
		vui_scroll_begin(&ui,rect(x-8,96,w+16,bottom-96),SCL(lib.count*46),&offset);
		for (int i=offset/SCL(46);i<lib.count && SCL(i*46)<offset+SCL(bottom-96);i++) {
			int y=96+46*i;
			uint64_t bit=UINT64_C(1)<<playlist;
			int on=!!(lib.songs[i].lists&bit);
			if (row(x-8,y,w+16,42,on)) { lib.songs[i].lists^=bit; save(); }
			text(x+4,y,w-90,42,lib.songs[i].title,14,C_TEXT,0);
			text(x+w-74,y,70,42,on?"Remove":"Add",13,C_LIGHT,1);
		}
		vui_scroll_end(&ui);
		return;
	}
	if (page==CREATE || page==RENAME) {
		vui_field(&ui,rect(x,68,w,40),entry,sizeof entry,0,"Playlist name");
		if (button(x,122,120,page==CREATE?"Create":"Save",1)) commit_name();
		return;
	}
	if (page==DELETE_LIST) {
		text(x,62,w,30,lib.names[playlist],16,C_TEXT,0);
		text(x,92,w,28,"Its songs stay in your library.",14,C_TEXT2,0);
		if (button(x,134,140,"Delete playlist",2)) { playlist_remove(&lib,playlist); view(-1); save(); }
		return;
	}
	int importing=page==IMPORT, top=146;
	if (importing) {
		int up=strcmp(folder,lib.downloads) && !strncmp(folder,lib.downloads,strlen(lib.downloads));
		if (vui_icon(&ui,rect(x-6,57,32,32),VK_ICON_UP,up)) { show_folder(folder); return; }
		text(x+34,57,w-34,32,folder,14,C_TEXT2,0);
		if (picking) text(x,98,w,34,"Choose a PNG or JPEG picture.",14,C_TEXT,0);
		else {
			if (button(x,98,130,"Import folder",1)) { import_folder(0); return; }
			if (button(x+138,98,150,"Import and watch",0)) { import_folder(1); return; }
		}
		if (file_count<=0) text(x,top,w,44,picking?"No pictures here.":"No music in this folder.",14,C_TEXT2,0);
	} else {
		char several[32];
		snprintf(several,sizeof several,"%d songs",npicked);
		text(x,58,w,30,npicked==1?lib.songs[picked[0]].title:several,15,C_TEXT,0);
		if (button(x,96,130,"New playlist",1)) { add_after=picked[0]; show(CREATE); return; }
	}
	int total=importing?file_count:lib.nlists;
	if (total<=0) return;
	vui_scroll_begin(&ui,rect(x-8,top,w+16,bottom-top),SCL(total*46),&offset);
	for (int i=offset/SCL(46);i<total && SCL(i*46)<offset+SCL(bottom-top);i++) {
		int y=top+i*46,dir=importing && files[i]->d_type==DT_DIR;
		uint64_t bit=importing?0:UINT64_C(1)<<i;
		int on=!importing;
		for (int k=0;k<npicked && on;k++) on=!!(lib.songs[picked[k]].lists&bit);
		if (row(x-8,y,w+16,42,on)) {
			if (importing) add_files(i);
			else {
				for (int k=0;k<npicked;k++) {
					uint64_t *lists=&lib.songs[picked[k]].lists;
					*lists=on?*lists&~bit:*lists|bit;
				}
				save();
			}
			break;
		}
		vk_icon(ui.cv,!importing?VK_ICON_LIST:dir?VK_ICON_FOLDER:picking?VK_ICON_IMAGE:VK_ICON_NOTE,
		        VX(&ui,SCL(x+4)),VY(&ui,SCL(y+11)),SCL(20),dir?C_TEXT:C_TEXT2);
		text(x+36,y,w-122,42,importing?files[i]->d_name:lib.names[i],14,C_TEXT,0);
		text(x+w-74,y,70,42,importing?(dir?"Open":picking?"Pick":"Add"):on?"Remove":"Add",13,C_LIGHT,1);
	}
	vui_scroll_end(&ui);
}

#include "music_glow.h"

/* A box of the window (pixels), and whether two of them meet. */
struct spot { int x0,y0,x1,y1; };
static struct spot around(double x,double y,double r)
{
	return (struct spot){floor(x-r),floor(y-r),ceil(x+r)+1,ceil(y+r)+1};
}
static int meets(struct spot a,struct spot b) { return a.x0<b.x1 && b.x0<a.x1 && a.y0<b.y1 && b.y0<a.y1; }
static void changed(struct spot b) { vwin_touched_box(ui.win,b.x0,b.y0,b.x1-b.x0,b.y1-b.y0); }

/* `a` and f 256ths of the way from it to `b`, eight 16-bit numbers. */
static inline __m128i between(__m128i a,__m128i b,__m128i f)
{
	return _mm_srli_epi16(_mm_add_epi16(_mm_slli_epi16(a,8),_mm_mullo_epi16(_mm_sub_epi16(b,a),f)),8);
}

/* Four pixels of the label, each between four of the picture: from u,v on, and du,dv further for each (65536ths; SSE2: the
 * label is 70,000 pixels, 120 times a second). */
static inline void label_part(uint32_t *to,const uint32_t *pix,int w,int u,int v,int du,int dv)
{
	const __m128i none=_mm_setzero_si128();
	__m128i side[4],across[4];
	for (int k=0;k<4;k++,u+=du,v+=dv) {
		const uint32_t *p=pix+(size_t)(v>>16)*w+(u>>16);
		side[k]=between(_mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)p),none),
		                _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i *)(p+w)),none),_mm_set1_epi16(v>>8&255));
		across[k]=_mm_set1_epi16(u>>8&255);
	}
	__m128i two[2];
	for (int k=0;k<2;k++)
		two[k]=between(_mm_unpacklo_epi64(side[2*k],side[2*k+1]),_mm_unpackhi_epi64(side[2*k],side[2*k+1]),
		               _mm_unpacklo_epi64(across[2*k],across[2*k+1]));
	_mm_storeu_si128((__m128i *)to,_mm_or_si128(_mm_packus_epi16(two[0],two[1]),_mm_set1_epi32((int)0xff000000)));
}

/* The cover turned by the angle whose cosine and sine are c and s, `d` pixels around (cx,cy) of the window. bare: the record
 * without it, `wide` pixels a row, from its middle on. Only what is in `part` is drawn. */
static void label(struct vk_image *im,int cx,int cy,int d,double c,double s,const uint32_t *bare,int wide,struct vk_clip part)
{
	int w=im->w,du=lrint(c*65536),dv=lrint(-s*65536);
	uint32_t aside[2*d+2];
	for (int j=part.y0-cy>-d?part.y0-cy:-d;j<=d && cy+j<part.y1;j++) {
		double half=(d+.5)*(d+.5)-(double)j*j;
		half=half>0?sqrt(half):0;
		int n=half;
		if (!n || n>d) continue;
		int whole=cx-n>=part.x0 && cx+n<part.x1;
		uint32_t *row=vk_row(ui.cv,cy+j)+cx,*line=whole?row:aside+d,last[4];
		const uint32_t *under=bare+(ptrdiff_t)j*wide;
		int u=lrint((s*j-c*n+d+.5)*65536),v=lrint((c*j+s*n+d+.5)*65536),i=-n,rim=(half-n)*255;
		for (;i+4<=n+1;i+=4,u+=4*du,v+=4*dv) label_part(line+i,im->pix,w,u,v,du,dv);
		for (;i<=n;i++,u+=du,v+=dv) { label_part(last,im->pix,w,u,v,0,0); line[i]=last[0]; }
		line[-n]=vk_blend(under[-n],line[-n],rim);        /* a smooth rim */
		line[n]=vk_blend(under[n],line[n],rim);
		int from=part.x0-cx>-n?part.x0-cx:-n,to=part.x1-cx<n+1?part.x1-cx:n+1;
		if (!whole && to>from) memcpy(row+from,line+from,(size_t)(to-from)*4);
	}
}

/* The grooves and their fixed reflection are kept. Only the label, edge marks and
 * tonearm move with the transport: with `whole` 0 only they are drawn again. */
static void vinyl(int x,int y,int radius,double angle,double fraction,int whole)
{
	static int size,scale,at_x,at_y;
	static uint32_t *pixels,accent,light;
	static struct glow behind;                   /* what the bare record lies on */
	static struct spot marks[3],arm;             /* where the last picture has them */
	static double played;                        /* the arm's place in it */
	int r=SCL(radius),cx=SCL(x),cy=SCL(y),pad=SCL(8),d=2*(r+pad),left=cx-r-pad,top=cy-r-pad;
	if (r<10 || left<0 || top<0 || cx+r+pad>ui.cv->w || cy+r+pad>ui.cv->h) return;
	if (size!=r || scale!=ui.s || accent!=C_ACCENT || light!=C_LIGHT) {
		free(pixels);
		pixels=malloc((size_t)d*d*sizeof *pixels);
		if (!pixels) { size=0; return; }
		size=r; scale=ui.s; accent=C_ACCENT; light=C_LIGHT;
		behind.w=-1;
		struct vk_canvas platter={d,d,pixels};
		int center=r+pad;
		for (int j=-r;j<r;j++) for (int i=-r;i<r;i++) {
			double dist=hypot(i,j);
			if (dist>=r || dist<.30*r) continue;
			double shine=(i*.48-j*.877)/dist;
			double gloss=pow(fabs(shine),12);
			double groove=cos(dist*2.55/ui.s);
			int value=18+gloss*39+groove*(4+gloss*6);
			if (dist>.96*r || dist<.38*r || fmod(dist/r,.145)<.009) value=12+gloss*17;
			if (dist>r-1.5*ui.s) value=52;
			vk_row(&platter,j+center)[i+center]=VK_RGB((value<<16)|((value+2)<<8)|(value+6));
		}
		vk_circle(&platter,center,center,.319*r,C_ACCENT);
		vk_circle(&platter,center,center,.294*r,C_LIGHT);
		vk_circle(&platter,center,center,.288*r,C_ACCENT);
	}
	if (at_x!=left || at_y!=top || memcmp(&behind,&glow,sizeof glow)) {      /* another song: the grooves stay */
		uint32_t *fresh=malloc((size_t)d*d*sizeof *fresh);
		if (!fresh) return;
		struct vk_canvas platter={d,d,fresh};
		glow_box(&platter,left,top,left,top,left+d,top+d);
		vk_circle(&platter,r+pad,r+pad+SCL(5),r+SCL(2),VK_RGB(0x101114));
		for (int j=-r;j<r;j++) {
			int n=0;
			while (n<r && (n+1)*(n+1)+j*j<r*r) n++;
			if (n || abs(j)<r) memcpy(vk_row(&platter,j+r+pad)+r+pad-n,pixels+(size_t)(j+r+pad)*d+r+pad-n,(size_t)(2*n+1)*sizeof *fresh);
		}
		free(pixels);
		pixels=fresh; behind=glow; at_x=left; at_y=top;
	}
	int reach=r*.28;
	struct vk_image *im=artwork(current,2*reach+2);
	struct spot was[3],middle=around(cx,cy,im?reach+1:.288*r);
	memcpy(was,marks,sizeof was);
	for (int k=0;k<3;k++) {
		double a=angle+k*.048;
		marks[k]=around(cx+.939*r*cos(a),cy+.939*r*sin(a),1.25*ui.s+1);
	}
	/* The arm crosses the record once in a song: it is moved when it is a quarter of a pixel behind, and drawn again
	   when something turns under it. */
	int lift=whole || fabs(fraction-played)*.59*r>=.25 || meets(middle,arm);
	for (int k=0;k<3;k++) lift|=meets(marks[k],arm) || meets(was[k],arm);
	if (lift) played=fraction;
	float pivot=cx+VINYL_PIVOT_X*r, base_y=cy+VINYL_PIVOT_Y*r;
	struct vinyl_arm tip=vinyl_arm_at(played);
	float tip_x=cx+tip.x*r,tip_y=cy+tip.y*r;
	float dx=tip_x-pivot,dy=tip_y-base_y;
	float joint=pivot+.86f*dx+.045f*dy,base=base_y+.86f*dy-.045f*dx;
	float head_x=tip_x+.06f*dx,head_y=tip_y+.06f*dy;
	struct spot old=arm;
	if (lift) arm=(struct spot){fmin(fmin(pivot-.115*r,joint-.036*r),head_x-.036*r)-1,base_y-.115*r-1,
	                            pivot+.115*r+2,fmax(base,head_y)+.036*r+2};
	struct vk_clip box={left,top,left+d,top+d},part;
	if (ui.cv->page) {
		double state[2]={angle,played};
		uint64_t look=vk_number(vk_mix(vk_two(r,ui.s),im?cover_number:0),state,sizeof state);
		look=vk_mix(vk_number(look,&glow,sizeof glow),vk_two(C_ACCENT,C_LIGHT));
		if (vk_note(ui.cv,look,box,(struct vk_clip){0},0)) return;
	}
	/* The bare record under all of that. */
	struct spot bare[6]={middle,was[0],was[1],was[2],old,arm};
	int count=lift?6:4;
	if (whole) {
		count=0;
		for (int i=0;vk_next(ui.cv,&i,box,&part);) for (int j=part.y0;j<part.y1;j++)
			memcpy(vk_row(ui.cv,j)+part.x0,pixels+(size_t)(j-top)*d+part.x0-left,(size_t)(part.x1-part.x0)*sizeof *pixels);
	}
	for (int k=im!=NULL;k<count;k++) {                          /* (the cover has all of its own place) */
		struct spot b=bare[k];
		if (b.x0<left) b.x0=left;
		if (b.y0<top) b.y0=top;
		if (b.x1>left+d) b.x1=left+d;
		if (b.y1>top+d) b.y1=top+d;
		if (b.x1>b.x0) for (int j=b.y0;j<b.y1;j++)
			memcpy(vk_row(ui.cv,j)+b.x0,pixels+(size_t)(j-top)*d+b.x0-left,(size_t)(b.x1-b.x0)*sizeof *pixels);
	}
	double c=cos(angle),s=sin(angle);
	if (im) for (int i=0;vk_next(ui.cv,&i,box,&part);) label(im,cx,cy,reach,c,s,pixels+(size_t)(cy-top)*d+cx-left,d,part);
	else for (int k=-4;k<=4;k++) {
		double u=k*r*.031, v=-.16*r,h=(.018+.04*fabs(cos(.8*k)))*r;
		vk_line(ui.cv,cx+c*u-s*(v-h),cy+s*u+c*(v-h),cx+c*u-s*(v+h),cy+s*u+c*(v+h),r*.014,C_TEXT);
	}
	vk_circle(ui.cv,cx-.18*r*s,cy+.18*r*c,.027*r,C_LIGHT);
	vk_circle(ui.cv,cx,cy,.049*r,VK_RGB(0x1a1b20));
	vk_circle(ui.cv,cx,cy,.024*r,VK_RGB(0xc7cbd0));
	for (int k=0;k<3;k++) {
		double a=angle+k*.048;
		vk_circle(ui.cv,cx+.939*r*cos(a),cy+.939*r*sin(a),1.25*ui.s,C_LIGHT);
	}
	if (lift) {
		vk_circle(ui.cv,pivot,base_y,.115*r,C_BORDER);
		vk_circle(ui.cv,pivot,base_y,.081*r,pixels[(size_t)((int)base_y-top)*d+(int)pivot-left]);
		vk_line(ui.cv,pivot,base_y,joint,base,r*.038,VK_RGB(0xa8afb9));
		vk_line(ui.cv,joint,base,head_x,head_y,r*.048,VK_RGB(0xa8afb9));
		vk_line(ui.cv,joint+.35f*(head_x-joint),base+.35f*(head_y-base),
		        head_x,head_y,r*.068,C_LIGHT);
		vk_circle(ui.cv,tip_x,tip_y,.016*r,VK_RGB(0xd8dce1));
	}
	if (whole) return;
	for (int k=0;k<count;k++) changed(bare[k]);
	for (int k=0;k<3;k++) changed(marks[k]);
}

static void draw_vinyl(int x,int y,int radius,int whole)
{
	static double elapsed;
	static long long last;
	int running=playing && active && !audio.stop && !audio.probe && !dragging && position>audio.start;
	if (!whole || !vinyl_clock.ready || last!=vwin_picture_ms())       /* (one step for a picture) */
		elapsed=vinyl_position(&vinyl_clock,seconds(),position,duration,speed*.01,running);
	last=vwin_picture_ms();
	vinyl(x,y,radius,elapsed*VINYL_RADIANS_PER_US/(speed*.01),duration?elapsed/duration:0,whole);
	if (running) vwin_next_frame(ui.win);
}

static void clock_text(int x,int y,int64_t us)
{
	char buf[32];
	long long sec=us/1000000;
	snprintf(buf,sizeof buf,"%lld:%02lld",sec/60,sec%60);
	text(x,y,60,24,buf,12,C_TEXT2,1);
}

#include "music_lyrics.h"
#include "music_tools.h"
#include "music_views.h"

static void incoming(struct vwin *w,int fd,void *data)
{
	(void)w; (void)data;
	char path[PATH_MAX];
	ssize_t n=recv(fd,path,sizeof path,MSG_TRUNC);
	if (n>0 && n<(ssize_t)sizeof path) {
		path[n]=0;
		view(-1);
		if (import_path(path,1)) save();
	}
}

static int instance(const char *home,const char *file)
{
	struct sockaddr_un addr={.sun_family=AF_UNIX};
	if (snprintf(addr.sun_path,sizeof addr.sun_path,"%s/.vmusic.sock",home)>=(int)sizeof addr.sun_path) return -1;
	char lock[160];
	snprintf(lock,sizeof lock,"%s/.vmusic.lock",home);
	int holder=open(lock,O_CREAT|O_CLOEXEC|O_RDWR|O_NOFOLLOW,0600);
	int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
	if (fd<0 || holder<0) return -1;
	if (flock(holder,LOCK_EX|LOCK_NB)) {
		if (file && sendto(fd,file,strlen(file),0,(struct sockaddr *)&addr,sizeof addr)<0) return -1;
		exit(0);
	}
	struct stat st;
	if (!lstat(addr.sun_path,&st) && S_ISSOCK(st.st_mode)) unlink(addr.sun_path);
	if (bind(fd,(struct sockaddr *)&addr,sizeof addr)<0) return -1;
	return fd;
}

int main(int argc,char **argv)
{
	static const struct vwin_ops ops={.timer=sleep_due,.draw=draw,.pointer=pointer,.scroll=scroll,.key=key,.drop=drop,.moving=moving};
	const char *home=getenv("HOME");
	if (!home || !*home) return 1;
	umask(0077);
	int fd=instance(home,argc>1?argv[1]:NULL);
	halted=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
	if (fd<0 || halted<0 || pipe(events) || pipe(work)) return 1;
	struct vwin *w=vwin_create("V-Music","vmusic",1100,680,410,148,&ops,NULL);
	if (!w || vwin_watch_fd(w,events[0],update,NULL) || vwin_watch_fd(w,work[0],read_some,NULL) || vwin_watch_fd(w,fd,incoming,NULL)) return 1;
	vui_init(&ui,w);
	vwin_page(w);
	ui.caret_still=1;
	writable=library_open(&lib,home);
	dirty=!writable;
	srand(time(NULL));
	if (lib.count) read_later(0);
	if (lib.folders) watch_folders();
	own_state(1,argc<=1);
	if (argc>1) { if (import_path(argv[1],1)) save(); }
	else if (current<0 && lib.count) transport(0,0,0);
	vwin_run(w);
	hear();
	own_state(0,1);
	if (active) { halt(); pthread_join(thread,NULL); }
	close_output(0);
	reset_covers();
	if ((dirty || unsaved) && writable) library_save(&lib);
	vwin_destroy(w);
	return 0;
}
