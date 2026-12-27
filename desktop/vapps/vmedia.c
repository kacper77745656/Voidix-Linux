/* V-Media. One document per window. Playback and microphone input use ALSA. */
#define _GNU_SOURCE
#include "vui.h"
#include "vk_page.h"
#include "studio_io.h"
#include "studio_loops.h"
#include "music_audio.h"
#include <fcntl.h>
#include <sys/file.h>
#include <alsa/asoundlib.h>
#include <linux/input-event-codes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <unistd.h>
#include "studio_bank.h"
#include "studio_mp3.h"

static struct vui ui;
static struct session session;
#define src DOC.format              /* (the audio threads have their own copy of the song: frozen) */
#include "studio_undo.h"
static struct song frozen;
static struct arrangement arrangement;
enum { EFFECTS, MIXER, BEATS, ROLL, AUTOMATION, SIMPLE, WAVE, RACK, CURVES };
static int dock_size, resizing, last_hit=-1, last_x,last_y, context_clip=-1;
static int context_range;
static uint32_t last_time;
static char layout_path[4352];
static int bank,collapsed=1,handle, advanced, snap=1, count_in;
static atomic_int metronome;
static int rename_color, pattern_page, drum_pad, advanced_track[TRACKS];
static int resuming, after_play;
static Frame resume_at;
static int saving, save_index;
static int leaving;                              /* "Save" was chosen when closing: the window closes once the project is saved */
static pthread_t save_thread;
static struct song saving_song;
static char saving_path[4608];
static char browser[4096];
static int previewing;
static pthread_t preview_thread;
static atomic_int preview_stop;
static int pitch_base=36, scale_lock, chord, grid_zoom, typing, step_cursor;
static int midi_fd=-1, midi_status, midi_key=-1;
static int print_mode, print_menu;
static const char *print_names[]={"Bounce","CHOW Tape","ToTape6","ToVinyl4"};
static int export_type, autosave=1, dirty, freezing, new_rate=48000, buffer_ms=200;
static atomic_int buffer_frames, cpu_usage;
static long long cpu_start;
static Frame cpu_frames;

static long long thread_time(void)
{
	struct timespec t;
	if (clock_gettime(CLOCK_THREAD_CPUTIME_ID,&t)) return 0;
	return t.tv_sec*1000000000LL+t.tv_nsec;
}
static long long due;
static int recovery_lock=-1, recovering;
static char recovery_dir[4200];
static pthread_t recovery_thread;
static struct song recovery_song;
static struct session recovery_session;
static struct source kept[SOURCES];             /* the recordings in the last full recovery copy: until others come, the */
static int kept_count,kept_next,recovery_from[SOURCES],recovery_edits; /* autosave writes only the edits */
static char recovery[4352], rename_text[48];
static struct playback decoder;
static struct clip clipboard;
static int has_copy, copy_key, copy_audio;       /* the row a copied clip comes from, and whether it is a recording */
static int levels[TRACKS], master_level;
static atomic_int peak_levels[TRACKS];
static const char *hint;
static const char *suffixes[]={".wav",".flac",".mid",".stems",".mp3"};
static const char *snap_names[]={"Free","1/16","1/8","Beat","Bar"};
static const char *kits[]={"Studio","Deep","Bright"};
static char search[64];
static int category,loop_page,loop_drag=-1,loop_x,loop_y,loop_moved;
static Frame loop_at;
static int pad_open, pad_page, choice, hot_clip=-1;
static int stretching=-1, stretch_bit, stretch_end, stretch_first, stretch_width, stretch_x;
static Frame fade;
static int selected, panel=SIMPLE, project, lane0, moving=-1, mode;
static int cut_tool, hover_clip=-1, previous_track;
static int drop_row, refused;                    /* the row a held clip goes to; the one under the pointer cannot take it */
static int row_press=-1, row_drag, row_to;       /* a row held by its name, and where it goes */
static int picked=-1;                            /* the clip the next Delete removes, when no range is selected */
static int zoomed;                               /* the user chose the part in view: edits keep it */
static int panning, press_x, press_y, moved, hot_grip;
static Frame pan_from;
static double pan_rest;
static int menu_x, menu_y;
static int whole_song;
static Frame hover_at;
static Frame shift;
static struct source take;
static atomic_int meter;
static int knob=-1;
static int index_now, last, saved;
static Frame left, right, anchor;
/* What a press on a clip holds. */
enum { BODY, FADE_A, FADE_B, EDGE_A, EDGE_B };
static int dragging;
static char message[512], folder[4096], output[4608], filename[240];
static enum { MAIN, ADD, PICK, SAVE, DISCARD, NUMBER, RENAME, LIBRARY, SETTINGS, EDIT_MENU, PATCHES, SOUNDS, OPTIONS, CONTEXT, SNAP_MENU, GUITAR } page;
static struct dirent **files;
static int count, scroll_y;

static enum { IDLE, PLAY, WRITE, RECORD, IMPORT, LOOP_SAVE, LOOP_LOAD, BOUNCE } job;
static int done[2], result;
static pthread_t worker;
static atomic_int cancel;
static int quality,formants,clip_bpm,timing_preview;
static int cancelled(void) { return cancel; }
static struct cut snapshot;
#define FX DOC.fx
static struct render audio;
static atomic_int live[PARAMS],loop;
static int numeric,minimum,maximum;
static char value_text[24],value_title[128];
static int tab, adjusting=-1, bypass;
static Frame played;
static const char *instruments[]={"Audio","Beat creator","Piano","Bass","Organ","Synth","Bells","Pluck","Pad","Reed"};

static struct effects effective(void)
{
	struct effects fx=bypass?DEFAULT_FX:FX;
	for (int i=0;i<PARAMS;i++)
		if (fx.disabled&(1<<(i>=ADVANCED?2:i/4))) fx.v[i]=DEFAULT_FX.v[i];
	return fx;
}

static Frame output_length(void)
{
	struct effects fx=effective();
	Frame len=duration(DOC.length,fx.v[SPEED]);
	return len+(fx.tail && (fx.v[WET] || fx.v[ECHO])?2*src.rate:0);
}

static void update_fx(struct effects *fx)
{
	for (int i=GAIN;i<PARAMS;i++) fx->v[i]=live[i];
}

static void publish_fx(void)
{
	struct effects fx=effective();
	for (int i=GAIN;i<PARAMS;i++) live[i]=fx.v[i];
}

static Frame from, to;
static _Atomic Frame position;
static atomic_int pending;
static Frame notified;
/* Publish mixer and sequencer changes at block boundaries. Audio never reads UI history. */
static pthread_mutex_t mix_lock=PTHREAD_MUTEX_INITIALIZER;
static struct song pending_mix;
static int mix_news;                             /* pending_mix changed since it was read */
static void read_mix(struct song *s)
{
	pthread_mutex_lock(&mix_lock);
	if (mix_news) *s=pending_mix;
	mix_news=0;
	arrangement.click=metronome;
	pthread_mutex_unlock(&mix_lock);
}

static void send_mix(void)
{
	pthread_mutex_lock(&mix_lock);
	pending_mix=DOC;
	mix_news=1;
	pthread_mutex_unlock(&mix_lock);
}

static void refresh(void)
{
	if (job==PLAY) send_mix();
	vwin_redraw(ui.win);
}

#include "studio_wave.h"

static int listen_pcm(void *ctx, const unsigned char *buf, int n)
{
	int32_t samples[2048];
	int count=n*frozen.format.channels;
	if (frozen.format.bits==16) for (int i=0;i<count;i++) samples[i]=(int32_t)((uint32_t)(buf[2*i]|buf[2*i+1]<<8)<<16);
	else for (int i=0;i<count;i++,buf+=frozen.format.bits/8) samples[i]=sample32(buf,frozen.format.bits);
	int most=0,least=0;
	for (int i=0;i<count;i++) { most=samples[i]>most?samples[i]:most; least=samples[i]<least?samples[i]:least; }
	int value=(int)round(100*fmax(most,-(double)least)/2147483648.),old=meter;
	while (old<value && !atomic_compare_exchange_weak(&meter,&old,value)) {}
	for (int pos=0; pos<n;) {
		if (cancel) return 0;
		snd_pcm_sframes_t k = snd_pcm_writei(ctx,samples+pos*frozen.format.channels,n-pos);
		if (k<=0) return 0;
		pos += k;
	}
	if (job==RECORD) return 1;
	/* Coalesce progress from completed audio writes. No playback timer. */
	played+=n;
	Frame sent=from+(Frame)((long double)played*audio.fx.v[SPEED]/100);
	if (sent>to) sent=to;
	position=sent;
	if (sent-notified>=frozen.format.rate/12) {
		long long now=thread_time();
		if (played>cpu_frames) cpu_usage=(int)lround((now-cpu_start)*1e-7*frozen.format.rate/(played-cpu_frames));
		cpu_start=now; cpu_frames=played;
		notified=sent;
		if (!atomic_exchange(&pending,1)) {
			ssize_t written=write(done[1],"+",1);
			if (written!=1) return 0;
		}
	}
	return 1;
}

static void stop_preview(void);
/* A recording stays open as long as the song, a step of its history or the clipboard has it. Undo and redo find it again
   in its place. */
static void sweep(void)
{
	if (job!=IDLE || saving) return;                /* (an audio thread may still read it: later) */
	uint64_t used[(SOURCES+63)/64]={0};
	if (has_copy && copy_audio) used[clipboard.source/64]|=1ull<<clipboard.source%64;
	needs(&DOC,used);
	for (int h=0;h<=last;h++) for (unsigned k=0;h!=index_now && k<sizeof used/sizeof *used;k++) used[k]|=undo_steps[h].sources[k];
	for (int i=0;i<SOURCES;i++) if (session.sources[i].fd>=0 && !(used[i/64]>>i%64&1)) {
		stop_preview();
		forget_wave(session.sources+i);
		release_source(&session,i);
	}
}

static int checkpoint(void)
{
	message[0]=0;
	dirty=1;
	if (index_now==STEPS_BACK) {
		step_drop(undo_steps);
		memmove(undo_steps,undo_steps+1,STEPS_BACK*sizeof *undo_steps);
		memset(undo_steps+STEPS_BACK,0,sizeof *undo_steps);
		index_now--; if (saved>=0) saved--;
	}
	if (saved>index_now) saved=-1;
	step_keep(index_now);
	while (last>index_now) step_drop(undo_steps+last--);
	last=++index_now;
	sweep();
	return 1;
}

/* A file without a name, gone when it is closed. On the disk: /tmp is memory, and a five-minute import is 115 MB. */
static int temp_file(void)
{
	const char *home=getenv("HOME")?getenv("HOME"):"/home/app";
	int fd=open(home,O_TMPFILE|O_RDWR|O_CLOEXEC,0600);
	if (fd>=0) return fd;
	char path[]="/tmp/vmedia-XXXXXX";
	fd=mkostemp(path,O_CLOEXEC);
	if (fd>=0) unlink(path);
	return fd;
}

static int temp_audio(struct source *t,int rate,int bits)
{
	*t=(struct source){.fd=temp_file(),.rate=rate,.channels=2,.bits=bits,.stride=bits/4};
	return t->fd>=0;
}

static void track_level(int id,int peak)
{
	int previous=peak_levels[id];
	while (peak>previous && !atomic_compare_exchange_weak(&peak_levels[id],&previous,peak)) {}
}

static int lead_in(int rate)
{
	if (!count_in) return 1;
	snd_pcm_t *pcm;
	if (snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)<0) return 0;
	int ok=snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,rate,1,60000)>=0;
	int beats=bar_beats(&frozen), bpm=frozen.bpm?frozen.bpm:120;
	Frame end=beat_frame(rate,bpm,4*beats);
	for (Frame p=0;ok && p<end && !cancel;) {
		int32_t buf[2048];
		int n=end-p>1024?1024:end-p;
		for (int i=0;i<n;i++) buf[2*i]=buf[2*i+1]=click_sample(p+i,rate,bpm,beats)*2147483647.;
		int sent=snd_pcm_writei(pcm,buf,n);
		if (sent<=0) ok=0;
		else p+=sent;
	}
	if (ok && !cancel) ok=snd_pcm_drain(pcm)>=0;
	else snd_pcm_drop(pcm);
	snd_pcm_close(pcm);
	return ok && !cancel;
}

static void *backing(void *unused)
{
	(void)unused;
	snd_pcm_t *pcm;
	if (!snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)) {
		if (!snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,
		                        frozen.format.channels,frozen.format.rate,1,80000)) {
			struct arrangement a={&session,&frozen,from,frozen.length,NULL,track_level,metronome};
			if (arrange_stream(&a,listen_pcm,pcm) && !cancel) snd_pcm_drain(pcm);
			else snd_pcm_drop(pcm);
		}
		snd_pcm_close(pcm);
	}
	return NULL;
}

#include "guitar_live.h"

static int capture(void)
{
	snd_pcm_t *pcm;
	if (!lead_in(frozen.tracks?frozen.format.rate:48000)) return 0;
	if (snd_pcm_open(&pcm,"default",SND_PCM_STREAM_CAPTURE,0)<0) return 0;
	int rate=frozen.tracks?frozen.format.rate:48000;
	int ok=snd_pcm_set_params(pcm,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,rate,1,80000)>=0 &&
	       temp_audio(&take,rate,16);
	pthread_t player;
	int playing=ok && frozen.tracks && from<frozen.length && !pthread_create(&player,NULL,backing,NULL);
	while (ok && !cancel) {
		int16_t buf[2048];
		snd_pcm_sframes_t n=snd_pcm_readi(pcm,buf,1024);
		if (n<=0 || write(take.fd,buf,n*4)!=n*4) break;
		take.frames+=n;
		position=from+take.frames;
		if (position-notified>=rate/12 && !atomic_exchange(&pending,1)) {
			notified=position;
			if (write(done[1],"+",1)!=1) break;
		}
	}
	snd_pcm_close(pcm);
	if (playing) {
		int stopped=atomic_exchange(&cancel,1);
		pthread_join(player,NULL);
		if (!stopped) cancel=0;
	}
	if (ok && take.frames && !fstat(take.fd,&take.original)) return 1;
	if (ok) close(take.fd);
	return 0;
}

/* Files puts a copy into Downloads for us, because this sandbox does not see the other folders (vwin.h). The recordings are read
   from the open file or from our own, and a saved project has them in it: nobody needs the copy after that. */
static int handed(const char *path)
{
	size_t n=strlen(folder);
	return !strncmp(path,folder,n) && path[n]=='/' && !strncmp(path+n+1,VWIN_HANDED,sizeof VWIN_HANDED-1) && !strchr(path+n+1,'/');
}

static void forget_copy(const char *path) { if (handed(path)) unlink(path); }

static const char *file_title(const char *path)
{
	const char *base=strrchr(path,'/');
	if (base && handed(path)) base+=sizeof VWIN_HANDED-1;
	return base?base+1:path;
}

static void fit(void);
static const char *track_name(int id);
static void insert(struct source t,const char *title,Frame at,int instrument)
{
	int place=0;
	if (!instrument) while (place<SOURCES && session.sources[place].fd>=0) place++;
	if (DOC.tracks>=TRACKS || DOC.n>=CLIPS || t.frames<1 || t.frames>MAX_FRAMES-at || place==SOURCES ||
	    (DOC.tracks && src.rate!=t.rate)) {
		if (t.fd>=0) close(t.fd);
		strcpy(message,"Use the same sample rate and up to eight tracks or 128 clips.");
		refresh(); return;
	}
	if (DOC.tracks || index_now || job==RECORD) checkpoint();
	else if (instrument) { saved=-1; dirty=1; }
	if (!DOC.tracks) {
		FX=DEFAULT_FX;
		if (!DOC.bpm) DOC.bpm=120;
		src=(struct source){.fd=-1,.rate=t.rate,.channels=t.channels,.bits=t.bits,.stride=t.stride};
	}
	selected=DOC.tracks;
	if (!instrument) {
		session.sources[place]=t;
		snprintf(session.names[place],256,"%s",title);
	}
	add_track(&DOC,place,t.frames,at);
	DOC.sequence[selected]=(struct sequence){.instrument=instrument,.octave=1};
	pad_open=bank=mode=collapsed=pattern_page=advanced=advanced_track[selected]=0;
	if (instrument) {
		DOC.clips[DOC.n-1].pattern=1;
		pitch_base=instrument==BASS_TRACK?12:36;
	}
	panel=advanced && instrument?(instrument==BEAT_TRACK?BEATS:ROLL):SIMPLE;
	DOC.a=DOC.b=at;
	page=MAIN;
	if (at<left || at>=right) zoomed=0;
	fit();
	if (!instrument) picked=DOC.n-1;
}

static void add_instrument(int instrument,int preset)
{
	int rate=DOC.tracks?src.rate:new_rate, bpm=DOC.bpm?DOC.bpm:120;
	Frame at=DOC.a, frames=beat_frame(rate,bpm,bar_beats(&DOC)*4);
	if (DOC.tracks>=TRACKS || DOC.n>=CLIPS || !frames || at>MAX_FRAMES-frames) return;
	struct source t={.fd=-1,.rate=rate,.bits=DOC.tracks?src.bits:24,
	                 .channels=DOC.tracks?src.channels:2,.frames=frames};
	t.stride=t.bits/8*t.channels;
	insert(t,instruments[instrument],at,instrument);
	if (preset>=0) {
		seed_loop(&DOC.sequence[selected],preset);
		snprintf(DOC.title[selected],48,"%s",library[preset].name);
		refresh();
	}
	DOC.b=at+frames;
}

static struct sequence audition;
static int audition_bpm,audition_beats;
static uint64_t audition_mask;
static void *preview_sound(void *unused)
{
	(void)unused;
	snd_pcm_t *pcm;
	if (snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)<0) goto failed;
	int ok=snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,48000,1,50000)>=0;
	int step=720000/audition_bpm;
	int steps=audition.length[0]?audition.length[0]:audition_beats*4;
	int length=audition_mask?10800:step*steps;
	for (int p=0;ok && p<length && !preview_stop;) {
		int32_t samples[1024];
		int n=length-p>512?512:length-p;
		for (int i=0;i<n;i++) {
			int frame=p+i;
			double t=frame/48000.;
			double value=audition_mask?voice(&session,audition_mask,t,0.225-t,frame,&audition,48000):
				step_sound(&session,&audition,frame/step,steps,(frame%step)/(double)step,audition_bpm,frame,48000);
			samples[i*2]=samples[i*2+1]=fmin(1,fmax(-1,value))*2147483647.;
		}
		int sent=snd_pcm_writei(pcm,samples,n);
		if (sent<=0) ok=0;
		else p+=sent;
	}
	if (ok && !preview_stop) snd_pcm_drain(pcm);
	else snd_pcm_drop(pcm);
	snd_pcm_close(pcm);
	if (ok || preview_stop) return NULL;
failed:
	return (void *)1;
}

/* Hold the directory lock across atomic replacement. Other windows skip
   active documents, including windows which have not saved a first copy. */
static int lock_recovery(void)
{
	int fd=open(recovery_dir,O_DIRECTORY|O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
	if (fd<0) return 0;
	if (flock(fd,LOCK_EX|LOCK_NB)) { close(fd); return 0; }
	recovery_lock=fd;
	snprintf(recovery,sizeof recovery,"%s/song.vmedia",recovery_dir);
	return 1;
}

static void *write_recovery(void *unused)
{
	(void)unused;
	char temp[4400],edits[4400];
	snprintf(temp,sizeof temp,"%s.partial",recovery);
	snprintf(edits,sizeof edits,"%s/edits.vmedia",recovery_dir);
	unlink(temp);                                   /* (of a window that was interrupted while it wrote one) */
	int ok;
	if (recovery_edits) ok=edits_save(temp,&recovery_session,&recovery_song,recovery_from) && !rename(temp,edits);
	else {
		ok=project_save(temp,&recovery_session,&recovery_song)==1;
		if (ok) unlink(edits);                  /* (they belong to the copy that is replaced now) */
		ok=ok && !rename(temp,recovery);
	}
	if (!ok) unlink(temp);
	for (int i=0;i<SOURCES;i++)
		if (recovery_session.sources[i].fd>=0) close(recovery_session.sources[i].fd);
	while (write(done[1],ok?"r":"f",1)<0 && errno==EINTR) {}
	return NULL;
}

static void recovery_timer(struct vwin *w)
{
	if (!due || vwin_now_ms()<due) { if (due) vwin_wake_sooner(w,due); return; }
	due=0;
	if (!autosave || !dirty || !DOC.tracks || recovering) return;
	if (recovery_lock<0) {
		snprintf(recovery_dir,sizeof recovery_dir,"%s/.vmedia-recovery-XXXXXX",getenv("HOME")?getenv("HOME"):"/home/app");
		if (!mkdtemp(recovery_dir) || !lock_recovery()) goto failed;
	}
	recovery_song=DOC;
	recovery_session=session;
	int list[SOURCES],n=project_list(&session,&DOC,list),i=0;
	recovery_edits=kept_count>0;
	for (int k=0;k<n && recovery_edits;k++) {
		if (list[k]<0) continue;
		int j=0;
		while (j<kept_count && !(kept[j].original.st_ino && same_wave(kept+j,session.sources+list[k]))) j++;
		if (j<kept_count) recovery_from[list[k]]=j;
		else recovery_edits=0;
	}
	if (!recovery_edits) {
		kept_count=0;                           /* (until the copy is there) */
		for (int k=0;k<n;k++) kept[k]=list[k]<0?(struct source){.fd=-1}:session.sources[list[k]];
		kept_next=n;
	}
	for (;i<SOURCES;i++) {
		int fd=session.sources[i].fd;
		if (fd>=0 && (recovery_session.sources[i].fd=dup(fd))<0) break;
	}
	if (i==SOURCES && !pthread_create(&recovery_thread,NULL,write_recovery,NULL)) {
		recovering=1; dirty=0; return;
	}
	while (i--) if (recovery_session.sources[i].fd>=0) close(recovery_session.sources[i].fd);
failed:
	autosave=0; strcpy(message,"Recovery unavailable. Save your project manually."); refresh();
}

#ifdef VMEDIA_PRINT
#include <sys/wait.h>
#include <spawn.h>
static int print_effect(struct source *t)
{
	char helper[4096];
#ifdef VMEDIA_SYSTEM
	if (!print_path[0]) return 0;
	strcpy(helper,print_path);
#else
	ssize_t len=readlink("/proc/self/exe",helper,sizeof helper-40);
	if (len<0 || len>=(int)sizeof helper-40) return 0;
	helper[len]=0;
	strcpy(strrchr(helper,'/')+1,"../../audio/vmedia-print");
#endif
	char mode[12],rate[12],bits[12],nc[12],frames[32];
	snprintf(mode,sizeof mode,"%d",print_mode);
	snprintf(rate,sizeof rate,"%d",t->rate);
	snprintf(bits,sizeof bits,"%d",t->bits);
	snprintf(nc,sizeof nc,"%d",t->channels);
	snprintf(frames,sizeof frames,"%lld",(long long)t->frames);
	char *args[]={helper,mode,rate,bits,nc,frames,NULL};
	int output_fd=temp_file();
	if (output_fd<0) return 0;
	pid_t child;
	posix_spawn_file_actions_t actions;
	if (posix_spawn_file_actions_init(&actions)) { close(output_fd); return 0; }
	int ok=lseek(t->fd,0,SEEK_SET)==0 &&
	       !posix_spawn_file_actions_adddup2(&actions,t->fd,STDIN_FILENO) &&
	       !posix_spawn_file_actions_adddup2(&actions,output_fd,STDOUT_FILENO) &&
	       !posix_spawn_file_actions_addclosefrom_np(&actions,3) &&
	       !posix_spawn(&child,helper,&actions,NULL,args,environ);
	posix_spawn_file_actions_destroy(&actions);
	if (ok) {
		int status;
		pid_t result;
		do result=waitpid(child,&status,0); while (result<0 && errno==EINTR);
		ok=result==child && WIFEXITED(status) && !WEXITSTATUS(status) &&
		   !fstat(output_fd,&t->original) && t->original.st_size==t->stride*t->frames;
	}
	if (!ok) { close(output_fd); return 0; }
	close(t->fd); t->fd=output_fd;
	return 1;
}
#endif

static int bounce_pcm(void *ctx,const unsigned char *buf,int frames)
{
	struct source *t=ctx;
	int bytes=frames*t->stride;
	return !cancel && write(t->fd,buf,bytes)==bytes;
}

static int write_stems(void)
{
	if (mkdir(output,0700)) return errno==EEXIST?-1:0;
	int made=0;
	char path[4700];
	struct render stem=audio;
	stem.fx=DEFAULT_FX;
	frozen.master=0;
	for (int i=0;i<frozen.tracks;i++) {
		for (int j=0;j<=TRACKS;j++) {
			frozen.mixer[j].mute=j!=i;
			frozen.mixer[j].solo=j==i;
		}
		snprintf(path,sizeof path,"%s/%02d.wav",output,i+1);
		if (cancel || save_mix(&stem,path)!=1) break;
		made++;
	}
	if (made==frozen.tracks) return 1;
	while (made) {
		snprintf(path,sizeof path,"%s/%02d.wav",output,made--);
		unlink(path);
	}
	rmdir(output);
	return 0;
}

static struct song phrase_song;
static struct session phrase_data;
static char phrase_path[4608];
static void add_phrase(const char *path);

static int render_phrase(void)
{
	struct source input=phrase_data.sources[phrase_song.clips[0].source];
	struct cut range={.length=input.frames,.n=1,.parts={{0,input.frames}}};
	struct render r={&input,&range,0,input.frames,DEFAULT_FX};
	r.quality=audio.quality; r.formants=audio.formants; r.cancelled=cancelled;
	r.tempo_ratio=(double)frozen.bpm/phrase_song.bpm;
	r.destination_rate=frozen.tracks?frozen.format.rate:input.rate;
	int delta=frozen.tonic-phrase_song.tonic;
	r.fx.v[PITCH]=delta>6?delta-12:delta< -6?delta+12:delta;
	take=input; take.offset=0; take.rate=r.destination_rate; take.fd=temp_file();
	if (take.fd<0) return 0;
	if (!process_audio(&r,bounce_pcm,&take) || fstat(take.fd,&take.original)) return 0;
	take.frames=take.original.st_size/take.stride;
	return take.frames>0 && take.frames<=MAX_FRAMES-from;
}

static void *run(void *unused)
{
	(void)unused;
	result=0;
	if (job==LOOP_SAVE) result=project_save(phrase_path,&phrase_data,&phrase_song)==1;
	else if (job==LOOP_LOAD) result=render_phrase();
	else if (job==IMPORT) {
		music_play(&decoder);
		result=!decoder.error && !fstat(take.fd,&take.original);
	} else if (job==BOUNCE) {
		take=frozen.format;
		take.fd=temp_file();
		if (take.fd>=0) {
			take.frames=to-from; take.offset=0;
			if (clip_bpm) {
				struct render r=audio;
				r.fx=DEFAULT_FX;
				r.fx.v[PITCH]=frozen.fx.v[PITCH];
				r.fx.v[FINE]=frozen.fx.v[FINE];
				r.tempo_ratio=(double)frozen.bpm/clip_bpm;
				r.destination_rate=frozen.format.rate;
				r.quality=1;
				take.frames=llround((to-from)/r.tempo_ratio);
				result=take.frames>0 && take.frames<=MAX_FRAMES-from && process_audio(&r,bounce_pcm,&take);
			} else result=arrange_stream(&arrangement,bounce_pcm,&take);
			if (result) result=!fstat(take.fd,&take.original);
#ifdef VMEDIA_PRINT
			if (result && print_mode) result=print_effect(&take);
#endif
		}
	}
	else if (job==WRITE) {
		if (project) result=project_save(output,&session,&frozen);
		else if (export_type==1) result=write_flac(output,&audio);
		else if (export_type==2) result=write_midi(output,&frozen,frozen.format.rate);
		else if (export_type==3) result=write_stems();
#ifdef VMEDIA_LAME
		else if (export_type==4) result=write_mp3(output,&audio);
#endif
		else result=save_mix(&audio,output);
	}
	else if (job==RECORD) result=guitar_active?guitar_stream():capture();
	else {
		snd_pcm_t *pcm;
		if (!snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)) {
			if (!snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,
			                        frozen.format.channels,frozen.format.rate,1,buffer_ms*1000)) {
				snd_pcm_uframes_t frames,period;
				buffer_frames=snd_pcm_get_params(pcm,&frames,&period)?0:frames;
				do {
					cpu_start=thread_time(); cpu_frames=0;
					played=0; notified=position=from;
					result=process_audio(&audio,listen_pcm,pcm);
				} while (result && loop && !cancel);
			}
			if (!result || cancel) snd_pcm_drop(pcm);
			else result=snd_pcm_drain(pcm)>=0;
			snd_pcm_close(pcm);
		}
	}
	while (write(done[1],"!",1)<0 && errno==EINTR) {}
	return NULL;
}

static void start(int task,Frame a,Frame b);
static void follow(void);
static void edit_track(int duplicate);
static void picker(void);
static void record(void);
static void *save_background(void *unused)
{
	(void)unused;
	int ok=project_save(saving_path,&session,&saving_song);
	char event=ok==1?'s':'e';
	while (write(done[1],&event,1)<0 && errno==EINTR) {}
	return NULL;
}

static void finished(struct vwin *w, int fd, void *ud)
{
	(void)ud;
	char byte;
	if (read(fd,&byte,1)!=1) return;
	if (byte=='r' || byte=='f') {
		pthread_join(recovery_thread,NULL); recovering=0;
		if (!recovery_edits) kept_count=byte=='r'?kept_next:0;
		if (byte=='f') { autosave=0; dirty=1; strcpy(message,"Recovery failed. Check free space."); }
		refresh(); return;
	}
	if (byte=='s' || byte=='e') {
		pthread_join(save_thread,NULL);
		saving=0;
		if (byte=='s') { saved=save_index; strcpy(message,"Saved project in Downloads."); if (leaving) vwin_quit(w); }
		else strcpy(message,"Could not save project. Check the name and free space.");
		leaving=0;
		refresh(); return;
	}
	if (byte=='w' || byte=='W') {
		if (byte=='W') wave_finished();
		wave_told=0;
		vwin_redraw(w); return;
	}
	if (byte=='+') {
		pending=0;
		for (int i=0;i<TRACKS;i++) levels[i]=atomic_exchange(&peak_levels[i],0);
		master_level=atomic_exchange(&meter,0);
		if (job==PLAY) follow();
		vwin_redraw_moving(w); return;
	}
	pthread_join(worker,NULL);
	if (job==LOOP_SAVE) {
		if (result) { add_phrase(phrase_path); strcpy(message,"Saved audio clip in Loops."); }
		else strcpy(message,"Could not save this audio loop.");
	} else if (job==LOOP_LOAD) {
		release_sources(&phrase_data);
		if (result) {
			int first=!DOC.tracks;
			insert(take,phrase_song.title[0],from,AUDIO_TRACK);
			if (first) { saved=-1; dirty=1; }
			strcpy(DOC.clips[DOC.n-1].title,phrase_song.title[0]);
		} else {
			if (take.fd>=0) close(take.fd);
			strcpy(message,"Could not stretch the audio loop.");
		}
	} else if (job==IMPORT) {
		if (result) {
			take.channels=decoder.channels;
			take.stride=take.channels*4;
			take.rate=decoder.output_rate;
			take.frames=decoder.frames;
			insert(take,file_title(decoder.path),from,AUDIO_TRACK);
		} else {
			close(take.fd);
			strcpy(message,"Could not decode the recording.");
		}
		forget_copy(decoder.path);
	} else if (job==BOUNCE) {
		if (result) {
			int original=selected;
			insert(take,clip_bpm?"BPM match":freezing?"Frozen audio":print_names[print_mode],from,AUDIO_TRACK);
			if (freezing) {
				DOC.mixer[selected].frozen_from=original+1;
				DOC.mixer[selected].solo=DOC.mixer[original].solo;
				DOC.mixer[original].solo=0;
				DOC.mixer[original].mute=1;
				snprintf(DOC.title[selected],48,"Frozen %.39s",track_name(original));
				strcpy(message,"Original muted. Right-click the frozen track to thaw.");
			} else {
				DOC.mixer[selected].mute=1;
				strcpy(message,"Bounce added muted. Solo it and unmute to compare.");
			}
		} else {
			if (take.fd>=0) close(take.fd);
			strcpy(message,"Bounce failed. Check the source and free space.");
		}
		clip_bpm=0;
	} else if (job==RECORD) {
		if (guitar_active) {
			guitar_active=0;
			if (result) insert(take,"Guitar",from,AUDIO_TRACK);
			if (guitar_error) {
				const char *why=guitar_error==1?"Check Mustang USB, mic switch and other recordings.":
				                guitar_error==2?"Check audio output.":"Check free space.";
				snprintf(message,sizeof message,"%s%s",result?"Take kept. ":"",why);
			}
		} else if (result) {
			insert(take,"Voice recording",from,AUDIO_TRACK);
			if (!cancel) strcpy(message,"Input ended. Captured audio kept.");
		} else strcpy(message,"No audio. Check the system microphone switch and input device.");
	} else if (job==WRITE) {
		if (result==1) {
			if (project) saved=index_now;
			page=MAIN;
			if (project && leaving) vwin_quit(w);
			snprintf(message,sizeof message,"Saved to Downloads / %s",filename);
		} else strcpy(message,result<0?"Name already used. Choose another name.":"Export failed. Check the source and free space.");
	} else if (!result && !cancel) strcpy(message,"Preview failed. Check the file and audio output.");
	/* The song got longer while it played to its end: the new part follows. */
	if (job==PLAY && result && !cancel && whole_song && DOC.length>to) { resuming=1; resume_at=to; }
	job=IDLE;
	sweep();
	master_level=meter=0;
	for (int i=0;i<TRACKS;i++) levels[i]=peak_levels[i]=0;
	if (after_play) resuming=0;
	if (after_play==1) picker();
	if (after_play==2) record();
	after_play=0;
	if (resuming) {
		resuming=0;
		start(PLAY,resume_at<DOC.length?resume_at:0,DOC.length);
	}
	refresh();
}

static void start(int task, Frame a, Frame b)
{
	if (job!=IDLE || ((task==PLAY || task==BOUNCE) && b<=a)) return;
	if ((task==PLAY || task==BOUNCE || task==RECORD || (task==WRITE && !project && export_type!=2)) &&
	    !resolve_patches(&DOC)) {
		strcpy(message,"Missing library sounds. Choose replacements before rendering."); refresh(); return;
	}
	if (task==RECORD || task==PLAY) stop_preview();
	message[0]=0;
	frozen=DOC;
	if (task==BOUNCE) {
		if (context_clip>=0) { frozen.clips[0]=DOC.clips[context_clip]; frozen.n=1; }
		for (int i=0;i<=TRACKS;i++) {
			frozen.mixer[i].solo=i==selected;
			frozen.mixer[i].mute=i!=selected;
		}
		frozen.master=0;
	}
	snapshot=(struct cut){.length=DOC.length};
	arrangement=(struct arrangement){&session,&frozen,a,b,task==PLAY?read_mix:NULL,task==PLAY?track_level:NULL,task==PLAY && metronome};
	send_mix();
	publish_fx();
	audio=(struct render){&frozen.format,&snapshot,a,b,effective(),
	                       task==PLAY && !bypass?update_fx:NULL,arrange_double,&arrangement};
	audio.floating=1;
	audio.quality=quality; audio.formants=formants; audio.cancelled=cancelled;
	from=a; to=b;
	whole_song=task==PLAY && b==DOC.length;
	position=notified=a;
	cancel=0;
	job=task;
	if (pthread_create(&worker,NULL,run,NULL)) {
		job=IDLE;
		if (task==LOOP_LOAD) release_sources(&phrase_data);
		strcpy(message,"Could not start audio work.");
	}
	refresh();
}

static void stop_preview(void)
{
	if (!previewing) return;
	preview_stop=1;
	pthread_join(preview_thread,NULL);
	previewing=0;
}

static void audition_at(const struct sequence *q,uint64_t mask,int bpm)
{
	if (job!=IDLE && job!=PLAY) return;
	stop_preview();
	audition=*q;
	audition_bpm=bpm; audition_beats=bar_beats(&DOC);
	audition_mask=mask;
	preview_stop=0;
	previewing=!pthread_create(&preview_thread,NULL,preview_sound,NULL);
}

static void audition_note(const struct sequence *q,uint64_t mask)
{
	audition_at(q,mask,DOC.bpm?DOC.bpm:120);
}

/* The song, and at least four bars when it has an instrument or nothing yet. */
static Frame content(void)
{
	if (!DOC.tracks) return 1;
	Frame all=DOC.length,four=beat_frame(src.rate,DOC.bpm,bar_beats(&DOC)*16);
	int bars=!all;
	for (int i=0;i<DOC.tracks;i++) bars|=DOC.sequence[i].instrument;
	return bars && all<four?four:all;
}

static int view_width(void);
/* Show the frames from a on. At most twice the song (room to drag clips to), at least a few pixels for each frame. */
static void show(Frame a,Frame span)
{
	Frame all=content(),limit=2*all,least=view_width()/(8*ui.s);
	if (least<64) least=64;
	if (least>all) least=all;
	if (span<least) span=least;
	if (span>limit) span=limit;
	if (a>limit-span) a=limit-span;
	if (a<0) a=0;
	left=a; right=a+span;
	zoomed=a || span!=all;
	vwin_redraw(ui.win);
}

/* Zoom around the frame `at`, which stays where it is. factor<1: closer. */
static void zoom(double factor,Frame at)
{
	Frame span=right-left,next=llround(span*factor);
	if (next==span) next+=factor<1?-1:1;
	Frame all=content();
	/* Out to the whole song stops there first. */
	if (zoomed && span<all && next>=all) { show(0,all); return; }
	show(at-llround((long double)(at-left)*next/span),next);
}

static void pan(double pixels)
{
	double frames=pixels*(right-left)/view_width()+pan_rest;
	Frame n=(Frame)frames;
	pan_rest=frames-n;
	if (n) show(left+n,right-left);
}

static void reveal(Frame p)
{
	if (zoomed && (p<left || p>=right)) show(p-(right-left)/8,right-left);
}

/* The view turns its page when the playhead leaves it. Someone who scrolled away stays there. */
static void follow(void)
{
	static Frame before;
	Frame p=position;
	if (zoomed && !dragging && !panning && page==MAIN && before>=left && before<right && (p<left || p>=right)) {
		show(p-(right-left)/16,right-left);
	}
	before=p;
}

/* After an edit: the controls follow the selected track, the view stays if it was chosen. */
static void fit(void)
{
	if (selected>=DOC.tracks) selected=DOC.tracks?DOC.tracks-1:0;
	if (advanced!=advanced_track[selected]) {
		advanced=advanced_track[selected];
		panel=advanced?MIXER:SIMPLE;
	}
	int instrument=DOC.sequence[selected].instrument;
	if (instrument) { mode=0; if (panel==WAVE) panel=SIMPLE; }
	if (!mode && (panel==BEATS || panel==ROLL))
		panel=instrument==BEAT_TRACK?2:instrument?3:1;
	if (!zoomed || right<=left) { left=0; right=content(); zoomed=0; }
	else show(left,right-left);
	dragging=0; moving=picked=-1;
	hot_clip=hover_clip=-1; hot_grip=BODY;
	message[0]=0;
	refresh();
}

/* The playhead while the song plays, else the cursor. */
static Frame here(void) { return job==PLAY?position:DOC.a; }

static int track_clips(const struct song *s,int track)
{
	int n=0;
	for (int i=0;i<s->n;i++) n+=s->clips[i].track==track;
	return n;
}

/* What the window keeps for each row goes with it when rows move, come or go. `before`: the step before that. */
static void follow_rows(const struct step *before)
{
	int old[TRACKS],key=before->key[selected];
	memcpy(old,advanced_track,sizeof old);
	for (int i=0;i<TRACKS;i++) {
		advanced_track[i]=0;
		for (int j=0;i<DOC.tracks && j<before->tracks;j++) if (before->key[j]==DOC.key[i]) advanced_track[i]=old[j];
		if (i<DOC.tracks && DOC.key[i]==key) selected=i;
	}
}

static void shift_row(int row,int to)
{
	struct song next=DOC;
	if (!move_row(&next,row,to)) return;
	checkpoint();
	DOC=next;
	follow_rows(undo_steps+index_now-1);
	fit();
}

/* A recording leaves its row for one of its own, right below. */
static void new_row(int j)
{
	struct clip c=DOC.clips[j];
	if (DOC.tracks>=TRACKS) return;
	checkpoint();
	int row=add_row(&DOC,c.source);
	DOC.clips[j].track=row;
	memcpy(DOC.title[row],c.title,sizeof c.title);
	move_row(&DOC,row,c.track+1);
	follow_rows(undo_steps+index_now-1);
	selected=c.track+1;
	fit();
	picked=j;
}

static void remove_track(int id)
{
	selected=id;
	edit_track(0);
	if (!DOC.tracks && job==PLAY) cancel=1;
	strcpy(message,"Track removed. Ctrl Z brings it back.");
	refresh();
}

static void remove_clip(int j)
{
	int id=DOC.clips[j].track;
	if (!DOC.sequence[id].instrument && track_clips(&DOC,id)==1) { remove_track(id); return; }
	checkpoint();
	memmove(DOC.clips+j,DOC.clips+j+1,(--DOC.n-j)*sizeof *DOC.clips);
	DOC.b=DOC.a;
	extent(&DOC); fit();
}

static void edit(int op,Frame amount)
{
	struct song next=DOC;
	if (!arrange(&next,selected,op,amount)) {
		strcpy(message,op==CROSSFADE?"Split a clip first. Crossfade uses the nearest join.":
		               op==REMOVE || op==CLEAR?"Click a clip or drag a range on the ruler first.":"Check the selection and clip limits.");
		refresh(); return;
	}
	if ((op==REMOVE || op==CLEAR) && !DOC.sequence[selected].instrument && !track_clips(&next,selected)) {
		remove_track(selected); return;
	}
	checkpoint();
	DOC=next;
	if (op==DUPLICATE) merge_repeats(&DOC,selected,src.rate);
	fit();
}

/* Represent each complete legacy pattern bar as an editable timeline region.
   Keep the old clip intact if there is no space or the bar boundary cuts a fade. */
static void expand_patterns(void)
{
	struct song next=DOC;
	int migrated[TRACKS]={0};
	next.n=0;
	for (int i=0;i<DOC.n;i++) {
		struct clip c=DOC.clips[i];
		struct sequence *q=&next.sequence[c.track];
		if (!q->instrument || c.pattern || c.fadein || c.fadeout) {
			next.clips[next.n++]=c;
			continue;
		}
		int count=4*bar_beats(&DOC);
		Frame unit=(Frame)src.rate*15*count;
		Frame first=c.start*DOC.bpm/unit, last=(c.start+c.len-1)*DOC.bpm/unit;
		if (last-first>CLIPS-next.n-(DOC.n-i)) {
			next.clips[next.n++]=c;
			continue;
		}
		migrated[c.track]=1;
		Frame end=c.start+c.len;
		for (Frame bar=first;bar<=last;bar++) {
			Frame edge=((bar+1)*unit+DOC.bpm-1)/DOC.bpm;
			c.len=(edge<end?edge:end)-c.start;
			c.pattern=q->bars[bar%BARS]+1;
			next.clips[next.n++]=c;
			c.at+=c.len;
			c.start+=c.len;
		}
	}
	DOC=next;
	for (int i=0;i<DOC.tracks;i++) if (migrated[i]) merge_repeats(&DOC,i,src.rate);
}

static void read_file(const char *path)
{
	const char *ext=strrchr(path,'.');
	if (ext && !strcasecmp(ext,".vmedia")) {
		static struct session opened;
		static struct song song;
		if (!DOC.tracks && project_load(path,&opened,&song)) {
			stop_preview();
			release_sources(&session);
			session=opened;
			while (last) step_drop(undo_steps+last--);
			index_now=saved=has_copy=0;
			DOC=song;
			expand_patterns();
			pitch_base=DOC.sequence[0].octave>1?0:DOC.sequence[0].instrument==BASS_TRACK?12:36;
			page=MAIN;
			fit();
			if (!resolve_patches(&DOC)) strcpy(message,"Missing library sounds. Select replacements before rendering.");
		} else { strcpy(message,"Open a valid project in an empty window."); refresh(); }
		return;
	}
	if (ext && (!strcasecmp(ext,".mid") || !strcasecmp(ext,".midi"))) {
		struct sequence seq={0};
		int bpm=120,beats=4;
		int bars=read_midi(path,&seq,&bpm,&beats);
		if (!bars || DOC.n+bars>CLIPS || DOC.tracks==TRACKS) {
			strcpy(message,"Choose a MIDI file with notes in its first eight bars."); refresh(); return;
		}
		if (!DOC.tracks) { DOC.bpm=bpm; DOC.beats=beats; }
		if (DOC.a>MAX_FRAMES-32LL*(DOC.tracks?src.rate:48000)) return;
		add_instrument(seq.instrument,-1);
		DOC.sequence[selected]=seq;
		struct clip c=DOC.clips[DOC.n-1];
		for (int j=1;j<bars;j++) {
			c.at+=c.len; c.pattern++;
			DOC.clips[DOC.n++]=c;
		}
		extent(&DOC); fit(); return;
	}
	struct source t;
	int wave=wav_read(&t,path);
	if (!wave || (DOC.tracks && t.rate!=src.rate)) {
		if (wave) close(t.fd);
		if (strlen(path)>=sizeof decoder.path || !temp_audio(&take,48000,32)) {
			strcpy(message,"Could not stage recording."); refresh(); return;
		}
		decoder=(struct playback){.decoding=1,.output_fd=take.fd,.output_rate=DOC.tracks?src.rate:0};
		strcpy(decoder.path,path);
		start(IMPORT,DOC.a,DOC.a);
		if (job!=IMPORT) close(take.fd);
		return;
	}
	insert(t,file_title(path),DOC.a,AUDIO_TRACK);
}

static void open_wave(const char *path)
{
	read_file(path);
	if (job!=IMPORT) forget_copy(path);             /* (that one goes when it is decoded) */
}

static int drop(struct vwin *w,const char *path)
{
	(void)w;
	if (saving || page!=MAIN || job!=IDLE || DOC.tracks>=TRACKS || DOC.n>=CLIPS) { if (path) forget_copy(path); return 0; }
	if (!path) return 1;
	open_wave(path);
	return 0;
}

static int wav_name(const struct dirent *entry)
{
	if (entry->d_name[0]=='.') return 0;
	if (entry->d_type==DT_DIR) return 1;
	const char *ext=strrchr(entry->d_name,'.');
	return ext && (!strcasecmp(ext,".wav") || !strcasecmp(ext,".mp3") || !strcasecmp(ext,".flac") ||
	               !strcasecmp(ext,".opus") || !strcasecmp(ext,".ogg") || !strcasecmp(ext,".mid") || !strcasecmp(ext,".midi") || (!DOC.tracks && !strcasecmp(ext,".vmedia")));
}

static void browse(void)
{
	for (int i=0;i<count;i++) free(files[i]);
	free(files); files=NULL;
	count=scandir(browser,&files,wav_name,alphasort);
	scroll_y=0;
	page=PICK;
	message[0]=0;
	refresh();
}

static void picker(void)
{
	strcpy(browser,folder);
	browse();
}

static void add_menu(void)
{
	if ((job!=IDLE && job!=PLAY) || DOC.tracks>=TRACKS || DOC.n>=CLIPS) return;
	page=ADD;
	hover_clip=-1;
	refresh();
}

static void suggest_name(void)
{
	const char *base=project?"Song":"Edited",*ext=project?".vmedia":suffixes[export_type];
	snprintf(filename,sizeof filename,"%s%s",base,ext);
	for (int n=2;n<=1000;n++) {
		snprintf(output,sizeof output,"%s/%s",folder,filename);
		if (access(output,F_OK)) break;
		snprintf(filename,sizeof filename,"%s %d%s",base,n,ext);
	}
}

static void save(void)
{
	if (!filename[0] || strchr(filename,'/') || strpbrk(filename,"\r\n\t")) {
		strcpy(message,"Enter a file name without slashes.");
		refresh(); return;
	}
	const char *ext=strrchr(filename,'.');
	const char *suffix=project?".vmedia":suffixes[export_type];
	if (!ext || strcasecmp(ext,suffix)) {
		if (strlen(filename)+strlen(suffix)+1>sizeof filename) { strcpy(message,"Choose a shorter name."); refresh(); return; }
		strcat(filename,suffix);
	}
	snprintf(output,sizeof output,"%s/%s",folder,filename);
	if (job==PLAY && project && !saving) {
		saving_song=DOC;
		save_index=index_now;
		strcpy(saving_path,output);
		saving=!pthread_create(&save_thread,NULL,save_background,NULL);
		if (!saving) strcpy(message,"Could not start project save.");
		page=MAIN; refresh();
	} else start(WRITE,0,DOC.length);
}

static int closing(struct vwin *w)
{
	(void)w;
	if (job==RECORD) { cancel=1; return 0; }
	if (saving || job==WRITE || job==BOUNCE || job==LOOP_SAVE || job==LOOP_LOAD || job==IMPORT) return 0;
	if (saved==index_now || !DOC.tracks) return 1;
	page=DISCARD; leaving=0; if (job==PLAY) cancel=1; dragging=0; refresh();
	return 0;
}

static void change_fx(int id,int value);
static int clip_at(Frame p);
static void paste_clip(struct clip c,Frame at);
static void tempo(int bpm,int beats)
{
	struct song next=DOC;
	if (!retime(&next,bpm,beats)) return;
	if (job==PLAY) {
		resume_at=llround((double)position*DOC.bpm*beats/(bpm*bar_beats(&DOC)));
		resuming=cancel=1;
	}
	checkpoint();
	DOC=next;
	fit();
}

static Frame snap_frame(Frame f)
{
	if (!snap || (ui.win->mods&VW_ALT)) return f;
	int group=snap==1?1:snap==2?2:snap==3?4:4*bar_beats(&DOC);
	Frame tick=llround((long double)f*DOC.bpm/(src.rate*15*group))*group;
	Frame at=beat_frame(src.rate,DOC.bpm,tick),span=right-left;
	/* Zoomed in so far that hardly a line of the grid is in view: it holds only close to a line. */
	if (beat_frame(src.rate,DOC.bpm,group)>span/2 && llabs(at-f)*(long double)view_width()>12*ui.s*span) return f;
	return at;
}

/* Where an edge dragged to `at` (or a clip of `len` that starts there) comes to rest: at the edge of another clip nearby,
   else on the grid. Alt: exactly there. */
static Frame settle(Frame at,Frame len,int self)
{
	if (ui.win->mods&VW_ALT) return at;
	Frame best=(Frame)(8.*ui.s*(right-left)/view_width()),to=-1;
	for (int i=-1;i<DOC.n;i++) {
		if (i==self && i>=0) continue;
		Frame edges[2]={i<0?0:DOC.clips[i].at,i<0?0:DOC.clips[i].at+DOC.clips[i].len};
		for (int k=0;k<4;k++) {
			Frame own=k&2?at+len:at,d=llabs(edges[k&1]-own);
			if (d<best) { best=d; to=at+edges[k&1]-own; }
		}
	}
	return to>=0?to:snap_frame(at);
}

/* A copied recording goes to the selected row, or to another that takes it. A region goes back to its own. -1: nowhere. */
static int paste_row(void)
{
	int home=-1,other=-1;
	for (int i=0;i<DOC.tracks;i++) {
		if (DOC.key[i]==copy_key) home=i;
		if (!DOC.sequence[i].instrument && !DOC.mixer[i].frozen_from && (other<0 || i==selected || (DOC.key[i]==copy_key && other!=selected))) other=i;
	}
	return copy_audio?other:home;
}

static void paste_copy(void)
{
	struct clip c=clipboard;
	c.track=paste_row();
	if (c.track<0) { strcpy(message,copy_audio?"Add an audio track to paste this recording.":"The row of this region is gone."); refresh(); return; }
	paste_clip(c,DOC.a);
}

static void paste_clip(struct clip c,Frame at)
{
	if (DOC.n>=CLIPS || at<0 || c.len>MAX_FRAMES-at || c.track>=DOC.tracks) {
		strcpy(message,"Region limit reached."); refresh(); return;
	}
	checkpoint();
	c.at=at;
	DOC.clips[DOC.n++]=c;
	merge_repeats(&DOC,c.track,src.rate);
	selected=c.track;
	if (c.pattern) bank=c.pattern-1;
	extent(&DOC);
	DOC.a=at; DOC.b=at+c.len;
	fit();
	if (!DOC.sequence[c.track].instrument) { DOC.b=at; picked=DOC.n-1; }
	reveal(at);
}

/* A new region in the free part of an instrument's row: one round of the pattern, from the start of the bar. */
static void add_region(int track,Frame p)
{
	struct sequence *q=&DOC.sequence[track];
	int bar=4*bar_beats(&DOC),used=0;
	Frame at=beat_frame(src.rate,DOC.bpm,(Frame)((long double)p*DOC.bpm/(src.rate*15.L*bar))*bar);
	struct clip c={.track=track,.pattern=(track==selected?bank:0)+1};
	for (int i=0;i<DOC.n;i++) if (DOC.clips[i].track==track && DOC.clips[i].pattern) {
		if (track!=selected && !used++) c.pattern=DOC.clips[i].pattern;
	}
	c.len=beat_frame(src.rate,DOC.bpm,pattern_steps(&DOC,q,c.pattern-1));
	for (int i=0;i<DOC.n;i++) {
		struct clip o=DOC.clips[i];
		if (o.track==track && o.at<=p && o.at+o.len>at) at=o.at+o.len;
	}
	for (int i=0;i<DOC.n;i++) {
		struct clip o=DOC.clips[i];
		if (o.track==track && o.at>at && o.at<at+c.len) c.len=o.at-at;
	}
	paste_clip(c,at);
}

static void copy_region(int cut)
{
	int j=picked>=0?picked:clip_at(DOC.a);
	if (j<0) { strcpy(message,"Click a region to copy it."); refresh(); return; }
	clipboard=DOC.clips[j];
	copy_key=DOC.key[clipboard.track];
	copy_audio=!DOC.sequence[clipboard.track].instrument;
	has_copy=1;
	if (cut) {
		/* (the row stays, also an empty one: a paste goes back to it) */
		checkpoint();
		DOC.n--;
		memmove(DOC.clips+j,DOC.clips+j+1,(DOC.n-j)*sizeof clipboard);
		DOC.b=DOC.a;
		extent(&DOC); fit();
	}
	strcpy(message,copy_audio?"Copied. Click a place on any audio row and paste.":"Region copied. Click the ruler and paste.");
	refresh();
}

/* Undo and redo of what plays right now, too, as long as there is something to play. */
static int can_step(int to)
{
	if (to<0 || to>last) return 0;
	return job==IDLE || (job==PLAY && undo_steps[to].tracks && undo_steps[to].rate==frozen.format.rate);
}

static void step_history(int to)
{
	if (!can_step(to)) return;
	struct effects old=FX;
	int bpm=DOC.bpm,beats=DOC.beats;
	const struct step *before=undo_steps+index_now;
	step_keep(index_now);
	step_fetch(to);
	index_now=to; dirty=1;
	follow_rows(before);
	publish_fx();
	if (job==PLAY && (bpm!=DOC.bpm || beats!=DOC.beats || memcmp(old.v,FX.v,GAIN*sizeof *old.v))) {
		resume_at=position; resuming=cancel=1;
	}
	fit();
}

static int in_scale(int key)
{
	static const int masks[]={4095,0xab5,0x5ad};
	return (masks[scale_lock]>>((key+12-DOC.tonic)%12))&1;
}

static uint64_t stamp(int note)
{
	while (note>0 && !in_scale(note)) note--;
	uint64_t mask=1ULL<<(DRUMS+note);
	if (chord && note+7<PITCHES) {
		int third=scale_lock?(in_scale(note+4)?4:3):(chord==2?3:4);
		int fifth=in_scale(note+7)?7:6;
		mask|=(1ULL<<(DRUMS+note+third))|(1ULL<<(DRUMS+note+fifth));
	}
	return mask;
}

static void input_note(int key,int velocity)
{
	if (stretching>=0 || saving || page!=MAIN || !DOC.tracks || (job!=IDLE && job!=PLAY)) return;
	struct sequence *q=&DOC.sequence[selected];
	if (!q->instrument) return;
	int note=key-(q->octave+1)*12;
	uint64_t mask;
	if (q->instrument==BEAT_TRACK) {
		int pad=key%PADS;
		static const int pads[]={36,38,42,39,46,49};
		for (int i=0;i<PADS;i++) if (pads[i]==key) pad=i;
		mask=1ULL<<pad;
	} else {
		if (note<0 || note>=PITCHES) return;
		mask=stamp(note);
		if (note<pitch_base || note>=pitch_base+13) pitch_base=note>47?47:note;
	}
	int k=bank*PATTERN_STEPS+step_cursor%pattern_steps(&DOC,q,bank);
	if (job==PLAY) {
		Frame p=position;
		int j=clip_at(p);
		if (j<0) return;
		struct clip c=DOC.clips[j];
		k=sequence_step(&DOC,&c,c.start+p-c.at,src.rate,NULL);
		bank=k/PATTERN_STEPS;
	}
	checkpoint();
	DOC.sequence[selected].steps[k]|=mask;
	DOC.sequence[selected].ties[k]&=~mask;
	DOC.sequence[selected].velocity[k]=velocity;
	pattern_page=k%PATTERN_STEPS/STEPS;
	step_cursor=(k%PATTERN_STEPS+1)%pattern_steps(&DOC,q,bank);
	audition_note(&DOC.sequence[selected],mask);
	refresh();
}

static void midi_close(void)
{
	if (midi_fd>=0) { vwin_unwatch_fd(ui.win,midi_fd); close(midi_fd); }
	midi_fd=-1; midi_status=0; midi_key=-1;
}

static void midi_read(struct vwin *w,int fd,void *ctx)
{
	(void)w; (void)ctx;
	unsigned char data[256];
	int n=read(fd,data,sizeof data);
	if (n<0 && (errno==EAGAIN || errno==EINTR)) return;
	if (n<=0) { midi_close(); strcpy(message,"MIDI input disconnected."); refresh(); return; }
	for (int i=0;i<n;i++) {
		int b=data[i];
		if (b>=248) continue;
		if (b>=128) { midi_status=b; midi_key=-1; continue; }
		if ((midi_status&240)!=144) continue;
		if (midi_key<0) midi_key=b;
		else {
			if (b) input_note(midi_key,b);
			midi_key=-1;
		}
	}
}

static void number_done(void)
{
	char *end;
	long v=strtol(value_text,&end,10);
	if (end==value_text || *end || v<minimum || v>maximum) {
		snprintf(message,sizeof message,"Enter a whole number from %d to %d.",minimum,maximum);
		refresh(); return;
	}
	page=MAIN;
	message[0]=0;
	if (numeric==PARAMS+2) {
		if (context_clip<0 || context_clip>=DOC.n || job!=IDLE) return;
		struct clip c=DOC.clips[context_clip];
		freezing=print_mode=0;
		clip_bpm=v;
		start(BOUNCE,c.at,c.at+c.len);
		if (job!=BOUNCE) clip_bpm=0;
	} else if (numeric==PARAMS) tempo(v,bar_beats(&DOC));
	else if (numeric==PARAMS+1) {
		checkpoint();
		DOC.sequence[selected].length[bank]=v==bar_beats(&DOC)*4?0:v;
		int j=clip_at(DOC.a);
		if (j>=0 && DOC.clips[j].pattern==bank+1 && !DOC.clips[j].start) {
			struct clip *c=DOC.clips+j;
			Frame len=beat_frame(src.rate,DOC.bpm,v);
			int space=c->at<=MAX_FRAMES-len;
			for (int i=0;i<DOC.n;i++) if (i!=j && DOC.clips[i].track==selected &&
			    DOC.clips[i].at>c->at && DOC.clips[i].at<c->at+len) space=0;
			if (space && c->len<len) {
				c->len=len;
				DOC.b=c->at+len;
				extent(&DOC); fit();
			}
		}
		pattern_page=0;
	} else if (FX.v[numeric]!=v) change_fx(numeric,v);
	refresh();
}

static void action(unsigned key)
{
	adjusting=-1;
	if (saving) return;
	if (page==GUITAR) {
		if (job==RECORD && (key==KEY_SPACE || key==KEY_ESC)) cancel=1;
		else if (job==IDLE && key==KEY_ESC) { page=MAIN; message[0]=0; refresh(); }
		return;
	}
	if ((job==PLAY || job==RECORD) && (key==KEY_SPACE || (key==KEY_ESC && page==MAIN))) { cancel=1; return; }
	if (key==KEY_ESC || key==KEY_SPACE) stop_preview();
	if (key==KEY_ESC && !collapsed && pad_open && panel==BEATS && page==MAIN) { pad_open=0; refresh(); return; }
	if (job!=IDLE && (job!=PLAY || key==KEY_O || key==KEY_S)) return;
	if (page!=MAIN) {
		if (key==KEY_ESC) { loop_drag=-1; leaving=0; page=MAIN; message[0]=0; refresh(); }
		else if (page==SAVE && key==KEY_ENTER) save();
		else if (page==DISCARD && key==KEY_ENTER) { page=MAIN; action(KEY_P); leaving=page==SAVE; }
		else if (page==NUMBER && key==KEY_ENTER) number_done();
		else if (page==RENAME && key==KEY_ENTER) {
			checkpoint();
			char *name=context_clip<0?DOC.title[selected]:DOC.clips[context_clip].title;
			memset(name,0,48);
			snprintf(name,48,"%s",rename_text);
			if (context_clip<0) DOC.color[selected]=rename_color;
			else DOC.clips[context_clip].color=rename_color;
			context_clip=-1;
			page=MAIN; refresh();
		}
		return;
	}
	if (key==KEY_O) { picker(); return; }
	if (key==KEY_Z) { step_history(index_now-1); return; }
	if (key==KEY_Y) { step_history(index_now+1); return; }
	if (!DOC.tracks) return;
	dragging=0; moving=-1;
	int gap=ui.win->mods&VW_SHIFT;
	switch (key) {
	case KEY_P: case KEY_S:
		project=key==KEY_P; export_type=0;
		suggest_name();
		page=SAVE; message[0]=0; vui_focus_next(&ui); break;
	case KEY_A: DOC.a=0; DOC.b=DOC.length; picked=-1; break;
	case KEY_ESC: DOC.b=DOC.a; cut_tool=0; hover_clip=picked=-1; break;
	case KEY_C: cut_tool=!cut_tool; hover_clip=-1; break;
	case KEY_DELETE:
		if (DOC.b<=DOC.a && picked>=0) remove_clip(picked);
		else edit(gap?CLEAR:REMOVE,0);
		return;
	case KEY_T: edit(TRIM,0); return;
	case KEY_D: {
		int j=picked>=0?picked:clip_at(DOC.a);
		if (DOC.b>DOC.a) edit(DUPLICATE,0);
		else if (j>=0) paste_clip(DOC.clips[j],DOC.clips[j].at+DOC.clips[j].len);
		return;
	}
	case KEY_B:
		if (job==PLAY) DOC.a=DOC.b=position;
		edit(SPLIT,0); return;
	case KEY_X: edit(CROSSFADE,src.rate/50); return;
	case KEY_F: zoomed=0; show(0,content()); break;
	case KEY_HOME: case KEY_END: {
		Frame p=key==KEY_HOME?0:DOC.length;
		if (job==PLAY && !p) { resume_at=0; resuming=cancel=1; }
		DOC.a=DOC.b=p; picked=-1; reveal(p); break;
	}
	/* Closer: first to the selection, then around the playhead. */
	case KEY_EQUAL:
		if (DOC.b>DOC.a && DOC.b-DOC.a<right-left) { show(DOC.a,DOC.b-DOC.a); break; }
		/* fallthrough */
	case KEY_MINUS: {
		Frame p=here();
		zoom(key==KEY_MINUS?2:0.5,p>=left && p<right?p:left+(right-left)/2); break;
	}
	case KEY_SPACE:
		if (DOC.a>=DOC.length) { DOC.a=DOC.b=0; reveal(0); }
		start(PLAY,DOC.a,DOC.b>DOC.a?DOC.b:DOC.length);
		break;
	case KEY_LEFT: case KEY_RIGHT: {
		/* One pixel of the picture, down to one frame of the sound. */
		Frame p=(ui.win->mods&VW_SHIFT)?DOC.b:DOC.a,by=(right-left)/view_width();
		p+=(key==KEY_LEFT?-1:1)*(by<1?1:by);
		if (p>DOC.length) p=DOC.length;
		if (p<0) p=0;
		if (!(ui.win->mods&VW_SHIFT)) DOC.a=DOC.b=p;
		else if (p>=DOC.a) DOC.b=p;
		reveal(p);
		break;
	}
	}
	refresh();
}

static void key(struct vwin *w, unsigned k, uint32_t ch, int mods)
{
	if ((mods&VW_CTRL) && k==KEY_W) { vwin_close(w); return; }
	if (row_drag) {
		if (k==KEY_ESC) { row_drag=0; row_press=-1; refresh(); }
		return;
	}
	if (resizing || stretching>=0 || loop_drag>=0 || saving || job==WRITE || job==BOUNCE || job==LOOP_SAVE || job==LOOP_LOAD || job==IMPORT) return;
	if ((page==SAVE || page==NUMBER || page==RENAME || page==PATCHES || page==LIBRARY) && k!=KEY_ESC && k!=KEY_ENTER) { vui_key(&ui,k,ch,mods); return; }
	if (typing && page==MAIN && !(mods&VW_CTRL)) {
		static const int keys[]={KEY_A,KEY_W,KEY_S,KEY_E,KEY_D,KEY_F,KEY_T,KEY_G,KEY_Y,KEY_H,KEY_U,KEY_J,KEY_K};
		for (int i=0;i<13;i++) if (keys[i]==(int)k) {
			int base=pitch_base>PITCHES-13?PITCHES-13:pitch_base;
			input_note(12*(DOC.sequence[selected].octave+1)+base+i,100); return;
		}
	}
	if (mods&VW_CTRL) {
		if ((job==IDLE || job==PLAY) && page==MAIN && DOC.tracks) {
			if (k==KEY_C || k==KEY_X) { copy_region(k==KEY_X); return; }
			if (k==KEY_V && has_copy) { paste_copy(); return; }
		}
		if (k==KEY_Z && (mods&VW_SHIFT)) k=KEY_Y;
		if (k==KEY_S) k=KEY_P;
		if (k==KEY_D || k==KEY_B || k==KEY_P || k==KEY_S || k==KEY_A || k==KEY_O || k==KEY_Z || k==KEY_Y || k==KEY_T) action(k);
	} else if (page==MAIN && k==KEY_L) { loop=!loop; refresh(); }
	else if (page==MAIN && k==KEY_R) record();
	else if (page==MAIN && k==KEY_S) action(KEY_B);
	else if (k==KEY_BACKSPACE) action(KEY_DELETE);
	else if (k==KEY_KPPLUS) action(KEY_EQUAL);
	else if (k==KEY_KPMINUS) action(KEY_MINUS);
	else if (k==KEY_ESC || k==KEY_ENTER || k==KEY_DELETE || k==KEY_SPACE || k==KEY_C || k==KEY_HOME || k==KEY_END ||
	         k==KEY_F || k==KEY_EQUAL || k==KEY_MINUS || k==KEY_LEFT || k==KEY_RIGHT) action(k);
}

enum { TRACK_X=212, TRACK_END=16, RULER=100, CLIP=140, LANE=68 };
static int footer(int height)
{
	if (page==OPTIONS && collapsed) return 80;
	if (page==ADD || page==LIBRARY || page==PATCHES || page==SOUNDS) return 294;
	if (collapsed) return 48;
	int minimum=panel==SIMPLE && DOC.sequence[selected].instrument>BEAT_TRACK && patch_count?272:(panel==MIXER || panel==RACK)?324:panel==SIMPLE || panel==EFFECTS?202:300;
	int size=dock_size>minimum?dock_size:minimum;
	int limit=height-CLIP-72;
	return size>limit?limit:size;
}

static int lanes(int height)
{
	int rows=(height-footer(height)-CLIP)/36;
	if (rows<2) rows=2;
	int wanted=DOC.tracks+(job==RECORD);
	return rows<wanted?rows:wanted?wanted:1;
}

static int row_height(int h)
{
	return (h-footer(h)-CLIP)/lanes(h);
}

static void select_track(int id);
static void open_sound(int id)
{
	select_track(id);
	panel=SIMPLE; collapsed=0; refresh();
}

static int track_clip(int track,Frame p)
{
	for (int i=DOC.n-1;i>=0;i--) {
		struct clip c=DOC.clips[i];
		if (c.track==track && c.at<=p && p<c.at+c.len) return i;
	}
	return -1;
}

static int clip_at(Frame p) { return track_clip(selected,p); }

static void select_track(int id)
{
	selected=id;
	pad_open=mode=0;
	step_cursor=bank=0;
	int j=clip_at(DOC.a);
	if (j>=0 && DOC.clips[j].pattern) bank=DOC.clips[j].pattern-1;
	int instrument=DOC.sequence[id].instrument;
	pitch_base=DOC.sequence[id].octave>1?0:instrument==BASS_TRACK?12:36;
	pattern_page=0;
	advanced=advanced_track[id];
	if (panel!=MIXER || !advanced) panel=advanced?(instrument==BEAT_TRACK?BEATS:instrument?ROLL:MIXER):SIMPLE;
	refresh();
}

static const char *roots[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
enum { PERSONAL=128 };
static struct saved_phrase {
	struct phrase info;
	struct sequence pattern;
	char title[48],path[4608];
	int tonic;
	double offset,length;
} phrases[PERSONAL];
static int personal_count;
static char loop_dir[4200];

static const struct phrase *phrase_info(int i)
{
	return i<LOOP_COUNT?library+i:&phrases[i-LOOP_COUNT].info;
}

static void add_phrase(const char *path)
{
	if (personal_count>=PERSONAL) return;
	struct session data={0};
	struct song song;
	if (!project_load(path,&data,&song)) return;
	if (song.tracks==1 && song.n==1 && (song.clips[0].pattern==1 || !song.sequence[0].instrument) && resolve_patches(&song)) {
		struct saved_phrase *saved_loop=phrases+personal_count++;
		struct sequence *q=song.sequence;
		snprintf(saved_loop->path,sizeof saved_loop->path,"%s",path);
		saved_loop->pattern=*q;
		saved_loop->tonic=song.tonic;
		double scale=song.bpm/(15.*song.format.rate);
		saved_loop->offset=song.clips[0].start*scale;
		saved_loop->length=song.clips[0].len*scale;
		strcpy(saved_loop->title,song.title[0]);
		int group=q->instrument==BEAT_TRACK?GROOVE:q->instrument==BASS_TRACK?LOW_END:KEYS;
		saved_loop->info=(struct phrase){saved_loop->title,roots[song.tonic],song.bpm,group,q->instrument,q->kit};
	}
	release_sources(&data);
}

static void save_phrase(int j)
{
	page=MAIN;
	struct clip c=DOC.clips[j];
	struct sequence *q=DOC.sequence+c.track;
	for (int i=0;i<PADS;i++) if (q->pad_sound[i]>PADS) {
		strcpy(message,"Imported drum recordings require a full project."); refresh(); return;
	}
	struct song song={.bpm=DOC.bpm,.tonic=DOC.tonic,.fx=DEFAULT_FX,.beats=DOC.beats};
	static struct session data;
	empty_session(&data);
	strcpy(data.names[0],"Loop");
	song.format=src;
	add_track(&song,0,c.len,0);
	if (c.title[0]) strcpy(song.title[0],c.title);
	else snprintf(song.title[0],48,"My loop %d",personal_count+1);
	mkdir(loop_dir,0700);
	snprintf(phrase_path,sizeof phrase_path,"%s/%ld-%lld.vmedia",loop_dir,(long)getpid(),vwin_now_ms());
	if (!q->instrument) {
		song.format=data.sources[0]=session.sources[c.source];
		song.format.fd=-1;
		data.sources[0].offset+=c.start*data.sources[0].stride;
		data.sources[0].frames=c.len;
		phrase_song=song; phrase_data=data;
		start(LOOP_SAVE,0,c.len); return;
	}
	song.clips[0].pattern=1;
	song.clips[0].start=c.start;
	struct sequence *p=song.sequence;
	*p=*q;
	int first=(c.pattern-1)*PATTERN_STEPS;
	memset(p->steps,0,sizeof p->steps); memset(p->ties,0,sizeof p->ties);
	memset(p->velocity,0,sizeof p->velocity); memset(p->length,0,sizeof p->length);
	memcpy(p->steps,q->steps+first,PATTERN_STEPS*sizeof *p->steps);
	memcpy(p->ties,q->ties+first,PATTERN_STEPS*sizeof *p->ties);
	memcpy(p->velocity,q->velocity+first,PATTERN_STEPS);
	p->length[0]=pattern_steps(&DOC,q,c.pattern-1);
	if (project_save(phrase_path,&data,&song)==1) {
		add_phrase(phrase_path);
		snprintf(message,sizeof message,"Saved %s in Loops.",song.title[0]);
	} else strcpy(message,"Unable to save this loop.");
	refresh();
}

static void personal_pattern(struct sequence *q,int id)
{
	struct saved_phrase *p=phrases+id-LOOP_COUNT;
	*q=p->pattern;
	if (q->instrument==BEAT_TRACK) return;
	int delta=DOC.tonic-p->tonic;
	if (delta>6) delta-=12;
	if (delta< -6) delta+=12;
	for (int i=0;i<PATTERN_STEPS;i++) {
		uint64_t notes=q->steps[i],ties=q->ties[i];
		q->steps[i]=q->ties[i]=0;
		for (;notes;notes&=notes-1) {
			int k=__builtin_ctzll(notes),pitch=k+delta;
			if (pitch<DRUMS) pitch+=12;
			if (pitch>=DRUMS+PITCHES) pitch-=12;
			q->steps[i]|=1ULL<<pitch;
			if (ties&(1ULL<<k)) q->ties[i]|=1ULL<<pitch;
		}
	}
}

static void place_loop(int id,Frame at)
{
	if (id<0 || id>=LOOP_COUNT+personal_count || DOC.tracks>=TRACKS || DOC.n>=CLIPS) return;
	const struct phrase *info=phrase_info(id);
	if (!DOC.tracks) {
		DOC.bpm=info->bpm;
		if (id>=LOOP_COUNT) DOC.tonic=phrases[id-LOOP_COUNT].tonic;
	}
	Frame a=DOC.a,b=DOC.b;
	DOC.a=DOC.b=at;
	if (id<LOOP_COUNT) add_instrument(info->kind,id);
	else {
		struct saved_phrase *p=phrases+id-LOOP_COUNT;
		if (!info->kind) {
			DOC.a=a; DOC.b=b;
			if (job!=IDLE) { page=MAIN; strcpy(message,"Stop playback to stretch an audio loop."); refresh(); return; }
			page=MAIN;
			if (!project_load(p->path,&phrase_data,&phrase_song)) { strcpy(message,"Audio loop unavailable."); refresh(); return; }
			if (phrase_song.tracks!=1 || phrase_song.sequence[0].instrument) {
				release_sources(&phrase_data); return;
			}
			stop_preview(); start(LOOP_LOAD,at,at); return;
		}
		double unit=(DOC.tracks?src.rate:new_rate)*15./DOC.bpm;
		if ((p->offset+p->length)*unit>MAX_FRAMES-at || p->length*unit<1) {
			DOC.a=a; DOC.b=b; return;
		}
		int before=DOC.tracks;
		add_instrument(info->kind,-1);
		if (DOC.tracks==before) { DOC.a=a; DOC.b=b; return; }
		personal_pattern(DOC.sequence+selected,id);
		struct clip *c=DOC.clips+DOC.n-1;
		c->len=llround(p->length*unit); c->start=llround(p->offset*unit);
		strcpy(c->title,p->title);
		DOC.b=at+c->len; extent(&DOC); fit();
	}
	if (index_now && page==MAIN) step_select(index_now-1,a,b);
}

static int view_width(void) { return (ui.win->w/ui.win->scale-TRACK_X-TRACK_END)*ui.win->scale; }

/* What a press at (x, y) holds of a clip; y from the top of its row. */
static int grip(const struct clip *c,int x,int y,int lane)
{
	int s=ui.s;
	double unit=(double)view_width()/(right-left),at=x-TRACK_X*s;
	double from=at-(c->at-left)*unit,to=(c->at+c->len-left)*unit-at,size=c->len*unit;
	if (!DOC.sequence[c->track].instrument && size>44*s && y<(lane>=LANE?23:10)*s) {
		if (from<13*s) return FADE_A;
		if (to<13*s) return FADE_B;
	}
	if (c->pattern && to<12*s) return EDGE_B;
	if (size<=28*s) return BODY;
	return to<7*s?EDGE_B:from<7*s?EDGE_A:BODY;
}

/* The clip as the pointer has it now. */
static struct clip dragged(struct clip c)
{
	if (handle==BODY) { c.at+=shift; c.track=drop_row; }
	if (handle==EDGE_A) { c.at+=shift; c.start+=shift; c.len-=shift; }
	if (handle==EDGE_B) c.len+=shift;
	if (handle==FADE_A) c.fadein=fade;
	if (handle==FADE_B) c.fadeout=fade;
	if (c.fadein>c.len) c.fadein=c.len;
	if (c.fadeout>c.len) c.fadeout=c.len;
	return c;
}

/* The row under the pointer. Held above the first row in view or below the last, the rows scroll. */
static int aim(struct vwin *w,int y)
{
	static uint32_t last;
	int s=w->scale,h=w->h/s,rows=lanes(h),row=(y/s-CLIP)/row_height(h),by=y<CLIP*s?-1:y>=(h-footer(h))*s?1:0;
	if (by && w->ev_time-last>200 && lane0+by>=0 && lane0+by+rows<=DOC.tracks) { lane0+=by; last=w->ev_time; }
	row=lane0+(row<0?0:row>=rows?rows-1:row);
	return row<DOC.tracks?row:DOC.tracks-1;
}

static void drag_clip(int x,int width)
{
	struct clip c=DOC.clips[moving];
	int s=ui.s,pad=TRACK_X*s;
	Frame raw=left+llroundl((long double)(x-pad)*(right-left)/width);
	Frame end=c.at+c.len,least=(Frame)(4.*s*(right-left)/width);
	if (least>c.len) least=c.len;
	if (least<1) least=1;
	shift=0;
	if (handle==BODY) {
		/* (straight to another row: at the same time as before, also off the grid) */
		if (drop_row==c.track || abs(x-press_x)>=8*s) shift=settle(c.at+raw-anchor,c.len,moving)-c.at;
		if (shift>MAX_FRAMES-end) shift=MAX_FRAMES-end;
		if (shift< -c.at) shift=-c.at;
	} else if (handle==FADE_A || handle==FADE_B) {
		fade=handle==FADE_A?snap_frame(raw)-c.at:end-snap_frame(raw);
		if (fade<0) fade=0;
		if (fade>c.len) fade=c.len;
	} else if (handle==EDGE_A) {
		Frame at=settle(raw,0,moving);
		if (at<c.at-c.start) at=c.at-c.start;
		if (at<0) at=0;
		if (at>end-least) at=end-least;
		shift=at-c.at;
	} else {
		Frame to=settle(raw,0,moving);
		Frame limit=DOC.sequence[c.track].instrument?MAX_FRAMES-c.start:session.sources[c.source].frames-c.start;
		if (to>c.at+limit) to=c.at+limit;
		if (to>MAX_FRAMES) to=MAX_FRAMES;
		if (to<c.at+least) to=c.at+least;
		shift=to-end;
	}
}

static void drop_clip(void)
{
	int j=moving,copy=handle==BODY && (ui.win->mods&VW_CTRL) && DOC.n<CLIPS;
	struct clip old=DOC.clips[j],c=dragged(old);
	int recorded=!DOC.sequence[c.track].instrument;
	if (memcmp(&old,&c,sizeof c)) {
		checkpoint();
		if (copy) j=DOC.n++;
		else if (handle==BODY && recorded) {    /* (on top of what it lies over) */
			memmove(DOC.clips+j,DOC.clips+j+1,(DOC.n-1-j)*sizeof c);
			j=DOC.n-1;
		}
		DOC.clips[j]=c;
		if (handle==BODY) merge_repeats(&DOC,c.track,src.rate);
		extent(&DOC);
	}
	DOC.a=c.at; DOC.b=recorded?c.at:c.at+c.len;
	selected=c.track;
	fit();
	if (recorded) picked=j;
}

/* The bar above the ruler: the part of the song in view, when it is not all of it. */
static Frame bar_length(void)
{
	Frame all=content();
	return right>all?right:all;
}

static void pointer(struct vwin *w, int what, int x, int y, int button)
{
	if (page==CONTEXT && what==VW_PTR_DOWN && button==BTN_RIGHT) page=MAIN;     /* (the next right click has its own menu) */
	int s=w->scale,pad=TRACK_X*s,width=(w->w/s-TRACK_X-TRACK_END)*s;
	int h=w->h/s, bottom=h-footer(h);
	if (page!=MAIN || saving || !DOC.tracks || (job!=IDLE && job!=PLAY)) { row_press=-1; row_drag=0; }
	if (page==MAIN && DOC.tracks && !dragging && stretching<0 && (resizing || (!collapsed && what==VW_PTR_DOWN &&
	    button==BTN_LEFT && abs(y-bottom*s)<=4*s))) {
		resizing=1;
		dock_size=h-y/s;
		if (dock_size>h-CLIP-72) dock_size=h-CLIP-72;
		if (dock_size<202) dock_size=202;
		if (what==VW_PTR_UP || what==VW_PTR_LEAVE) {
			resizing=0;
			int fd=open(layout_path,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);
			if (fd>=0) { dprintf(fd,"%d\n",dock_size); close(fd); }
		}
		refresh(); return;
	}
	if (stretching>=0) {
		struct sequence *q=&DOC.sequence[selected];
		uint64_t bit=1ULL<<stretch_bit;
		int k=stretching+(int)lround((x-stretch_x)/(double)stretch_width);
		int limit=bank*PATTERN_STEPS+pattern_steps(&DOC,q,bank);
		if (k>=limit) k=limit-1;
		if (k<stretch_first) k=stretch_first;
		if (what!=VW_PTR_LEAVE && k!=stretch_end) {
			while (stretch_end>k) {
				q->steps[stretch_end]&=~bit;
				q->ties[stretch_end--]&=~bit;
			}
			while (stretch_end<k && !(q->steps[stretch_end+1]&bit)) {
				q->steps[++stretch_end]|=bit;
				q->ties[stretch_end]|=bit;
			}
		}
		if (what==VW_PTR_UP || what==VW_PTR_LEAVE) {
			stretching=-1; ui.down=ui.click=ui.press=0; ui.active=-1;
		}
		refresh(); return;
	}
	if (loop_drag>=0) {
		int id=loop_drag;
		if (abs(x-loop_x)+abs(y-loop_y)>6*s) loop_moved=1;
		loop_at=-1;
		if (DOC.tracks && x>=pad && x<=pad+width && y>=RULER*s && y<bottom*s)
			loop_at=snap_frame(left+(Frame)((long double)(x-pad)*(right-left)/width));
		if (what==VW_PTR_UP || what==VW_PTR_LEAVE) {
			loop_drag=-1;
			ui.down=ui.click=ui.press=0; ui.active=-1;
			if (what==VW_PTR_UP && page==LIBRARY && (job==PLAY || job==IDLE) && (!loop_moved || loop_at>=0))
				place_loop(id,loop_moved?loop_at:DOC.a);
		}
		refresh(); return;
	}
	if (panning) {
		if (what==VW_PTR_UP || what==VW_PTR_LEAVE) panning=0;
		else show((Frame)((long double)(x-pad)*bar_length()/width)-pan_from,right-left);
		refresh(); return;
	}
	if (!saving && page==MAIN && DOC.tracks && width>0 && right>left && (job==IDLE || job==PLAY)) {
		if (!collapsed && panel==WAVE && x>=pad && x<=pad+width && y>(bottom+4)*s && y<(h-76)*s) y=RULER*s;

		int press=what==VW_PTR_DOWN && button==BTN_LEFT;
		int select_range=(w->mods&VW_SHIFT) && !cut_tool;
		int lane=row_height(h);
		if (press && zoomed && x>=pad && x<=pad+width && y>=91*s && y<RULER*s) {
			Frame at=(Frame)((long double)(x-pad)*bar_length()/width),span=right-left;
			if (at<left || at>=right) show(at-span/2,span);
			panning=1; pan_from=at-left;
			refresh(); return;
		}
		/* A drag past the end of the view takes the view along. */
		if (dragging && moved && zoomed && what==VW_PTR_MOVE && (x<pad || x>pad+width)) pan((x<pad?x-pad:x-pad-width)/4.);
		Frame p=x<=pad?left:x>=pad+width?right:left+(Frame)((long double)(x-pad)*(right-left)/width+0.5L);
		int row=(y/s-CLIP)/lane;
		Frame raw=p;
		if (!cut_tool) {
			p=snap_frame(p);
			if (p>right) p=right;
			if (p<left) p=left;
		}
		int on_track=what!=VW_PTR_LEAVE && x>=pad && x<pad+width && y>=CLIP*s &&
		             y<bottom*s && row>=0 && row<lanes(h) && lane0+row<DOC.tracks;
		int on_ruler=x>=pad && x<pad+width && y>=RULER*s && y<CLIP*s;
		int hot=on_track?track_clip(lane0+row,raw):-1;
		/* A row is held by its name. Without a movement the press is a click on it. */
		if (press && x>=12*s && x<(lane<LANE?200:170)*s && y>=CLIP*s && y<bottom*s && row<lanes(h) && lane0+row<DOC.tracks &&
		    (lane<LANE || y-(CLIP+row*lane)*s<30*s)) {
			row_press=row_to=lane0+row;
			press_y=y;
		}
		if (row_press>=0) {
			if (!row_drag && DOC.tracks>1 && what==VW_PTR_MOVE && abs(y-press_y)>=6*s) {
				row_drag=1;
				ui.down=ui.click=ui.press=0; ui.active=-1;
			}
			int held=row_drag;
			if (held) row_to=aim(w,y);
			if ((what==VW_PTR_UP && button==BTN_LEFT) || what==VW_PTR_LEAVE) {
				int from=row_press;
				row_press=-1; row_drag=0;
				if (held && what==VW_PTR_UP) shift_row(from,row_to);
			}
			if (held) { refresh(); return; }
		}
		if (!dragging && what==VW_PTR_DOWN && button==BTN_RIGHT) {
			int whole=hot>=0 && DOC.a==DOC.clips[hot].at && DOC.b==DOC.a+DOC.clips[hot].len;
			int in_range=raw>=DOC.a && raw<DOC.b && (on_ruler || (on_track && lane0+row==selected && !whole));
			int on_header=x<pad && y>=CLIP*s && y<bottom*s && row<lanes(h) && lane0+row<DOC.tracks;
			if (in_range || on_track || on_header) {
				context_range=in_range;
				context_clip=in_range?-1:hot; print_menu=0; print_mode=0;
				menu_x=x/s; menu_y=y/s;
				if (!in_range) {
					select_track(lane0+row);
					if (on_track) DOC.a=DOC.b=raw;
					picked=hot;
					if (hot>=0) bank=DOC.clips[hot].pattern?DOC.clips[hot].pattern-1:0;
				}
				page=CONTEXT; refresh(); return;
			}
		}
		if (press && on_track && !select_range && !cut_tool) {
			int place=hot>=0?hot:-2-lane0-row;
			int twice=last_hit==place && w->ev_time-last_time<400 && abs(x-last_x)+abs(y-last_y)<8*s;
			last_hit=place; last_x=x; last_y=y; last_time=w->ev_time;
			if (twice) {
				last_hit=-1;
				if (hot<0) {
					if (!DOC.sequence[lane0+row].instrument) return;
					add_region(lane0+row,raw); select_track(selected); return;
				}
				DOC.a=DOC.clips[hot].at; DOC.b=DOC.a+DOC.clips[hot].len;
				select_track(lane0+row);
				int kind=DOC.sequence[selected].instrument;
				panel=kind==BEAT_TRACK?BEATS:kind?ROLL:WAVE;
				mode=collapsed=0;
				refresh(); return;
			}
		}
		int held=hot>=0 && !cut_tool?grip(DOC.clips+hot,x,y-(CLIP+row*lane)*s,lane):BODY;
		if (!dragging && (hot!=hot_clip || held!=hot_grip)) { hot_clip=hot; hot_grip=held; refresh(); }
		if (cut_tool && !dragging) {
			int clip=on_track?track_clip(lane0+row,p):-1;
			if (clip>=0 && p==DOC.clips[clip].at) clip=-1;
			if (hover_clip!=clip || (clip>=0 && hover_at!=p)) {
				hover_clip=clip;
				hover_at=p;
				refresh();
			}
			if (press && on_track) {
				struct song next=DOC;
				if (split_clip(&next,clip,p)) {
					checkpoint();
					DOC=next;
					if (selected!=lane0+row) select_track(lane0+row);
					hover_clip=picked=-1;
					refresh();
				}
				return;
			}
		}
		if (press && (on_ruler || on_track)) {
			dragging=1; anchor=p; moving=-1; handle=BODY; shift=0; moved=0;
			press_x=x; press_y=y;
			previous_track=selected;
			if (on_track) selected=lane0+row;
			picked=-1;
			if (hot>=0 && !select_range) {
				if (DOC.clips[hot].pattern) {
					bank=DOC.clips[hot].pattern-1;
					pattern_page=step_cursor=0;
				}
				moving=hot; handle=held; anchor=raw;
				drop_row=lane0+row; refused=0;
				fade=handle==FADE_A?DOC.clips[hot].fadein:DOC.clips[hot].fadeout;
				refresh(); return;
			}
		}
		if (dragging) {
			if ((what==VW_PTR_DOWN || what==VW_PTR_UP) && button!=BTN_LEFT) return;
			if (what==VW_PTR_LEAVE) {
				dragging=0; moving=-1;
				if (selected!=previous_track) select_track(selected);
				refresh(); return;
			}
			if (abs(x-press_x)+abs(y-press_y)>=4*s) moved=1;
			if (moving>=0) {
				struct clip c=DOC.clips[moving];
				if (moved) {
					int row=handle==BODY?aim(w,y):c.track;
					refused=!row_takes(&DOC,&c,row);
					drop_row=refused?c.track:row;
					drag_clip(x,width);
				}
				if (what==VW_PTR_UP) {
					int track=c.track;
					if (moved) { track=drop_row; drop_clip(); }
					else if (DOC.sequence[track].instrument) { DOC.a=c.at; DOC.b=c.at+c.len; }
					else { DOC.a=DOC.b=p; picked=moving; }
					dragging=0; moving=-1;
					if (track!=previous_track) select_track(track);
				}
				refresh(); return;
			}
			DOC.a=p<anchor?p:anchor; DOC.b=p>anchor?p:anchor;
			if (DOC.b>DOC.length) DOC.b=DOC.length;
			if (DOC.a>DOC.length) DOC.a=DOC.length;
			if (what==VW_PTR_UP) {
				dragging=0;
				/* A click on the ruler during playback goes on from there. */
				if (job==PLAY && on_ruler && !moved) { resume_at=raw<DOC.length?raw:0; resuming=cancel=1; }
				if (selected!=previous_track) select_track(selected);
			}
			refresh(); return;
		}
	}
	vui_pointer(&ui,what,x,y,button);
}

static void scroll_x(struct vwin *w,int x,int y,int dx)
{
	(void)x; (void)y; (void)w;
	if (page==MAIN && DOC.tracks && right>left && !panning) pan(dx);
}

static int can_zoom(void) { return page==MAIN && DOC.tracks && right>left && stretching<0 && !panning; }

static Frame frame_under(struct vwin *w,int x)
{
	return left+(Frame)((right-left)*fmax(0,fmin(1,(x-TRACK_X*w->scale)/(double)view_width())));
}

/* Fingers on the touchpad, pinching or scrolling with Ctrl. They move by less than a frame at a time when close: that adds
   up. On the way out they stop at the whole song. Beyond it lies only empty room, for those who start again from there. */
static void finger_zoom(struct vwin *w,int x,double factor)
{
	static double rest=1;
	static uint32_t last;
	static int stop;
	if (w->ev_time-last>200) { rest=1; stop=0; }
	last=w->ev_time;
	if (factor<1) stop=0;
	if (stop) return;
	rest*=factor;
	if (llround((right-left)*rest)==right-left) return;
	int was=zoomed;
	zoom(rest,frame_under(w,x)); rest=1;
	stop=was && !zoomed;
}

static void pinch(struct vwin *w,int x,int y,double factor)
{
	(void)y;
	if (can_zoom()) finger_zoom(w,x,1/(factor*factor));      /* a song is long: two or three pinches reach one word */
}

static struct sequence *track_sequence(void);
static void scroll(struct vwin *w, int x, int y, int dy)
{
	if ((w->mods&(VW_CTRL|VW_SHIFT)) && can_zoom()) {
		if (!(w->mods&VW_CTRL)) { pan(dy*(w->scroll_wheel?6:1)); return; }
		/* A wheel moves by 10 for each notch, a swipe by a few hundred. */
		if (w->scroll_wheel) zoom(pow(1.25,dy/(10.*w->scale)),frame_under(w,x));
		else finger_zoom(w,x,exp(dy/(100.*w->scale)));
		return;
	}
	if (stretching>=0 || loop_drag>=0) return;
	if (page==MAIN && panel==ROLL && track_sequence() && !collapsed && y>=(w->h/w->scale-footer(w->h/w->scale))*w->scale) {
		pitch_base+=dy>0?-3:3;
		if (pitch_base<0) pitch_base=0;
		if (pitch_base>PITCHES-1) pitch_base=PITCHES-1;
		refresh(); return;
	}
	if (page==MAIN && y>=CLIP*w->scale && y<(w->h/w->scale-footer(w->h/w->scale))*w->scale && !dragging && !row_drag) {
		int rows=lanes(w->h/w->scale);
		if (dy>0 && lane0+rows<DOC.tracks) lane0++;
		else if (dy<0 && lane0>0) lane0--;
		else return;
		if (selected<lane0) select_track(lane0);
		if (selected>=lane0+rows) select_track(lane0+rows-1);
		refresh();
	}
	if (page==LIBRARY) {
		if (dy>0) loop_page++;
		else if (loop_page) loop_page--;
		refresh();
	}
	if (page==PATCHES) {
		if (dy>0) patch_page++;
		else if (patch_page) patch_page--;
		refresh();
	}
	if (page==PICK) vui_scroll(&ui,dy);
}

static struct vui_rect box(int x,int y,int width,int height)
{
	int s=ui.s;
	return (struct vui_rect){x*s,y*s,width*s,height*s};
}

static void label(int x,int y,int width,const char *str,int size,uint32_t color)
{
	if (color==C_TEXT2) color=vk_blend(C_TEXT2,C_TEXT,150);
	vui_text(&ui,x*ui.s,y*ui.s,32*ui.s,str,size*ui.s,color,size>14?VK_SEMIBOLD:VK_REGULAR,width*ui.s);
}

static int button(int x,int y,int width,const char *str,int primary,int on)
{
	return vui_button(&ui,box(x,y,width,34),str,primary,on);
}

static void timecode(char *buf,size_t size,Frame frame)
{
	long long ms=frame/src.rate*1000+(frame%src.rate)*1000/src.rate;
	snprintf(buf,size,"%02lld:%02lld.%03lld",ms/60000,ms/1000%60,ms%1000);
}

static int pixel(Frame frame,int width)
{
	return (int)((long double)(frame-left)*width/(right-left));
}

static void adjust(int id,int *v,int value);

static const uint32_t colors[TRACKS]={
	0x397abd,0x25886c,0x8157bc,0xb26539,0x227fa1,0xad4775,0x858837,0x555bb5
};

static const char *track_name(int id)
{
	int kind=DOC.sequence[id].instrument;
	struct patch *p=lookup(DOC.sequence[id].patch);
	return DOC.title[id][0]?DOC.title[id]:p?p->name:kind?instruments[kind]:session.names[DOC.own[id]];
}

/* A recording by itself: as its row is called, when it has one. */
static const char *recording_name(int id)
{
	for (int i=0;i<DOC.tracks;i++) if (!DOC.sequence[i].instrument && DOC.own[i]==id) return track_name(i);
	return session.names[id];
}

static void icon(int x,int y,int id,int size,uint32_t color)
{
	vk_icon(ui.cv,id,x*ui.s,y*ui.s,size*ui.s,color);
}

static void sound_icon(int x,int y,int kind,int size,uint32_t color)
{
	float k=size*ui.s/32.f;
	int s=ui.s;
	x*=s; y*=s;
#define LINE(a,b,c,d) vk_line(ui.cv,x+(a)*k,y+(b)*k,x+(c)*k,y+(d)*k,2*k,color)
#define DOT(a,b,r) vk_circle(ui.cv,x+(a)*k,y+(b)*k,(r)*k,color)
	switch (kind) {
	case BEAT_TRACK:
		LINE(4,12,28,12); LINE(4,26,28,26);
		for (int i=0;i<4;i++) LINE(4+i*6,12+(i%2)*14,10+i*6,26-(i%2)*14);
		LINE(5,2,14,9); LINE(27,2,19,9); break;
	case PIANO_TRACK:
		vk_rrect(ui.cv,x+2*k,y+5*k,28*k,22*k,3*k,color);
		for (int i=0;i<3;i++) {
			vk_rrect(ui.cv,x+(7+i*7)*k,y+5*k,4*k,13*k,k,C_PANEL);
			vk_rrect(ui.cv,x+(8+i*7)*k,y+16*k,2*k,11*k,0,C_PANEL);
		}
		break;
	case BASS_TRACK:
		DOT(9,22,7); DOT(14,17,5); LINE(13,19,28,4); LINE(23,5,27,9);
		vk_circle(ui.cv,x+9*k,y+22*k,2.6*k,C_PANEL); break;
	case ORGAN_TRACK:
		for (int i=0;i<5;i++) {
			int a=3+6*i,b=3+abs(2-i)*4;
			LINE(a,b,a,27); LINE(a+2,b,a+2,27);
		}
		break;
	case BELL_TRACK:
		DOT(16,5,2); LINE(4,23,28,23); LINE(4,23,8,18); LINE(28,23,24,18);
		LINE(8,18,9,10); LINE(24,18,23,10); LINE(9,10,14,6); LINE(23,10,18,6); LINE(14,6,18,6);
		DOT(16,27,2); break;
	case PLUCK_TRACK:
		LINE(4,5,27,12); LINE(27,12,4,28); LINE(4,28,4,5);
		for (int i=1;i<5;i++) LINE(4+i*4,5+i*1.35,4+i*4,28-i*2.8);
		break;
	case PAD_TRACK:
		for (int i=0;i<4;i++) vk_rrect(ui.cv,x+(3+14*(i%2))*k,y+(3+14*(i/2))*k,12*k,12*k,3*k,color);
		break;
	case REED_TRACK:
		LINE(6,3,12,3); LINE(12,3,21,23); LINE(9,8,15,25);
		LINE(15,25,14,29); LINE(14,29,26,24); LINE(26,24,21,23);
		DOT(12,11,2); DOT(15,16,2); DOT(17,21,2); break;
	default: vk_icon(ui.cv,kind==10?VK_ICON_MIC:kind?VK_ICON_ACTIVITY:VK_ICON_FOLDER,x,y,size*s,color);
	}
#undef DOT
#undef LINE
}

static void triangle(int x,int y,int width,int reverse,uint32_t color)
{
	int s=ui.s;
	for (int i=0;i<width*s;i++)
		vk_rrect(ui.cv,x*s+(reverse?width*s-i:i),y*s+i/2,1,(width+2)*s-i,0,color);
}

static int toggle(int x,int y,int width,const char *name,int on,int enabled)
{
	int s=ui.s;
	struct vui_rect r=box(x,y,width,34);
	int clicked=vui_row(&ui,r,0,6*s);
	/* vui_toggle's look, small enough for the tool rows */
	vk_rrect_border(ui.cv,(x+3)*s,(y+9)*s,28*s,16*s,8*s,s,on?C_ACCENT:C_TILE,C_BORDER);
	vk_circle(ui.cv,(x+(on?23:11))*s,(y+17)*s,5*s,enabled?C_TEXT:C_OFF);
	label(x+34,y+1,width-34,name,13,enabled?C_TEXT:C_OFF);
	return clicked && enabled;
}

static int tab_button(int x,int y,int width,const char *name,int active)
{
	int s=ui.s;
	int clicked=vui_row(&ui,box(x,y,width,34),0,5*s);
	label(x+10,y+1,width-12,name,14,active?C_TEXT:C_TEXT2);
	if (active) vk_rrect(ui.cv,(x+7)*s,(y+32)*s,(width-16)*s,3*s,s,C_LIGHT);
	return clicked;
}

static void pattern_preview(struct clip c,int x,int y,int width,int height,int total)
{
	struct sequence *seq=&DOC.sequence[c.track];
	int s=ui.s;
	Frame start=c.start+(left>c.at?left-c.at:0);
	int low=seq->instrument==BEAT_TRACK?0:DRUMS, high=low+PADS;
	if (low) {
		uint64_t notes=0;
		int first=c.pattern?(c.pattern-1)*PATTERN_STEPS:0;
		int end=c.pattern?first+pattern_steps(&DOC,seq,c.pattern-1):PATTERN_STEPS*PATTERNS;
		for (int k=first;k<end;k++) notes|=seq->steps[k];
		if (!notes) return;
		low=__builtin_ctzll(notes);
		high=64-__builtin_clzll(notes);
		if (high-low<6) { low-=(6-high+low)/2; high=low+6; }
	}
	int row=(height-6*s)/(high-low),thickness=fmin(9*s,fmax(2*s,row*.65)),since[64];
	uint64_t on=0;                               /* the notes that sound at this column, each since its own */
	for (int i=0;;i+=s) {
		uint64_t notes=0;
		if (i<width) {
			Frame pos=start+(Frame)((long double)i*(right-left)/total);
			double f;
			int k=sequence_step(&DOC,&c,pos,src.rate,&f);
			if (!(f>0.84 && (k%PATTERN_STEPS+1>=pattern_steps(&DOC,seq,k/PATTERN_STEPS) || !seq->ties[k+1]))) notes=seq->steps[k];
		}
		for (uint64_t end=on&~notes;end;end&=end-1) {
			int bit=__builtin_ctzll(end),offset=(int)((high-.5-bit)*(height-6*s)/(high-low));
			vk_rrect(ui.cv,x+since[bit],y+3*s+offset-thickness/2,i-since[bit],thickness,0,C_TEXT);
		}
		for (uint64_t begin=notes&~on;begin;begin&=begin-1) since[__builtin_ctzll(begin)]=i;
		on=notes;
		if (i>=width) break;
	}
}

/* What changes by itself while the song plays: the playhead, the meters and the position. A picture of only those is drawn
   over the last one (until 2026-12-22 each step drew the whole window, twelve times a second). */
static struct meter_box { struct vui_rect r; const int *level; uint32_t under; } meters[32];
static int meter_count,parts_ok,grid_step=-1,cpu_x,cpu_y,shown_cpu;
static struct { int height,alone; } head;       /* the playhead of the last picture; alone: moving_parts draws only it */

/* Where the sound is in this picture (the worker goes on meanwhile, and a picture's drawing is run more than once). */
static Frame sound_at(void)
{
	static long long picture;
	static Frame at;
	if (picture!=vwin_picture_ms()) { picture=vwin_picture_ms(); at=position; shown_cpu=cpu_usage; }
	return at;
}

static void meter_bars(struct vui_rect r,int peak)
{
	int s=ui.s,width=r.w/s,n=width/6;
	double scale=peak>0?fmax(0,1+20*log10(peak/100.)/48):0;
	for (int i=0;i<n;i++) {
		uint32_t color=i==n-1?C_DANGER:i*5>=n*4?VK_RGB(0xf7cc70):VK_RGB(0x62dbac);
		int start=i*width/n,end=(i+1)*width/n;
		vk_rrect(ui.cv,r.x+start*s,r.y,(end-start-1)*s,r.h,s,i<n*scale?color:vk_blend(C_PANEL,color,54));
	}
}

static void level_meter(int x,int y,int width,int height,const int *level,uint32_t on)
{
	struct vui_rect r=box(x,y,width,height);
	if (width<6) return;
	if (meter_count<32) meters[meter_count++]=(struct meter_box){r,level,on};
	meter_bars(r,*level);
}

static void playhead(int x,int y,int height)
{
	int s=ui.s;
	if (x-5*s<0 || x+6*s>ui.cv->w || y<0 || y+height>ui.cv->h) return;
	if (!ui.cv->page && head.alone>=0) vwin_cover(ui.win,x-5*s,y,11*s,height);
	vk_rrect(ui.cv,x,y+4*s,s,height-4*s,0,C_TEXT);
	vk_rrect(ui.cv,x-5*s,y,11*s,7*s,2*s,C_TEXT);
}

/* Where the transport starts: in the middle, and clear of Save in the narrowest window. */
static int transport_x(int w)
{
	int x=w/2-248;
	if (x>w-705) x=w-705;
	return x<175?175:x;
}

static int playing_step(void);
static void position_text(int w)
{
	int x=transport_x(w);
	char t[64];
	Frame p=job==PLAY || job==RECORD?sound_at():DOC.a;
	Frame ticks=p*DOC.bpm/(src.rate*15);
	int beats=bar_beats(&DOC);
	snprintf(t,sizeof t,"%lld . %d . %d",(long long)(ticks/4/beats+1),(int)(ticks/4%beats)+1,(int)(ticks%4)+1);
	label(x+252,8,92,t,16,C_LIGHT);
}

static void cpu_text(void)
{
	char t[32];
	snprintf(t,sizeof t,"DSP CPU %d%%",shown_cpu);
	label(cpu_x,cpu_y,114,t,14,C_TEXT2);
}

static int moving_parts(struct vwin *w,struct vk_canvas *cv)
{
	int alone=head.alone;
	head.alone=0;
	if (!alone && (!parts_ok || job!=PLAY || page!=MAIN || saving || dragging || playing_step()!=grid_step)) return 0;
	int s=ui.s,width=view_width(),W=w->w/s;
	ui.cv=cv;
	Frame p=sound_at();
	if (p>=left && p<=right && head.height) playhead(TRACK_X*s+pixel(p,width),(CLIP-10)*s,head.height);
	if (alone) return 1;
	for (int i=0;i<meter_count;i++) {
		struct vui_rect r=meters[i].r;
		vk_rrect(cv,r.x,r.y,r.w,r.h,0,meters[i].under);
		meter_bars(r,*meters[i].level);
		vwin_touched_box(w,r.x,r.y,r.w,r.h);
	}
	int x=transport_x(W);
	struct vui_rect r=box(x+248,12,94,24);
	vk_rrect(cv,r.x,r.y,r.w,r.h,0,C_FIELD);
	position_text(W);
	vwin_touched_box(w,r.x,r.y,r.w,r.h);
	r=box(cpu_x,cpu_y+4,114,24);
	vk_rrect(cv,r.x,r.y,r.w,r.h,0,C_BG);
	cpu_text();
	vwin_touched_box(w,r.x,r.y,r.w,r.h);
	return 1;
}

/* A clip's sound at the scale of the view: columns l..r-1 of the arrangement, which starts at x. */
static void clip_wave(struct clip c,int x,int l,int r,int width,int mid,int radius,uint32_t color)
{
	static struct wave_range *ranges;
	static int *top,*end,room;
	if (width>room) {
		free(ranges); free(top); free(end);
		ranges=malloc(width*sizeof *ranges); top=malloc(width*sizeof *top); end=malloc(width*sizeof *end);
		room=ranges && top && end?width:0;
		if (!room) return;
	}
	double step=(double)(right-left)/width,gain=pow(10,c.gain/20.)*radius/32768;
	if (r<=l || !wave_columns(session.sources+c.source,(double)(c.start+left-c.at),step,l,r,c.start,c.start+c.len,ranges)) return;
	for (int i=l;i<r;i++) {
		double level=gain,at=left+(i+.5)*step-c.at;
		if (c.fadein && at<c.fadein) level*=fmax(0,at)/c.fadein;
		if (c.fadeout && c.len-at<c.fadeout) level*=fmax(0,c.len-at)/c.fadeout;
		int hi=(int)fmin(radius,ranges[i].high*level),lo=(int)fmax(-radius,ranges[i].low*level);
		top[i]=mid-hi; end[i]=mid-lo+(step<WAVE_BIN?ui.s:0);
	}
	wave_fill(ui.cv,x+l,r-l,top+l,end+l,color);
}

/* What a clip is called: its title, else its recording when that is not the one of the row. */
static const char *clip_name(const struct clip *c,const char *otherwise)
{
	if (c->title[0]) return c->title;
	return DOC.sequence[c->track].instrument || c->source==DOC.own[c->track]?otherwise:session.names[c->source];
}

/* The row at a place, while one of them is held. */
static int row_at(int i)
{
	if (!row_drag) return i;
	if (i==row_to) return row_press;
	return i+(i>=row_press && i<row_to)-(i<=row_press && i>row_to);
}

static void waveform(int w,int h)
{
	int s=ui.s,width=(w-TRACK_X-TRACK_END)*s,x=TRACK_X*s,rows=lanes(h);
	int height=(h-footer(h)-CLIP)*s,lane=row_height(h),compact=lane<LANE;
	char t[96];
	int carrying=moving>=0 && moved,copying=carrying && handle==BODY && (ui.win->mods&VW_CTRL) && DOC.n<CLIPS;
	int held=!carrying?-1:copying?DOC.n:moving;     /* the clip in the hand: a copy comes after all others */
	if (!carrying && !row_drag) {
		if (selected<lane0) lane0=selected;
		if (selected>=lane0+rows) lane0=selected-rows+1;
	}
	if (lane0+rows>DOC.tracks) lane0=DOC.tracks>rows?DOC.tracks-rows:0;
	int adding=(job==IDLE || job==PLAY);
	if (button(12,RULER,90,"+ Add",1,adding && DOC.tracks<TRACKS && DOC.n<CLIPS)) add_menu();
	if (button(108,RULER,96,"Loops",0,adding && DOC.tracks<TRACKS && DOC.n<CLIPS)) {
		page=LIBRARY; refresh();
	}
	Frame span=right-left;
	if (span<1) return;
	if (zoomed) {
		Frame all=bar_length();
		int from=(int)((long double)left*width/all),to=(int)((long double)right*width/all);
		if (to-from<12*s) to=from+12*s;
		if (to>width) { from-=to-width; to=width; }
		vk_rrect(ui.cv,x,93*s,width,5*s,2.5*s,C_PANEL);
		vk_rrect(ui.cv,x+from,93*s,to-from,5*s,2.5*s,panning?C_LIGHT:C_TEXT2);
		if (vui_over(&ui,box(TRACK_X,91,w-TRACK_X-TRACK_END,9))) hint="The part in view. Drag to move   ·   F shows everything";
	}
	int beats=bar_beats(&DOC);
	long double beat=(long double)src.rate*60/DOC.bpm;
	Frame stride=1;
	if (beat*width/span<38*s) stride=beats;
	while (beat*stride*width/span<48*s && stride>=beats) stride*=2;
	Frame first=(Frame)(left/beat)/stride*stride;
	int used=DOC.tracks-lane0;
	if (used>rows) used=rows;
	for (int row=0;row<used;row++)
		vk_rrect(ui.cv,x,(CLIP+lane*row)*s,width,(lane-3)*s,3*s,C_PANEL);
	/* Close up: sixteenths, and the time when hardly a beat fits. */
	double sixteenth=(double)(beat/4*width/span);
	if (sixteenth>=16*s) for (Frame k=(Frame)(left/(beat/4));k*(beat/4)<right;k++) {
		int tick=x+pixel((Frame)llroundl(k*(beat/4)),width);
		if (k%4 && tick>=x) vk_rrect(ui.cv,tick,(CLIP-4)*s,s,(used*lane+1)*s,0,C_TILE);
	}
	if (4*sixteenth>220*s) {
		static const int steps[]={1,2,5};
		double per=1; /* milliseconds between two marks */
		for (int i=0;i<18;i++) {
			per=steps[i%3]*pow(10,i/3)*.1;
			if (per*src.rate/1000*width/span>=96*s) break;
		}
		for (Frame k=(Frame)(left*1000./src.rate/per);k*per*src.rate/1000<right;k++) {
			Frame at=llround(k*per*src.rate/1000);
			int tick=x+pixel(at,width);
			if (at<left || tick>x+width-70*s) continue;
			snprintf(t,sizeof t,per<1?"%.4f s":"%.3f s",(double)at/src.rate);
			vui_text(&ui,tick+4*s,(CLIP-20)*s,16*s,t,11*s,C_TEXT2,VK_REGULAR,90*s);
			vk_rrect(ui.cv,tick,(CLIP-8)*s,s,8*s,0,C_TEXT2);
		}
	}
	for (Frame k=first;k*beat<right;k+=stride) {
		int tick=x+pixel((Frame)llroundl(k*beat),width);
		if (tick<x) continue;
		if (k%beats) snprintf(t,sizeof t,"%lld.%d",(long long)(k/beats+1),(int)(k%beats)+1);
		else snprintf(t,sizeof t,"%lld",(long long)(k/beats+1));
		if (tick<x+width-30*s) label(tick/s+5,RULER-(4*sixteenth>220*s?5:0),80,t,k%beats?12:15,k%beats?C_TEXT2:C_TEXT);
		vk_rrect(ui.cv,tick,(CLIP-9)*s,s,(used*lane+6)*s,0,k%beats?C_TILE:C_BORDER);
	}
	int a=pixel(DOC.a,width);
	int range_start=DOC.a<left?0:a, range_end=DOC.b>right?width:pixel(DOC.b,width);
	for (int row=0;row<used;row++) {
		int id=row_at(lane0+row),top=CLIP+lane*row,ty=top*s,lh=(lane-3)*s;
		int marked=id==(row_drag?row_press:carrying?drop_row:selected);
		int enabled=job==IDLE || job==PLAY;
		struct strip *m=&DOC.mixer[id];
		struct sequence *q=&DOC.sequence[id];
		uint32_t color=VK_RGB(colors[DOC.color[id]?DOC.color[id]-1:id]);
		vk_rrect(ui.cv,12*s,ty,192*s,lh,6*s,marked?C_HOVER:C_PANEL);
		vk_rrect(ui.cv,12*s,ty,4*s,lh,2*s,color);
		if (compact) {
			if (vui_row(&ui,box(18,top,181,lane-3),0,3*s)) open_sound(id);
			if (vui_over(&ui,box(18,top,181,lane-3))) hint="Click for its sound   ·   Drag to move the row";
			int mid=top+(lane-3)/2;
			if (q->instrument) sound_icon(21,mid-8,q->instrument,16,C_TEXT);
			else icon(21,mid-8,VK_ICON_ACTIVITY,16,C_TEXT);
			label(43,mid-16,104,track_name(id),14,C_TEXT);
			level_meter(149,mid-4,48,8,levels+id,marked?C_HOVER:C_PANEL);
		} else {
			if (vui_row(&ui,box(20,top,150,29),0,3*s)) open_sound(id);
			if (vui_over(&ui,box(20,top,150,29))) hint="Click for its sound   ·   Drag to move the row";
			if (q->instrument) sound_icon(22,top+6,q->instrument,18,C_TEXT);
			else icon(22,top+6,VK_ICON_ACTIVITY,18,C_TEXT);
			label(46,top-2,122,track_name(id),15,C_TEXT);
			if (vui_row(&ui,box(170,top+1,31,27),0,4*s) && job==IDLE) {
				context_clip=-1; select_track(id);
				snprintf(rename_text,sizeof rename_text,"%.47s",track_name(id));
				rename_color=DOC.color[id];
				page=RENAME; vui_focus_next(&ui); refresh();
			}
			icon(177,top+6,VK_ICON_RENAME,16,C_TEXT2);
			if (vui_button(&ui,box(20,top+31,27,25),"M",m->mute,enabled)) {
				checkpoint(); DOC.mixer[id].mute^=1; refresh();
			}
			if (vui_button(&ui,box(50,top+31,27,25),"S",m->solo,enabled)) {
				checkpoint(); DOC.mixer[id].solo^=1; refresh();
			}
			int level=m->gain+60;
			icon(86,top+35,VK_ICON_VOLUME,16,C_TEXT2);
			if (vui_slider(&ui,box(106,top+30,92,25),&level,72) && enabled)
				adjust(10+id,&DOC.mixer[id].gain,level-60);
			if (vui_over(&ui,box(86,top+30,112,25))) hint="Track volume   ·   Open Mixer for pan and effects sends";
			level_meter(22,top+57,173,6,levels+id,marked?C_HOVER:C_PANEL);
		}
		uint32_t base_color=color;
		int inset=compact?0:18*s,radius=(lh-inset-6*s)/2,mid=ty+inset+radius+3*s;
		int ranged=id==selected && range_end>range_start && !carrying;
		if (!q->instrument) {
			if (ranged) vk_rrect(ui.cv,x+range_start,ty,range_end-range_start,lh,0,C_ACCENT);
			vk_rrect(ui.cv,x,mid,width,1,0,C_BORDER);
		}
		Frame covered=0;                        /* where the clips drawn so far end */
		for (int k=0;k<DOC.n+copying;k++) {
			int j=held<0?k:k==DOC.n+copying-1?held:k+(k>=held);     /* (the one in the hand on top) */
			struct clip c=DOC.clips[j<DOC.n?j:moving];
			if (j==held) c=dragged(c);
			if (id!=c.track) continue;
			int over=!q->instrument && c.at<covered;
			if (c.at+c.len>covered) covered=c.at+c.len;
			color=m->mute?C_BORDER:c.color?VK_RGB(colors[c.color-1]):base_color;
			if (c.at>=right || c.at+c.len<=left) continue;
			int l=c.at<=left?0:pixel(c.at,width);
			int r=c.at+c.len>=right?width:pixel(c.at+c.len,width);
			if (r-l<=s) continue;
			int chosen=j==picked || j==(carrying?held:moving) || (selected==id && DOC.a==c.at && DOC.b==c.at+c.len);
			/* Clips on top of each other both play: the lower one shines through. */
			uint32_t face=vk_blend(C_PANEL,color,chosen?172:110);
			vk_rrect(ui.cv,x+l,ty,r-l-s,lh,5*s,over?VK_RGBA(face,205):face);
			if (over) vk_rrect(ui.cv,x+l,ty+3*s,s,lh-6*s,0,C_LIGHT);
			int hovered=(j==hot_clip || j==moving) && !cut_tool && page==MAIN;
			int hold=j==moving?handle:j==hot_clip?hot_grip:BODY;
			if (q->instrument) {
				if (!compact) vk_rrect(ui.cv,x+l,ty,r-l-s,inset,4*s,color);
				if (c.pattern && r-l>30*s && !compact) {
					if (c.title[0]) snprintf(t,sizeof t,"%s",c.title);
					else snprintf(t,sizeof t,"Pattern %c",'A'+c.pattern-1);
					label((x+l)/s+8,top-7,(r-l)/s-12,t,13,C_TEXT);
				}
				pattern_preview(c,x+l,ty+inset,r-l,lh-inset,width);
				if (hovered && c.pattern && c.at+c.len<=right && r-l>12*s && hold!=EDGE_A)
					vk_rrect(ui.cv,x+r-7*s,ty+4*s,3*s,lh-8*s,s,C_TEXT);
			} else if (hovered && r-l>44*s) {
				if (c.at>=left) vk_circle(ui.cv,x+l+7*s,ty+8*s,3*s,C_TEXT);
				if (c.at+c.len<=right) vk_circle(ui.cv,x+r-8*s,ty+8*s,3*s,C_TEXT);
			}
			if (hovered && (hold==EDGE_A || (hold==EDGE_B && !c.pattern)))
				vk_rrect(ui.cv,hold==EDGE_A?x+l+3*s:x+r-7*s,ty+4*s,3*s,lh-8*s,s,C_TEXT);
			if (c.pattern) {
				Frame period=(Frame)src.rate*15*pattern_steps(&DOC,q,c.pattern-1);
				Frame start=c.start+(left>c.at?left-c.at:0);
				Frame step=start*DOC.bpm/period+1;
				for (;period*(long double)width>12*s*span*DOC.bpm;step++) {
					Frame at=c.at+(step*period+DOC.bpm/2)/DOC.bpm-c.start;
					if (at>=c.at+c.len || at>=right) break;
					int line=x+pixel(at,width);
					vk_rrect(ui.cv,line,ty+2*s,s,lh-4*s,0,vk_blend(color,C_TEXT,78));
				}
			}
			if (c.fadein && c.at>=left) {
				int end=c.at+c.fadein>right?r:pixel(c.at+c.fadein,width);
				vk_rrect(ui.cv,x+l,ty+20*s,end-l,2*s,0,C_LIGHT);
			}
			if (c.fadeout && c.at+c.len<=right) {
				int start=c.at+c.len-c.fadeout<left?l:pixel(c.at+c.len-c.fadeout,width);
				vk_rrect(ui.cv,x+start,ty+20*s,r-start,2*s,0,C_LIGHT);
			}
			if (compact && r-l>100*s) {
				if (c.title[0]) snprintf(t,sizeof t,"%s",c.title);
				else if (c.pattern) snprintf(t,sizeof t,"%c",'A'+c.pattern-1);
				else snprintf(t,sizeof t,"%s",clip_name(&c,"Audio"));
				int tw=(r-l)/s/3;
				if (tw>112) tw=112;
				vk_rrect(ui.cv,x+l,ty,tw*s,lh,3*s,vk_blend(C_PANEL,color,70));
				label((x+l)/s+4,top+(lane-35)/2,tw-8,t,13,C_TEXT);
			}
			if (chosen) vk_rrect(ui.cv,x+l,ty+lh-2*s,r-l-s,2*s,0,C_TEXT);
			if (q->instrument) continue;
			int a=ranged && range_start>l?range_start:l,b=ranged && range_end<r?range_end:r;
			if (ranged && b>a) vk_rrect(ui.cv,x+a,ty,b-a,lh,0,C_ACCENT);
			vk_rrect(ui.cv,x+l,mid,r-l-s,1,0,C_BORDER);
			if (!compact && r-l>42*s) label((x+l)/s+14,top-7,(r-l)/s-28,clip_name(&c,"Audio"),13,C_TEXT);
			clip_wave(c,x,l,r,width,mid,radius,C_TEXT);
		}
		if (q->instrument && ranged)
			vk_rrect_border(ui.cv,x+range_start,ty,range_end-range_start,lh,0,s,VK_RGBA(C_ACCENT,56),C_LIGHT);
	}
	if (page==MAIN && !cut_tool && hot_clip>=0 && hot_clip<DOC.n) {
		int kind=DOC.sequence[DOC.clips[hot_clip].track].instrument;
		hint=hot_grip==EDGE_A || (hot_grip==EDGE_B && !kind)?"Drag the edge to trim   ·   Alt: free of the grid":
		     hot_grip==EDGE_B?"Drag to shorten or repeat the region":
		     hot_grip==BODY?(kind?"Drag to move   ·   Ctrl copies   ·   Del removes":w<1130?"Drag to move, also to another row   ·   Del removes":
		                       "Drag to move, also to another row   ·   Ctrl copies   ·   Del removes   ·   Shift-drag selects"):"Drag inwards to fade";
	}
	if (carrying && refused) hint=DOC.sequence[DOC.clips[moving].track].instrument?"A region stays in the row of its patterns":
	                              "Recordings go on audio rows, not frozen ones";
	if (row_drag) hint="Let go to put the row here   ·   Esc: back";
	if (moving>=0 && moved && page==MAIN) {
		struct clip c=dragged(DOC.clips[moving]);
		Frame at=handle==EDGE_B?c.at+c.len:handle==FADE_A || handle==FADE_B?fade:c.at;
		timecode(t,sizeof t,at);
		int tag=at>=left && at<right && handle!=FADE_A && handle!=FADE_B?x+pixel(at,width):x+pixel(c.at<left?left:c.at,width);
		if (tag>x+width-84*s) tag=x+width-84*s;
		vk_rrect(ui.cv,tag,(CLIP-24)*s,84*s,20*s,5*s,C_ACCENT);
		vui_text(&ui,tag+6*s,(CLIP-24)*s,20*s,t,12*s,C_TEXT,VK_SEMIBOLD,76*s);
	}
	if (job==RECORD && used<rows) {
		label(16,CLIP+used*lane,180,"Recording",15,C_DANGER);
		int start=pixel(from<left?left:from,width);
		Frame end=sound_at();
		int finish=pixel(end>right?right:end<left?left:end,width);
		if (finish>start) vk_rrect(ui.cv,x+start,(CLIP+used*lane)*s,finish-start,(lane-6)*s,5*s,C_DANGER);
	}
	if (!ui.down && knob>=10) knob=-1;
	if (cut_tool && hover_clip>=0 && hover_clip<DOC.n) {
		int id=DOC.clips[hover_clip].track;
		int cut=x+pixel(hover_at,width);
		int top=(CLIP+(id-lane0)*lane)*s;
		if (id>=lane0 && id<lane0+rows)
			for (int i=0;i<lane*s-3*s;i+=7*s) vk_rrect(ui.cv,cut,top+i,2*s,4*s,0,C_TEXT);
	}
	Frame p=sound_at();
	if (height>(used*lane)*s && job!=RECORD) height=used*lane*s;
	if (height>(h-footer(h)-CLIP-4)*s) height=(h-footer(h)-CLIP-4)*s;    /* (the edge of the dock below is not its) */
	int cursor=x+((job==PLAY || job==RECORD)?pixel(p>right?right:p<left?left:p,width):DOC.a<left || DOC.a>right?-1-x:a);
	/* While it plays, the playhead is only where the sound is, and moving_parts puts it on top of the picture. */
	head.height=height+10*s;
	if (job==PLAY && page==MAIN && !saving && !dragging) { head.alone=1; vwin_on_top(ui.win); return; }
	head.alone=-1;                               /* (it is a part of this picture) */
	if (cursor>=x && cursor<=x+width && (job!=PLAY || (p>=left && p<=right))) playhead(cursor,(CLIP-10)*s,height+10*s);
	head.alone=0;
}

static void change_fx(int id,int value)
{
	if (adjusting!=id || id==PARAMS) {
		checkpoint();
		adjusting=id;
	}
	if (id==PARAMS) FX=DEFAULT_FX;
	else FX.v[id]=value;
	publish_fx();
	refresh();
}

static void controls(int w,int y)
{
	static const char *tabs[]={"Timing","Mix","EQ","Space","Comp"};
	static const struct control { const char *name,*unit; int min,max; } knobs[]={
		{"Speed","%",50,200},{"Pitch"," st",-12,12},{"Fine"," ct",-99,99},{"Tape","",0,1},
		{"Gain"," dB",-36,12},{"Balance","%",-100,100},{"Fade in"," ms",0,5000},{"Fade out"," ms",0,5000},
		{"Bass"," dB",-12,12},{"Mid"," dB",-12,12},{"Treble"," dB",-12,12},{"Centre"," Hz",200,2500},
		{"Reverb","%",0,100},{"Decay","%",0,90},{"Delay"," ms",30,500},{"Echo","%",0,80},
		{"Threshold"," dB",-48,0},{"Ratio",":1",1,12},{"Attack"," ms",1,100},{"Release"," ms",10,500}
	};
	int s=ui.s, col=(w-48)/4;
	vk_rrect(ui.cv,12*s,y*s,(w-24)*s,116*s,12*s,C_PANEL);
	int slot=0;
	for (int i=0;i<5;i++) {
		int group=i?FX.order[i-1]:0;
		if (button(20+i*75,y+10,70,tabs[group],tab==group,1)) { tab=group; refresh(); }
		if (tab==group) slot=i;
	}
	int active=!(FX.disabled&(1<<tab)), idle=job==IDLE && !bypass;
	if (button(400,y+10,60,active?"On":"Off",active,idle)) {
		checkpoint(); FX.disabled^=1<<tab; publish_fx(); refresh();
	}
	for (int i=0;i<2;i++) {
		int other=slot+(i?1:-1);
		if (button(466+i*46,y+10,41,i?">":"<",0,idle && slot && other>0 && other<5)) {
			checkpoint();
			FX.order[slot-1]=FX.order[other-1];
			FX.order[other-1]=tab;
			refresh();
		}
	}

	if (button(w-194,y+10,90,"Bypass",bypass,job==IDLE)) { bypass=!bypass; refresh(); }
	if (button(w-98,y+10,74,"Reset",0,job==IDLE && !bypass)) change_fx(PARAMS,0);
	int enabled=active && !bypass && (job==IDLE || job==PLAY);
	int start=24, bands=4;
	if (tab==2) {
		if (vui_button(&ui,box(22,y+48,108,28),"Regular",!FX.v[ADVANCED],enabled) && FX.v[ADVANCED])
			change_fx(ADVANCED,0);
		if (vui_button(&ui,box(22,y+80,108,28),"Advanced",FX.v[ADVANCED],enabled) && !FX.v[ADVANCED])
			change_fx(ADVANCED,1);
		start=140;
		if (FX.v[ADVANCED]) bands=EQ_BANDS;
		col=(w-start-16)/bands;
	}
	for (int i=0;i<bands;i++) {
		int advanced=tab==2 && FX.v[ADVANCED];
		int id=advanced?EQ_FIRST+i:tab*4+i, x=start+i*col;
		int editable=enabled && (id!=TAPE || job==IDLE);
		const struct control *control=&knobs[advanced?LOW:id];
		char frequency[24];
		if (advanced) {
			snprintf(frequency,sizeof frequency,"%d Hz",eq_hz[i]);
			if (2*eq_hz[i]>=src.rate) editable=0;
		}
		if (id==TAPE) {
			if (vui_button(&ui,box(x+4,y+45,col-12,28),FX.v[id]?"Tape linked":"Independent",FX.v[id],editable))
				change_fx(id,!FX.v[id]);
			if (vui_button(&ui,box(x+4,y+78,col/2-7,28),"VoidEngine",quality,editable && !FX.v[id])) {
				quality^=1; refresh();
			}
			if (vui_button(&ui,box(x+col/2,y+78,col/2-8,28),"Formants",formants,editable && quality && !FX.v[id])) {
				formants^=1; refresh();
			}
			continue;
		}
		if ((id==PITCH || id==FINE) && FX.v[TAPE]) editable=0;
		if (id==PAN && src.channels==1) editable=0;
		const char *name=advanced?frequency:control->name;
		char text[64];
		snprintf(text,sizeof text,"%s   %d%s",name,FX.v[id],control->unit);
		if (advanced) {
			label(x+5,y+39,col-6,name,12,C_TEXT2);
			snprintf(text,sizeof text,"%+d dB",FX.v[id]);
		}
		if (vui_button(&ui,box(x+2,y+(advanced?63:48),col-12,advanced?22:27),text,0,editable && job==IDLE)) {
			numeric=id; minimum=control->min; maximum=control->max;
			snprintf(value_title,sizeof value_title,"%s   (%d to %d%s)",name,minimum,maximum,control->unit);
			value_text[0]=0; page=NUMBER; vui_focus_next(&ui); refresh();
		}
		int value=FX.v[id]-control->min;
		if (vui_slider(&ui,box(x,y+(advanced?86:76),col-10,28),&value,control->max-control->min) && editable) {
			change_fx(id,value+control->min);
			if (!tab && job==PLAY) {
				if (quality) timing_preview=1;
				else { resume_at=position; resuming=cancel=1; }
			}
		}
	}
	if (!ui.down) {
		adjusting=-1;
		if (timing_preview && job==PLAY && quality) { resume_at=position; resuming=cancel=1; }
		timing_preview=0;
	}
}

static int insert_slot, curve_id, writing, painting, previous_point, previous_value;

static void curve_point(int id,int point,int value)
{
	struct strip *m=DOC.mixer+selected;
	if (!(m->enabled&(1u<<id))) {
		struct sequence *q=DOC.sequence+selected;
		int initial=id==0?100:id==1?(m->pan+100)/2:id<6?m->chain[id-2].amount:
		            id==6?DOC.sequence[selected].attack:id==7?DOC.sequence[selected].release:
		            id==8?q->lfo:id==9?q->brightness:id==10?q->cutoff:id==11?(q->tune+12)*100/24:
		            id==12?q->offset:id==13?q->shape*100/3:id==14?q->stagger*100/60:
		            id==15?q->humanize*100/40:id==16?m->send:m->room;
		memset(m->curve[id],initial,POINTS);
		m->enabled|=1u<<id;
	}
	if (painting && point!=previous_point) {
		int delta=point>previous_point?1:-1;
		for (int i=previous_point;i!=point;i+=delta)
			m->curve[id][i]=previous_value+(value-previous_value)*(i-previous_point)/(point-previous_point);
	}
	m->curve[id][point]=value;
	previous_point=point; previous_value=value;
}

static void curves(int w,int h,int top)
{
	static const char *names[]={"Volume","Pan","FX 1","FX 2","FX 3","FX 4","Attack","Release","LFO","Bright","Filter",
	                           "Tune","Start","Wave","Spacing","Human","Delay","Room"};
	int width=(w-30)/12,s=ui.s,first=curve_id<11?0:11,end=first?LANES:11;
	if (button(16+11*width,top,width-3,first?"Back":"More",0,1)) { curve_id=first?0:11; refresh(); }
	for (int i=first;i<end;i++) if (tab_button(16+(i-first)*width,top,width-3,names[i],curve_id==i)) {
		curve_id=i; refresh();
	}
	int x=TRACK_X,y=top+48,bottom=h-89,height=bottom-y,span=w-x-TRACK_END;
	struct strip *m=DOC.mixer+selected;
	int on=m->enabled&(1u<<curve_id);
	label(18,y,180,track_name(selected),15,C_TEXT);
	if (toggle(18,y+35,175,"Record moves",writing,1)) { writing^=1; refresh(); }
	if (button(18,y+75,175,"Clear lane",0,on && (job==IDLE || job==PLAY))) {
		checkpoint(); DOC.mixer[selected].enabled&=~(1u<<curve_id); refresh(); return;
	}
	vk_rrect(ui.cv,x*s,y*s,span*s,height*s,5*s,C_PANEL);
	for (int i=1;i<16;i++) vk_rrect(ui.cv,(x+i*span/16)*s,y*s,s,height*s,0,i%4?C_TILE:C_BORDER);
	if (on) for (int i=1;i<POINTS;i++) {
		int a=bottom-height*m->curve[curve_id][i-1]/100,b=bottom-height*m->curve[curve_id][i]/100;
		vk_line(ui.cv,(x+(i-1)*span/(POINTS-1))*s,a*s,(x+i*span/(POINTS-1))*s,b*s,2*s,C_LIGHT);
	}
	else label(x+16,y+12,span-32,"Drag to draw across the song",15,C_TEXT);
	if (DOC.length>0 && job==PLAY) {
		int head=x+(int)((long double)position*span/DOC.length);
		vk_rrect(ui.cv,head*s,y*s,2*s,height*s,0,C_TEXT);
	}
	if (page==MAIN && (job==IDLE || job==PLAY) && (ui.down || ui.click) && vui_over(&ui,box(x,y,span,height))) {
		if (!painting) checkpoint();
		int pt=(int)lround((ui.mx/(double)s-x)*(POINTS-1)/span);
		int val=(int)lround((bottom-ui.my/(double)s)*100/height);
		if (pt>=0 && pt<POINTS && val>=0 && val<=100) {
			curve_point(curve_id,pt,val);
			painting=1;
			if (ui.press || ui.click) refresh();
			else if (job==PLAY) send_mix();
		}
	}
	if (!ui.down) painting=0;
}

static void adjust(int id,int *v,int value)
{
	int offset=(int)((char *)v-(char *)&DOC);
	if (knob!=id) { checkpoint(); knob=id; }
	int lane=id>=110 && id<114?id-108:id>=100 && id<=106?id-94:id==8?14:id==9?15:id==60+selected?16:id==70+selected || id==7?17:id==6 && DOC.sequence[selected].instrument>BEAT_TRACK?9:
	         id==50+selected?1:(id==40+selected || id==10+selected)?0:-1;
	if (writing && job==PLAY && DOC.length && lane>=0) {
		int point=fmin(POINTS-1,(double)position*(POINTS-1)/DOC.length);
		int amount=lane==0?fmin(100,100*pow(10,value/20.)):lane==1?(value+100)/2:
		           lane==11?(value+12)*100/24:lane==14?value*100/60:lane==15?value*100/40:value;
		curve_point(lane,point,amount); curve_id=lane;
	} else *(int *)((char *)&DOC+offset)=value;
	refresh();
}

static void slider(int id,int x,int y,int width,const char *name,int *val,int min,int max)
{
	char text[64];
	snprintf(text,sizeof text,"%s   %d",name,*val);
	label(x+6,y,width-8,text,13,C_TEXT);
	int value=*val-min;
	if (vui_slider(&ui,box(x,y+30,width,28),&value,max-min) && (job==IDLE || (id!=3 && job==PLAY)))
		adjust(id,val,value+min);
}

static void strip_slider(int id,int x,int y,int width,const char *name,int *val,int min,int max)
{
	char text[64];
	snprintf(text,sizeof text,"%s  %d",name,*val);
	label(x+4,y-5,width-6,text,13,C_TEXT);
	int n=*val-min;
	if (vui_slider(&ui,box(x,y+19,width,20),&n,max-min) && (job==IDLE || job==PLAY))
		adjust(id,val,n+min);
}

static void rack(int w,int y)
{
	static const char *names[]={"Remove","Bitcrush","Tape drive","Filter","Tilt EQ","Compress","Delay","Room","Chorus","Wow"};
	static const char *waves[]={"Original","Sine","Square","Saw"};
	struct strip *m=DOC.mixer+selected;
	struct sequence *q=DOC.sequence+selected;
	int active=job==IDLE || job==PLAY;
	int width=(w-42)/10;
	for (int i=0;i<=WOW;i++) if (button(20+i*width,y,width-3,names[i],0,active)) {
		checkpoint();
		DOC.mixer[selected].chain[insert_slot]=(struct unit){i,i?45:0,0};
		refresh(); return;
	}
	int col=(w-36)/4;
	for (int j=0;j<SLOTS;j++) {
		struct unit *u=m->chain+j;
		int x=18+j*col;
		char name[64];
		snprintf(name,sizeof name,"%d  %s",j+1,u->kind?names[u->kind]:"Add effect");
		if (tab_button(x,y+40,col-6,name,j==insert_slot)) { insert_slot=j; refresh(); }
		if (!u->kind) continue;
		strip_slider(110+j,x,y+81,col-7,"Amount",&u->amount,0,100);
		if (button(x,y+125,col-92,"Bypass",u->bypass,active)) {
			checkpoint(); DOC.mixer[selected].chain[j].bypass^=1; refresh(); return;
		}
		for (int d=-1;d<=1;d+=2) if (button(x+col-(d<0?87:45),y+125,38,d<0?"<":">",0,active && j+d>=0 && j+d<SLOTS)) {
			checkpoint(); struct strip *next=DOC.mixer+selected;
			struct unit temp=next->chain[j]; next->chain[j]=next->chain[j+d]; next->chain[j+d]=temp;
			insert_slot=j+d; refresh(); return;
		}
	}
	if (button(18,y+166,124,"Automation",0,1)) { panel=CURVES; refresh(); }
	if (button(147,y+166,115,"Lofi preset",0,active)) {
		checkpoint(); struct unit preset[SLOTS]={{LOWPASS,30},{SATURATE,40},{WOW,30},{CRUSH,40}};
		memcpy(DOC.mixer[selected].chain,preset,sizeof preset); refresh(); return;
	}
	if (button(267,y+166,118,"Wide keys",0,active)) {
		checkpoint(); struct unit preset[SLOTS]={{TONE_EQ,60},{CHORUS,47},{TAP_DELAY,20},{AMBIENCE,30}};
		memcpy(DOC.mixer[selected].chain,preset,sizeof preset); refresh(); return;
	}
	if (q->instrument>BEAT_TRACK && !q->patch) for (int i=0;i<4;i++) {
		if (button(400+i*115,y+166,110,waves[i],q->shape==i,active)) {
			checkpoint();
			if (writing && job==PLAY && DOC.length) {
				curve_point(13,fmin(POINTS-1,(double)position*(POINTS-1)/DOC.length),i*100/3);
				curve_id=13;
			} else DOC.sequence[selected].shape=i;
			refresh(); return;
		}
	}
	int cell=(w-36)/6;
	strip_slider(104,18,y+206,cell-4,"Filter",&q->cutoff,0,100);
	if (q->instrument>BEAT_TRACK) {
		strip_slider(100,18+cell,y+206,cell-4,"Attack",&q->attack,0,100);
		strip_slider(101,18+2*cell,y+206,cell-4,"Release",&q->release,0,100);
		strip_slider(102,18+3*cell,y+206,cell-4,"LFO",&q->lfo,0,100);
		strip_slider(105,18+4*cell,y+206,cell-4,"Tune",&q->tune,-12,12);
		if (q->patch) strip_slider(106,18+5*cell,y+206,cell-4,"Start",&q->offset,0,100);
	}
	if (!ui.down) knob=-1;
}

static void mixer(int w,int y)
{
	int s=ui.s, col=(w-24)/(DOC.tracks+1);
	if (col>286) col=286;
	for (int i=0;i<=DOC.tracks;i++) {
		int main=i==DOC.tracks, x=16+i*col, width=col-12;
		struct strip *m=&DOC.mixer[i];
		uint32_t color=main?C_LIGHT:VK_RGB(colors[DOC.color[i]?DOC.color[i]-1:i]);
		vk_rrect(ui.cv,(x-4)*s,y*s,(col-5)*s,242*s,8*s,main?C_HOVER:C_PANEL);
		vk_rrect(ui.cv,x*s,y*s,width*s,4*s,2*s,color);
		label(x+5,y+5,width-9,main?"Master":track_name(i),15,C_TEXT);
		level_meter(x,y+37,width,9,main?&master_level:levels+i,main?C_HOVER:C_PANEL);
		strip_slider(40+i,x,y+50,width,"Volume",main?&DOC.master:&m->gain,-60,12);
		if (main) {
			strip_slider(90,x,y+92,width,"Delay",&DOC.returns[0],-60,12);
			strip_slider(91,x,y+132,width,"Room",&DOC.returns[1],-60,12);
			if (button(x,y+181,width,"Effects",0,1)) { panel=EFFECTS; refresh(); }
			continue;
		}
		if (vui_row(&ui,box(x,y+4,width,32),0,4*s)) {
			select_track(i); advanced_track[i]=advanced=1; panel=RACK; refresh(); return;
		}
		if (src.channels==2) strip_slider(50+i,x,y+90,width,"Pan",&m->pan,-100,100);
		strip_slider(60+i,x,y+130,width,"Delay",&m->send,0,100);
		strip_slider(70+i,x,y+170,width,"Room",&m->room,0,100);
		int enabled=job==IDLE || job==PLAY;
		if (vui_button(&ui,box(x,y+212,width/2-2,25),"M",m->mute,enabled)) {
			checkpoint(); DOC.mixer[i].mute^=1; refresh();
		}
		if (vui_button(&ui,box(x+width/2+2,y+212,width/2-2,25),"S",m->solo,enabled)) {
			checkpoint(); DOC.mixer[i].solo^=1; refresh();
		}
	}
	if (!ui.down) knob=-1;
}

static struct sequence *track_sequence(void)
{
	return !mode && DOC.sequence[selected].instrument?&DOC.sequence[selected]:NULL;
}

static void set_pattern(int i)
{
	bank=i; pattern_page=step_cursor=0;
	int j=clip_at(DOC.a);
	if (j>=0 && DOC.sequence[selected].instrument && DOC.clips[j].pattern!=i+1 && (job==IDLE || job==PLAY)) {
		checkpoint();
		DOC.clips[j].pattern=i+1;
	}
	refresh();
}

static void quantize(int group)
{
	int base=bank*PATTERN_STEPS, steps=pattern_steps(&DOC,&DOC.sequence[selected],bank);
	struct sequence old=DOC.sequence[selected];
	checkpoint();
	struct sequence *q=DOC.sequence+selected;
	if (steps<PATTERN_STEPS) q->ties[base+steps]=0;
	for (int i=base;i<base+steps;i++) q->steps[i]=q->ties[i]=q->velocity[i]=0;
	for (int i=base;i<base+steps;i++) {
		int at=i-(i-base)%group;
		for (uint64_t notes=old.steps[i]&~old.ties[i];notes;notes&=notes-1) {
			uint64_t bit=notes&-notes;
			q->steps[at]|=bit; q->ties[at]&=~bit;
			if (old.velocity[i]>q->velocity[at]) q->velocity[at]=old.velocity[i];
			for (int n=1;i+n<base+steps && (old.ties[i+n]&bit);n++) {
				q->steps[at+n]|=bit;
				q->ties[at+n]|=bit;
			}
		}
	}
	refresh();
}


static const char *scales[]={"Off","Major","Minor"};
static const char *chords[]={"Single","Major","Minor"};
static const char *zoom_names[]={"Fit","Large","Wide"};
static void roll_options(int w,int h)
{
	int y=h-76;
	if (choice==4) {
		for (int i=2;i<=4;i++) {
			char text[16]; snprintf(text,sizeof text,"%d/4",i);
			if (button(20+120*(i-2),y,114,text,bar_beats(&DOC)==i,1)) {
				page=MAIN; tempo(DOC.bpm,i); refresh();
			}
		}
		if (button(w-115,y,98,"Cancel",0,1)) action(KEY_ESC);
		return;
	}
	if (choice==3) {
		int width=(w-140)/12;
		for (int k=0;k<12;k++) if (button(18+width*k,y,width-4,roots[k],DOC.tonic==k,1)) {
			checkpoint(); DOC.tonic=k; page=MAIN; refresh();
		}
		if (button(w-115,y,98,"Cancel",0,1)) action(KEY_ESC);
		return;
	}
	const char **names=choice==0?scales:choice==1?chords:zoom_names;
	const char *titles[]={"Lock notes to scale","Stamp notes or triads","Key size"};
	int n=choice==1 && scale_lock?2:3;
	int value=choice==0?scale_lock:choice==1?chord:choice==2?grid_zoom:-1;
	vk_rrect(ui.cv,12*ui.s,y*ui.s,(w-24)*ui.s,35*ui.s,5*ui.s,C_PANEL);
	label(24,y,236,titles[choice],14,C_TEXT);
	for (int i=0;i<n;i++) {
		const char *text=choice==1 && scale_lock && i?"Scale triad":names[i];
		if (button(260+i*138,y,132,text,value==i,1)) {
			if (!choice) { scale_lock=i; if (i && chord) chord=1; }
			else if (choice==1) chord=i;
			else grid_zoom=i;
			page=MAIN; refresh();
		}
	}
	if (button(w-119,y,99,"Cancel",0,1) || (ui.press && !vui_over(&ui,box(12,y,w-24,35)))) {
		page=MAIN; refresh();
	}
}

static const char *pads[]={"Kick","Snare","Closed hat","Clap","Open hat","Percussion"};

static void choose_patch(int kind);
/* What a pad can play: the drums, then the recordings of the song. */
static int pad_sounds(int list[PADS+SOURCES])
{
	int recorded[SOURCES],m=project_list(&session,&DOC,recorded),n=0;
	while (n<PADS) { list[n]=n; n++; }
	for (int i=0;i<m;i++) if (recorded[i]>=0) list[n++]=PADS+recorded[i];
	return n;
}

static void pad_controls(int x,int top,int active)
{
	int s=ui.s,p=drum_pad;
	struct sequence *q=DOC.sequence+selected;
	int list[PADS+SOURCES],n=pad_sounds(list);
	if (pad_page*3>=n) pad_page=0;
	vk_rrect(ui.cv,x*s,(top+37)*s,241*s,185*s,7*s,C_BG);
	char title[48];
	snprintf(title,sizeof title,"Pad %d   ·   Sound",p+1);
	label(x+9,top+36,121,title,14,C_TEXT);
	if (vui_button(&ui,box(x+126,top+40,30,24),"<",0,pad_page>0)) { pad_page--; refresh(); }
	if (vui_button(&ui,box(x+160,top+40,30,24),">",0,(pad_page+1)*3<n)) { pad_page++; refresh(); }
	if (vui_row(&ui,box(x+199,top+37,36,31),0,4*s)) { pad_open=0; refresh(); }
	icon(x+207,top+43,VK_ICON_CLOSE,17,C_TEXT);
	for (int i=0;i<3 && i+pad_page*3<n;i++) {
		int sound=list[i+pad_page*3],y=top+69+30*i;
		int on=q->pad_sound[p]?q->pad_sound[p]==sound+1:sound==p;
		int apply=vui_button(&ui,box(x+7,y,139,27),sound<PADS?pads[sound]:recording_name(sound-PADS),on,active);
		if (vui_button(&ui,box(x+150,y,83,27),"Listen",0,active) || apply) {
			if (sound>=PADS && !cache_hit(&session,sound-PADS)) {
				strcpy(message,"Could not read the sample."); refresh(); return;
			}
			struct sequence test=*q;
			test.lane_patch[p]=0; test.lane_pcm[p]=NULL;
			test.pad_sound[p]=sound+1;
			if (apply) { checkpoint(); DOC.sequence[selected]=test; refresh(); }
			audition_note(&test,1ULL<<p);
		}
	}
	if (patch_count && vui_button(&ui,box(x+8,top+7,100,26),"Kit sample",0,active)) {
		choose_patch(0); swap_pad=p;
	}
	strip_slider(82,x+115,top-3,115,"Swing",&q->lane_swing[p],0,60);
	strip_slider(80,x+8,top+165,106,"Volume",&q->pad_gain[p],-60,12);
	strip_slider(81,x+123,top+165,106,"Pitch",&q->pad_pitch[p],-12,12);
}

static void toggle_note(struct sequence *q,int k,uint64_t hit)
{
	int start=k-k%PATTERN_STEPS;
	int remove=(q->steps[k]&hit)==hit;
	for (uint64_t notes=hit;notes;notes&=notes-1) {
		uint64_t bit=notes&-notes;
		if (remove) {
			int first=k;
			while (first>start && (q->ties[first]&bit)) first--;
			q->steps[first]&=~bit;
			for (int j=first+1;j<start+PATTERN_STEPS && (q->ties[j]&bit);j++) {
				q->steps[j]&=~bit;
				q->ties[j]&=~bit;
			}
		} else {
			q->steps[k]|=bit;
			q->ties[k]&=~bit;
		}
	}
	if (!remove) audition_note(q,hit);
}

static void choose_patch(int kind)
{
	static const int category[]={0,8,2,7,2,4,2,4,5,6};
	swap_pad=-1; add_kind=kind;
	int instrument=kind?kind:DOC.sequence[selected].instrument;
	filter=category[instrument];
	patch_page=0; query[0]=0;
	page=patch_count?PATCHES:SOUNDS;
	refresh();
}

static void play_patch(struct patch *p,int apply)
{
	if (!map_patch(p)) { page=MAIN; strcpy(message,"Sample file unavailable."); refresh(); return; }
	int drum=percussion(p);
	if (swap_pad>=0) {
		struct sequence test=DOC.sequence[selected];
		test.lane_patch[swap_pad]=p->id; test.lane_pcm[swap_pad]=p->pcm;
		test.pad_sound[swap_pad]=0;
		if (apply) {
			checkpoint(); DOC.sequence[selected]=test; page=MAIN; refresh();
		}
		audition_note(&test,1ULL<<swap_pad); return;
	}
	int kind=drum?BEAT_TRACK:!strcmp(p->category,"Bass")?BASS_TRACK:PIANO_TRACK;
	if (apply) {
		stop_preview();
		if (add_kind) {
			int before=DOC.tracks;
			add_instrument(kind,-1);
			if (before==DOC.tracks) return;
		} else checkpoint();
		struct sequence *q=DOC.sequence+selected;
		q->patch=p->id; q->samples=p->pcm; q->kit=0;
		p->recent=++recent; save_bank_prefs();
		page=MAIN; refresh(); return;
	}
	struct sequence test={0};
	int base=bank*PATTERN_STEPS;
	if (DOC.tracks && DOC.sequence[selected].instrument &&
	    drum==(DOC.sequence[selected].instrument==BEAT_TRACK)) test=DOC.sequence[selected];
	uint64_t notes=0;
	int length=pattern_steps(&DOC,&test,bank);
	for (int i=0;i<length;i++) notes|=test.steps[base+i];
	if (!notes) {
		seed_loop(&test,drum?0:kind==BASS_TRACK?3:2);
		test.instrument=kind;
	} else if (base) {
		memmove(test.steps,test.steps+base,PATTERN_STEPS*sizeof *test.steps);
		memmove(test.ties,test.ties+base,PATTERN_STEPS*sizeof *test.ties);
		memmove(test.velocity,test.velocity+base,PATTERN_STEPS);
		test.length[0]=length;
	}
	test.patch=p->id; test.samples=p->pcm; test.kit=0;
	audition_note(&test,0);
}

static void patch_browser(int w,int h)
{
	int y=h-290,s=ui.s;
	vk_rrect(ui.cv,12*s,y*s,(w-24)*s,282*s,9*s,C_PANEL);
	label(24,y+4,150,add_kind?"Add a track":"Choose sound",16,C_TEXT);
	char before[64]; strcpy(before,query);
	vui_search(&ui,box(178,y+4,226,34),query,sizeof query,"Search sounds",NULL);
	if (strcmp(before,query)) { patch_page=0; refresh(); }
	if (button(w-112,y+4,94,"Close",0,1)) action(KEY_ESC);
	if (!add_kind && button(w-238,y+4,118,"Built-in",0,1)) { page=SOUNDS; refresh(); }
	int width=(w-72)/12,bx=20;
	for (int i=0;i<12;i++) {
		int size=width+(i==10?32:0);
		if (tab_button(bx,y+41,size-3,groups[i],filter==i)) { filter=i; patch_page=0; refresh(); }
		bx+=size;
	}
	struct patch *matches[PATCH_LIMIT];
	int n=0;
	for (int i=0;i<patch_count;i++) {
		struct patch *p=patches+i;
		if (!add_kind && percussion(p)!=(DOC.sequence[selected].instrument==BEAT_TRACK)) continue;
		if (filter==10 && !p->favourite) continue;
		if (filter==11 && !p->recent) continue;
		if (filter>0 && filter<10 && strcmp(groups[filter],p->category)) continue;
		if (*query && !strcasestr(p->name,query) && !strcasestr(p->category,query)) continue;
		int k=n++;
		while (filter==11 && k && matches[k-1]->recent<p->recent) { matches[k]=matches[k-1]; k--; }
		matches[k]=p;
	}
	if (patch_page*4>=n) patch_page=n?(n-1)/4:0;
	if (!n) label(24,y+98,w-60,"No matches. Choose All or clear the search.",15,C_TEXT);
	for (int i=0;i<4 && 4*patch_page+i<n;i++) {
		struct patch *p=matches[4*patch_page+i];
		int top=y+80+i*39;
		if (button(22,top,w-392,p->name,0,1)) play_patch(p,0);
		label(w-360,top,90,p->category,14,C_TEXT);
		if (button(w-270,top,80,"Listen",0,1)) play_patch(p,0);
		if (button(w-184,top,76,p->favourite?"Liked":"Like",p->favourite,1)) {
			p->favourite^=1; save_bank_prefs(); refresh();
		}
		if (button(w-102,top,78,add_kind?"Add":"Use",1,1)) { play_patch(p,1); return; }
	}
	char line[128];
	snprintf(line,sizeof line,"%d sounds   ·   Page %d of %d   ·   Click a name to listen",n,patch_page+1,n?(n+3)/4:1);
	label(24,y+240,w-230,line,14,C_TEXT);
	if (button(w-199,y+240,82,"Prev",0,patch_page>0)) { patch_page--; refresh(); }
	if (button(w-111,y+240,89,"Next",0,4*patch_page+4<n)) { patch_page++; refresh(); }
}

/* The column of the open grid that sounds now, -1 without one. */
static int playing_step(void)
{
	if (job!=PLAY || collapsed || (panel!=BEATS && panel!=ROLL && panel!=AUTOMATION)) return -1;
	Frame p=sound_at();
	int j=clip_at(p);
	if (track_sequence() && j>=0 && panel!=AUTOMATION) {
		struct clip c=DOC.clips[j];
		return sequence_step(&DOC,&c,c.start+p-c.at,src.rate,NULL)%PATTERN_STEPS-pattern_page*STEPS;
	}
	return p*DOC.bpm/(src.rate*15)%STEPS;
}

static void grid(int w,int h)
{
	static const char *notes[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
	struct sequence *seq=track_sequence();
	int top=h-footer(h),bottom=h-76,s=ui.s;
	int active=job==IDLE || job==PLAY;
	if (!seq && bank>=BANKS) bank=0;
	int steps=seq?pattern_steps(&DOC,seq,bank):STEPS;
	if (pattern_page*STEPS>=steps || steps<=STEPS || panel==AUTOMATION) pattern_page=0;
	int count=panel==AUTOMATION?STEPS:steps-pattern_page*STEPS;
	if (count>STEPS) count=STEPS;
	int rows=panel==BEATS?(seq?PADS:DRUMS):panel==ROLL?13:9;
	if (panel==ROLL && seq) {
		int fit_rows=(bottom-top-88)/(grid_zoom==1?24:grid_zoom==2?10:13);
		rows=24;
		if (fit_rows<1) fit_rows=1;
		if (rows>fit_rows) rows=fit_rows;
		if (pitch_base+rows>PITCHES) pitch_base=PITCHES-rows;
	}
	int dock=seq && panel==BEATS && pad_open;
	int cell=(w-TRACK_X-16-(dock?254:0))/(steps>STEPS?STEPS:count);
	int rh=(bottom-top-(seq && panel!=AUTOMATION?88:58))/rows;
	int id=mode?TRACKS:selected;
	if (rh>42) rh=42;
	int current=playing_step();
	vk_rrect(ui.cv,12*s,top*s,(w-24)*s,(bottom-top)*s,8*s,C_PANEL);
	label(22,top+2,panel==AUTOMATION?180:90,panel==AUTOMATION?"Volume automation":panel==ROLL?"Piano roll":"Beats",16,C_TEXT);
	if (panel!=AUTOMATION) {
		int offset=seq && bank>=BANKS?BANKS:0;
		for (int i=offset;i<offset+BANKS;i++) {
			char t[]={(char)('A'+i),0};
			if (vui_button(&ui,box(TRACK_X+(i-offset)*32,top+3,30,29),t,i==bank,active)) set_pattern(i);
		}
		if (seq) {
			if (vui_button(&ui,box(TRACK_X+130,top+3,47,29),offset?"A–D":"E–H",0,active))
				set_pattern(offset?0:BANKS);
			int x=TRACK_X+184;
			char t[64];
			if (panel==ROLL) {
				const char *names[]={scales[scale_lock],scale_lock && chord?"Scale":chords[chord],zoom_names[grid_zoom]};
				const char *titles[]={"Scale lock","Chord","Key size"};
				int sizes[]={162,116,118};
				for (int j=0;j<3;j++) {
					snprintf(t,sizeof t,"%s  %s",titles[j],names[j]);
					if (button(x,top,sizes[j]-5,t,!j && scale_lock,active)) { choice=j; page=OPTIONS; refresh(); }
					x+=sizes[j];
				}
				if (button(x,top,87,"Align",0,active && snap>1)) quantize(snap==2?2:snap==3?4:4*bar_beats(&DOC));
				if (vui_over(&ui,box(x,top,87,34))) hint="Align note starts to the timeline grid. Choose 1/8, Beat or Bar first.";
			} else {
				struct patch *kit=lookup(seq->patch);
				snprintf(t,sizeof t,"Kit  %.54s",kit?kit->name:kits[seq->kit]);
				if (button(x,top,130,t,0,active)) choose_patch(0);
				snprintf(t,sizeof t,"Swing  %d%%",seq->swing);
				if (!dock) label(x+143,top,96,t,14,C_TEXT);
				int val=seq->swing;
				if (!dock && vui_slider(&ui,box(x+239,top,156,32),&val,60) && active)
					adjust(6,&seq->swing,val);
				if (dock) pad_controls(w-260,top,active);
			}
			snprintf(t,sizeof t,"%d steps",steps);
			if (vui_button(&ui,box(113,top+3,91,29),t,0,active)) {
				minimum=1; maximum=PATTERN_STEPS; numeric=PARAMS+1;
				strcpy(value_title,"Pattern length   ·   1 to 64 steps");
				value_text[0]=0; page=NUMBER; vui_focus_next(&ui); refresh();
			}
			if (steps>STEPS) {
				snprintf(t,sizeof t,"Steps %d–%d  >",pattern_page*16+1,pattern_page*16+count);
				if (vui_button(&ui,box(23,top+33,175,21),t,0,1)) {
					pattern_page=(pattern_page+1)%((steps+15)/16); refresh();
				}
			}
		} else {
			for (int i=0;i<BARS;i++) {
				char text[]={(char)('1'+i),' ',(char)('A'+DOC.bars[i]),0};
				if (button(390+i*56,top,52,text,0,active)) { checkpoint(); DOC.bars[i]=bank; refresh(); }
			}
		}
	}
	if (seq && panel!=AUTOMATION) {
		label(24,bottom-33,160,"Velocity",15,C_TEXT);
		if (panel==ROLL && steps<=STEPS) label(24,top+28,182,"Scroll for octaves",14,C_TEXT);
	}
	for (int col=0;col<count;col++) {
		char text[32];
		int x=TRACK_X+col*cell, k=bank*(seq?PATTERN_STEPS:STEPS)+pattern_page*STEPS+col;
		snprintf(text,sizeof text,"%d",pattern_page*STEPS+col+1);
		vui_text(&ui,(x+5)*s,(top+34)*s,20*s,text,12*s,col==current?C_LIGHT:C_TEXT2,VK_REGULAR,cell*s);
		for (int row=0;row<rows;row++) {
			int y=top+55+row*rh;
			int pitch=(seq?pitch_base:0)+rows-row-1;
			int bit=panel==ROLL?DRUMS+pitch:row;
			int black=panel==ROLL && notes[pitch%12][1];
			if (!col) {
				if (panel==ROLL) {
					snprintf(text,sizeof text,"%s%d",notes[pitch%12],(seq?seq->octave:4)+pitch/12);
					if (vui_row(&ui,box(20,y,180,rh),0,1) && seq) audition_note(seq,stamp(pitch));
					vk_rrect(ui.cv,74*s,y*s,123*s,rh*s,0,VK_RGB(0xdadfe7));
					if (black) vk_rrect(ui.cv,74*s,y*s,76*s,rh*s,2*s,VK_RGB(0x20232c));
					else vk_rrect(ui.cv,74*s,(y+rh-1)*s,123*s,s,0,VK_RGB(0x84909e));
					if (scale_lock && in_scale(pitch)) vk_circle(ui.cv,185*s,(y+rh/2)*s,3*s,VK_RGB(0x057052));
				} else if (panel==BEATS) {
					int sound=seq && seq->pad_sound[row]?seq->pad_sound[row]-1:row;
					snprintf(text,sizeof text,"%.22s",sound<PADS?pads[sound]:recording_name(sound-PADS));
					if (seq) {
						if (vui_row(&ui,box(18,y,181,rh-1),0,4*s) && active) {
							pad_open=!pad_open || drum_pad!=row;
							int list[PADS+SOURCES],n=pad_sounds(list);
							drum_pad=row; pad_page=0;
							for (int i=0;i<n;i++) if (list[i]==sound) pad_page=i/3;
							refresh();
						}
						icon(173,y+(rh-16)/2,VK_ICON_SETTINGS,16,dock && row==drum_pad?C_LIGHT:C_TEXT);
					}
				}
				else snprintf(text,sizeof text,"%d%%",100-row*12);
				if (rh>=12 || !black) vui_text(&ui,25*s,y*s,rh*s,text,(rh<15?11:14)*s,C_TEXT,VK_REGULAR,145*s);
			}
			uint64_t mask=seq?seq->steps[k]:DOC.steps[k];
			int on=panel==AUTOMATION?DOC.mixer[id].automation[col]==-row*12:!!(mask&(1ULL<<bit));
			struct vui_rect r=box(x,y,cell-3,rh-2);
			int tapped=vui_row(&ui,r,0,3*s);
			uint32_t fill=black?C_FIELD:C_TILE;
			if (seq && panel==ROLL && scale_lock && in_scale(pitch)) fill=vk_blend(C_TILE,VK_RGB(0x319d83),68);
			if (on) fill=panel==BEATS?VK_RGB(0xc27b43):VK_RGB(0x398a75);
			vk_rrect(ui.cv,r.x,r.y,r.w,r.h,3*s,fill);
			if (on && seq && panel==ROLL) {
				uint64_t bitmask=1ULL<<bit;
				int held=k%PATTERN_STEPS+1<steps && (seq->ties[k+1]&bitmask);
				if (held && col+1<count)
					vk_rrect(ui.cv,r.x+r.w-4*s,r.y,11*s,r.h,0,fill);
				if (seq->ties[k]&bitmask && col)
					vk_rrect(ui.cv,r.x-3*s,r.y,7*s,r.h,0,fill);
				if (!held || col+1==count) {
					vk_rrect(ui.cv,r.x+r.w-6*s,r.y+2*s,2*s,r.h-4*s,s,C_TEXT);
					if (active && page==MAIN && stretching<0 && ui.press && ui.down && vui_over(&ui,box(x+cell-14,y,14,rh))) {
						checkpoint();
						stretch_first=k;
						while (stretch_first%PATTERN_STEPS && (seq->ties[stretch_first]&bitmask)) stretch_first--;
						stretch_end=stretching=k;
						stretch_bit=bit; stretch_width=cell*s; stretch_x=ui.mx;
						refresh(); return;
					}
				}
			}
			if (tapped && active) {
				checkpoint();
				if (panel==AUTOMATION) DOC.mixer[id].automation[col]=-row*12;
				else if (seq) {
					uint64_t hit=panel==ROLL?stamp(pitch):1ULL<<row;
					toggle_note(&DOC.sequence[selected],k,hit);
					step_cursor=pattern_page*STEPS+col;
				} else DOC.steps[k]^=1u<<bit;
				refresh();
			}
			if (col==current || (col%4==0 && !on)) vk_rrect(ui.cv,x*s,y*s,2*s,(rh-2)*s,0,col==current?C_TEXT:C_BORDER);
		}
		if (seq && panel!=AUTOMATION) {
			int vel=seq->velocity[k]?seq->velocity[k]:100;
			int height=vel*26/127;
			vk_rrect(ui.cv,x*s,(bottom-height-4)*s,(cell-4)*s,height*s,2*s,seq->steps[k]?C_LIGHT:C_BORDER);
			if (vui_row(&ui,box(x,bottom-32,cell-3,31),0,2*s) && active) {
				int value=(bottom-ui.my/s-3)*127/28;
				checkpoint();
				DOC.sequence[selected].velocity[k]=value<1?1:value>127?127:value;
				refresh();
			}
		}
	}
	if (!ui.down) knob=-1;
}

static void simple_controls(int w,int y)
{
	int id=selected,col=(w-48)/3;
	vk_rrect(ui.cv,12*ui.s,(y-6)*ui.s,(w-24)*ui.s,102*ui.s,10*ui.s,C_PANEL);
	struct sequence *q=&DOC.sequence[id];
	char text[96];
	int enabled=job==IDLE || job==PLAY;
	label(24,y,col-12,track_name(id),16,C_TEXT);
	if (q->instrument) {
		snprintf(text,sizeof text,"%s   %s",q->instrument==BEAT_TRACK?"Choose kit":"Choose sound",
		         q->instrument==BEAT_TRACK?kits[q->kit]:instruments[q->instrument]);
		struct patch *patch=lookup(q->patch);
		if (patch) snprintf(text,sizeof text,"Sound   %.80s",patch->name);
		if (button(24,y+44,col-14,text,0,enabled)) {
			choose_patch(0);
		}
	} else label(24,y+43,col-10,"Audio track",14,C_TEXT2);
	if (q->instrument==BEAT_TRACK) slider(6,24+col,y+17,col-10,"Swing %",&q->swing,0,60);
	else if (q->instrument) slider(6,24+col,y+17,col-10,"Brightness",&q->brightness,0,100);
	else if (src.channels==2) slider(6,24+col,y+17,col-10,"Pan",&DOC.mixer[id].pan,-100,100);
	slider(7,24+2*col,y+17,col-10,"Space",&DOC.mixer[id].room,0,100);
	if (patch_count && q->instrument>BEAT_TRACK) {
		const char *direction[]={"Off","Down","Up"};
		label(24,y+91,col-10,"Strum",14,C_TEXT);
		for (int i=0;i<3;i++) if (button(24+i*(col/3),y+121,col/3-5,direction[i],i==q->strum,enabled)) {
			checkpoint(); DOC.sequence[id].strum=i;
			if (!DOC.sequence[id].stagger) DOC.sequence[id].stagger=16;
			refresh();
		}
		slider(8,24+col,y+101,col-10,"Spacing ms",&q->stagger,0,60);
		slider(9,24+2*col,y+101,col-10,"Humanize %",&q->humanize,0,40);
	}
	if (!ui.down) knob=-1;
}

static void record(void)
{
	if (job==RECORD) cancel=1;
	else if (job==IDLE && DOC.tracks<TRACKS && DOC.n<CLIPS) {
		page=MAIN;
		start(RECORD,DOC.a,DOC.a);
	}
}

static void toggle_midi(void)
{
	if (midi_fd>=0) midi_close();
	else {
		midi_fd=midi_input_open();
		if (midi_fd<0 || vwin_watch_fd(ui.win,midi_fd,midi_read,NULL)) {
			if (midi_fd>=0) close(midi_fd);
			midi_fd=-1;
			strcpy(message,"No MIDI input available. Connect a keyboard and try again.");
		}
	}
	refresh();
}

static void autosave_toggle(void)
{
	autosave=!autosave;
	if (autosave) dirty=1;
	else { due=0; vwin_wake_at(ui.win,0); }
	refresh();
}

/* Dock pickers below the tracks. A library card can be dragged to any bar
   to start a new track, without obscuring the drop target. */
static void loop_library(int w,int h)
{
	int y=h-290,s=ui.s,col=(w-40)/3;
	vk_rrect(ui.cv,12*s,y*s,(w-24)*s,282*s,9*s,C_PANEL);
	label(24,y+5,153,"Loop library",17,C_TEXT);
	char before[64];
	strcpy(before,search);
	vui_search(&ui,box(170,y+6,225,34),search,sizeof search,"Search loops or key",NULL);
	if (strcmp(before,search)) { loop_page=0; refresh(); }
	if (button(406,y+6,122,"Instruments",0,1)) { page=ADD; refresh(); }
	if (button(w-99,y+6,75,"Close",0,1)) { stop_preview(); page=MAIN; refresh(); }
	for (int i=0;i<=5;i++) {
		if (tab_button(20+i*90,y+42,86,i?categories[i-1]:"All",category==i)) {
			category=i; loop_page=0; refresh();
		}
	}
	int matches[LOOP_COUNT+PERSONAL],total=0;
	for (int i=0;i<LOOP_COUNT+personal_count;i++) {
		const struct phrase *p=phrase_info(i);
		if (category && category!=p->category+1) continue;
		char tags[128];
		snprintf(tags,sizeof tags,"%s %s %s %s %d",p->name,categories[p->category],instruments[p->kind],p->key,p->bpm);
		if (!search[0] || strcasestr(tags,search)) matches[total++]=i;
	}
	int pages=total?(total+5)/6:1;
	if (loop_page>=pages) loop_page=pages-1;
	char text[128];
	snprintf(text,sizeof text,"%d / %d",loop_page+1,pages);
	if (button(w-232,y+42,72,"Prev",0,loop_page>0)) { loop_page--; refresh(); }
	label(w-145,y+43,55,text,14,C_TEXT);
	if (button(w-99,y+42,75,"Next",0,loop_page+1<pages)) { loop_page++; refresh(); }
	if (!total) label(24,y+123,w-50,"No loops match. Try another sound, key or category.",16,C_TEXT);
	for (int j=0;j<6 && loop_page*6+j<total;j++) {
		int i=matches[loop_page*6+j];
		const struct phrase *p=phrase_info(i);
		int bx=22+j%3*col,by=y+82+j/3*79;
		struct vui_rect card=box(bx,by,col-10,73);
		vk_rrect(ui.cv,card.x,card.y,card.w,card.h,8*s,loop_drag==i?C_HOVER:C_TILE);
		uint32_t color=VK_RGB(colors[p->kind%TRACKS]);
		vk_rrect(ui.cv,bx*s,by*s,4*s,73*s,2*s,color);
		sound_icon(bx+13,by+9,p->kind,19,C_TEXT);
		label(bx+40,by+1,col-119,p->name,15,C_TEXT);
		snprintf(text,sizeof text,"%s  ·  %d BPM%s%s",categories[p->category],p->bpm,*p->key?"  ·  ":"",p->key);
		label(bx+12,by+36,col-24,text,13,C_TEXT);
		if (vui_button(&ui,box(bx+col-85,by+6,68,28),p->kind?"Listen":"Audio",0,p->kind!=0)) {
			struct sequence q;
			if (i<LOOP_COUNT) seed_loop(&q,i); else personal_pattern(&q,i);
			audition_at(&q,0,DOC.tracks?DOC.bpm:p->bpm);
		}
		if (ui.click && ui.click_x>=card.x && ui.click_x<card.x+card.w && ui.click_y>=card.y && ui.click_y<card.y+card.h && vui_over(&ui,card) && !vui_over(&ui,box(bx+col-85,by+6,68,28))) {
			place_loop(i,DOC.a); return;
		}
		if (ui.press && ui.down && vui_over(&ui,card) && !vui_over(&ui,box(bx+col-85,by+6,68,28))) {
			loop_drag=i; loop_x=ui.mx; loop_y=ui.my; loop_at=-1; loop_moved=0;
			refresh();
		}
	}
	if (loop_drag>=0 && loop_moved && loop_at>=0 && DOC.tracks) {
		int line=TRACK_X*s+pixel(loop_at,(w-TRACK_X-TRACK_END)*s);
		vk_rrect(ui.cv,line,RULER*s,3*s,(y-RULER)*s,0,C_LIGHT);
	}
	if (DOC.tracks) snprintf(text,sizeof text,"Drag a card to a bar or click to add a track. All loops follow your tempo of %d BPM.",DOC.bpm);
	else strcpy(text,"Click a loop to start at its suggested tempo.");
	label(26,y+244,w-52,text,14,C_TEXT);
}

static void sounds(int w,int h)
{
	int y=h-290,s=ui.s,col=(w-44)/4;
	struct sequence *q=&DOC.sequence[selected];
	int drums=q->instrument==BEAT_TRACK;
	vk_rrect(ui.cv,12*s,y*s,(w-24)*s,282*s,9*s,C_PANEL);
	label(27,y+9,w-172,drums?"Choose drum kit":"Choose instrument sound",18,C_TEXT);
	if (button(w-114,y+8,85,"Close",0,1)) { page=MAIN; stop_preview(); refresh(); }
	for (int i=0;i<(drums?3:8);i++) {
		int bx=24+i%4*col,by=y+54+i/4*108;
		int kind=drums?BEAT_TRACK:PIANO_TRACK+i;
		int on=drums?q->kit==i:q->instrument==kind;
		vk_rrect(ui.cv,bx*s,by*s,(col-9)*s,98*s,8*s,on?C_HOVER:C_TILE);
		if (on) vk_rrect(ui.cv,bx*s,by*s,(col-9)*s,3*s,s,C_LIGHT);
		sound_icon(bx+11,by+11,kind,26,C_TEXT);
		label(bx+49,by+9,col-60,drums?kits[i]:instruments[kind],16,C_TEXT);
		if (vui_row(&ui,box(bx,by,col-9,49),0,6*s)) {
			stop_preview(); checkpoint();
			DOC.sequence[selected].patch=0; DOC.sequence[selected].samples=NULL;
			if (drums) DOC.sequence[selected].kit=i;
			else DOC.sequence[selected].instrument=kind;
			page=MAIN; refresh(); return;
		}
		if (button(bx+10,by+52,col-29,"Listen",0,1)) {
			struct sequence a;
			seed_loop(&a,drums?0:kind==BASS_TRACK?3:2);
			a.instrument=kind; a.kit=drums?i:0; a.brightness=q->brightness;
			audition_note(&a,0);
		}
	}
}

static void edit_track(int duplicate)
{
	int id=selected,n=DOC.tracks;
	page=MAIN;
	if (duplicate) {
		checkpoint();
		add_row(&DOC,DOC.own[id]);
		int end=DOC.n;
		for (int j=0;j<end;j++) if (DOC.clips[j].track==id) {
			struct clip c=DOC.clips[j]; c.track=n; DOC.clips[DOC.n++]=c;
		}
		DOC.sequence[n]=DOC.sequence[id];
		DOC.mixer[n]=DOC.mixer[id]; DOC.mixer[n].frozen_from=0;
		char name[48]; snprintf(name,sizeof name,"%.41s copy",track_name(id));
		strcpy(DOC.title[n],name);
		selected=n;
	} else {
		checkpoint();
		remove_row(&DOC,&session,id);
		follow_rows(undo_steps+index_now-1);
	}
	fit();
	if (duplicate) open_sound(selected);
	else if (DOC.tracks) select_track(selected);
}

#include "guitar_panel.h"

/* A list of choices: at the pointer, or under its button. An entry without a name is a line. Returns the one clicked, -1. */
struct entry { int icon; const char *name,*keys; int on; };
enum { MENU_ROW=30, MENU_LINE=9 };
static int menu_height(const struct entry *e,int n)
{
	int h=12;
	for (int i=0;i<n;i++) h+=e[i].name?MENU_ROW:MENU_LINE;
	return h;
}

static int menu_rows(int x,int y,int width,const struct entry *e,int n)
{
	int s=ui.s,clicked=-1;
	for (int i=0;i<n;i++) {
		if (!e[i].name) { vk_rrect(ui.cv,(x+10)*s,(y+4)*s,(width-20)*s,s,0,C_LINE); y+=MENU_LINE; continue; }
		if (vui_popup_row(&ui,box(x+6,y,width-12,MENU_ROW),e[i].icon,e[i].name,-1,e[i].on)) clicked=i;
		if (e[i].keys) {
			int kw=vk_text_width(ui.font,VK_REGULAR,12*s,e[i].keys);
			vui_text(&ui,(x+width-18)*s-kw,y*s,MENU_ROW*s,e[i].keys,12*s,e[i].on?C_TEXT2:C_OFF,VK_REGULAR,kw+s);
		}
		y+=MENU_ROW;
	}
	return clicked;
}

static void name_dialog(int clip)
{
	context_clip=clip;
	snprintf(rename_text,48,"%.47s",clip<0?track_name(selected):DOC.clips[clip].title);
	rename_color=clip<0?DOC.color[selected]:DOC.clips[clip].color;
	page=RENAME; vui_focus_next(&ui); refresh();
}

static void make_unique(int j)
{
	struct sequence *q=DOC.sequence+selected;
	int pattern=DOC.clips[j].pattern,used[PATTERNS]={0};
	for (int i=0;i<DOC.n;i++) if (DOC.clips[i].track==selected && DOC.clips[i].pattern) used[DOC.clips[i].pattern-1]=1;
	for (int i=0;i<PATTERNS;i++) {
		int dst=i*PATTERN_STEPS,source=(pattern-1)*PATTERN_STEPS;
		for (int k=0;k<PATTERN_STEPS;k++) used[i]|=!!q->steps[dst+k];
		if (used[i]) continue;
		checkpoint(); q=DOC.sequence+selected;
		q->length[i]=q->length[pattern-1];
		memcpy(q->steps+dst,q->steps+source,PATTERN_STEPS*sizeof *q->steps);
		memcpy(q->ties+dst,q->ties+source,PATTERN_STEPS*sizeof *q->ties);
		memcpy(q->velocity+dst,q->velocity+source,PATTERN_STEPS);
		DOC.clips[j].pattern=i+1; bank=i; refresh(); return;
	}
	strcpy(message,"No empty pattern available."); refresh();
}

static void context_menu(int w,int h)
{
	enum { UP, DOWN, NEW_ROW, COPY, CUT, PASTE, DUPLICATE_IT, SPLIT_IT, RENAME_IT, UNIQUE, AUDIO, PRINT, MATCH, LOOP_IT, FREEZE, DELETE_IT, DELETE_GAP, TRIM_IT, ZOOM_IT, LINE_IT };
	int s=ui.s,j=context_clip,idle=job==IDLE,room=DOC.tracks<TRACKS && DOC.n<CLIPS,n=0,ids[16];
	struct entry e[16];
#define ENTRY(id,pic,text,key,enabled) do { ids[n]=id; e[n++]=(struct entry){pic,text,key,enabled}; } while (0)
#define SPACE() ENTRY(LINE_IT,VK_ICON_NONE,NULL,NULL,0)
	int print=0;
#ifdef VMEDIA_PRINT
	print=1;
#ifdef VMEDIA_SYSTEM
	print=print_path[0]!=0;
#endif
#endif
	if (print_menu) for (int i=1;i<=3;i++) ENTRY(i,VK_ICON_WAVE,print_names[i],NULL,idle && room);
	else if (context_range) {
		ENTRY(DELETE_IT,VK_ICON_TRASH,"Delete selection","Del",1);
		ENTRY(DELETE_GAP,VK_ICON_TRASH,"Delete, leave the gap","Shift Del",1);
		SPACE();
		ENTRY(DUPLICATE_IT,VK_ICON_PLUS,"Duplicate","Ctrl D",1);
		ENTRY(TRIM_IT,VK_ICON_CUT,"Trim to selection","Ctrl T",1);
		ENTRY(ZOOM_IT,VK_ICON_SEARCH,"Zoom to selection","=",1);
	} else if (j>=0) {
		struct clip c=DOC.clips[j];
		int audio=!DOC.sequence[c.track].instrument;
		ENTRY(SPLIT_IT,VK_ICON_CUT,"Split here","S",DOC.a>c.at && DOC.n<CLIPS);
		ENTRY(DUPLICATE_IT,VK_ICON_PLUS,"Duplicate","Ctrl D",DOC.n<CLIPS);
		ENTRY(COPY,VK_ICON_COPY,"Copy","Ctrl C",1);
		ENTRY(CUT,VK_ICON_CUT,"Cut","Ctrl X",1);
		ENTRY(RENAME_IT,VK_ICON_RENAME,"Rename and colour",NULL,idle);
		SPACE();
		if (c.pattern) ENTRY(UNIQUE,VK_ICON_LIST,"Make unique",NULL,1);
		if (audio) ENTRY(NEW_ROW,VK_ICON_PLUS,"Move to a new row",NULL,DOC.tracks<TRACKS && track_clips(&DOC,c.track)>1);
		if (audio) ENTRY(MATCH,VK_ICON_CLOCK,"Match project BPM",NULL,idle && room);
		ENTRY(AUDIO,VK_ICON_WAVE,"Bounce to audio",NULL,idle && room);
		if (print) ENTRY(PRINT,VK_ICON_DISC,"Print FX",NULL,idle && room);
		ENTRY(LOOP_IT,VK_ICON_STAR,"Save as loop",NULL,idle && (c.pattern || audio) && personal_count<PERSONAL);
		SPACE();
		ENTRY(DELETE_IT,VK_ICON_TRASH,audio && track_clips(&DOC,c.track)==1?"Remove from the song":"Delete","Del",1);
	} else {
		int original=DOC.mixer[selected].frozen_from;
		ENTRY(RENAME_IT,VK_ICON_RENAME,"Rename and colour",NULL,idle);
		ENTRY(DUPLICATE_IT,VK_ICON_PLUS,"Duplicate track",NULL,idle && DOC.tracks<TRACKS && DOC.n+track_clips(&DOC,selected)<=CLIPS);
		ENTRY(PASTE,VK_ICON_PASTE,"Paste","Ctrl V",has_copy && DOC.n<CLIPS && paste_row()>=0);
		SPACE();
		ENTRY(UP,VK_ICON_NONE,"Move up",NULL,selected>0);
		ENTRY(DOWN,VK_ICON_NONE,"Move down",NULL,selected+1<DOC.tracks);
		SPACE();
		ENTRY(FREEZE,VK_ICON_LOCK,original?"Thaw track":"Freeze track",NULL,idle && (original || (room && DOC.length && !DOC.mixer[selected].mute)));
		ENTRY(AUDIO,VK_ICON_WAVE,"Bounce to audio",NULL,idle && room && DOC.length);
		if (print) ENTRY(PRINT,VK_ICON_DISC,"Print FX",NULL,idle && room && DOC.length);
		SPACE();
		ENTRY(DELETE_IT,VK_ICON_TRASH,"Delete track",NULL,1);
	}
#undef SPACE
#undef ENTRY
	int volume=j>=0 && !context_range && !print_menu,head=volume?86:34,width=print_menu?300:250;
	int height=menu_height(e,n)+head+(print_menu?40:0),x=menu_x,y=menu_y;
	if (x+width>w-8) x=w-8-width;
	if (y+height>h-8) y=h-8-height;
	if (y<8) y=8;
	if (ui.press && !vui_over(&ui,box(x,y,width,height))) { page=MAIN; refresh(); return; }
	vui_popup(&ui,box(x,y,width,height));
	const char *title=print_menu?"Print FX":context_range?"Selection":j<0?track_name(selected):clip_name(DOC.clips+j,track_name(selected));
	label(x+18,y+4,width-36,title,15,C_TEXT);
	if (volume) {
		char text[32];
		int gain=DOC.clips[j].gain+36;
		static int held;
		snprintf(text,sizeof text,"Clip volume   %+d dB",DOC.clips[j].gain);
		label(x+18,y+29,width-36,text,13,C_TEXT2);
		if (vui_slider(&ui,box(x+16,y+55,width-32,26),&gain,48) && gain-36!=DOC.clips[j].gain) {
			if (!held) { checkpoint(); held=1; }
			DOC.clips[j].gain=gain-36; refresh();
		}
		if (!ui.down) held=0;
	}
	int k=menu_rows(x,y+head+4,width,e,n);
	if (print_menu) label(x+18,y+height-42,width-36,"Renders to a new, muted track.",13,C_TEXT2);
	if (k<0) return;
	Frame at=j<0?0:DOC.clips[j].at,end=j<0?DOC.length:at+DOC.clips[j].len;
	if (print_menu) {
		print_mode=ids[k]; freezing=0; page=MAIN;
		start(BOUNCE,at,end); return;
	}
	page=MAIN; refresh();
	switch (ids[k]) {
	case DELETE_IT:
		if (context_range) edit(REMOVE,0);
		else if (j>=0) remove_clip(j);
		else remove_track(selected);
		return;
	case DELETE_GAP: edit(CLEAR,0); return;
	case TRIM_IT: edit(TRIM,0); return;
	case ZOOM_IT: show(DOC.a,DOC.b-DOC.a); return;
	case SPLIT_IT: edit(SPLIT,0); return;
	case COPY: case CUT: picked=j; copy_region(ids[k]==CUT); return;
	case PASTE: paste_copy(); return;
	case RENAME_IT: name_dialog(j); return;
	case UP: shift_row(selected,selected-1); return;
	case DOWN: shift_row(selected,selected+1); return;
	case NEW_ROW: new_row(j); return;
	case UNIQUE: make_unique(j); return;
	case LOOP_IT: save_phrase(j); return;
	case PRINT: page=CONTEXT; print_menu=1; return;
	case AUDIO: freezing=0; start(BOUNCE,at,end); return;
	case DUPLICATE_IT:
		if (context_range) edit(DUPLICATE,0);
		else if (j>=0) paste_clip(DOC.clips[j],end);
		else edit_track(1);
		return;
	case MATCH:
		minimum=40; maximum=240; numeric=PARAMS+2;
		snprintf(value_title,sizeof value_title,"Source BPM (40 to 240), transpose %+d st",FX.v[PITCH]);
		value_text[0]=0; page=NUMBER; vui_focus_next(&ui); return;
	case FREEZE: {
		int original=DOC.mixer[selected].frozen_from-1;
		if (original<0) { freezing=1; start(BOUNCE,0,DOC.length); return; }
		int solo=DOC.mixer[selected].solo;
		if (original>selected) original--;      /* (its place once the frozen row is gone) */
		edit_track(0);
		DOC.mixer[original].mute=0; DOC.mixer[original].solo=solo;
		open_sound(original); return;
	}
	}
	(void)s;
}

static void edit_menu(void)
{
	int one=picked>=0 || clip_at(DOC.a)>=0,range=DOC.b>DOC.a;
	const struct entry e[]={
		{VK_ICON_COPY,"Copy","Ctrl C",one},{VK_ICON_CUT,"Cut","Ctrl X",one},{VK_ICON_PASTE,"Paste","Ctrl V",has_copy},
		{VK_ICON_PLUS,"Duplicate","Ctrl D",range || one},{0},
		{VK_ICON_CUT,"Split at playhead","S",clip_at(DOC.a)>=0},{VK_ICON_CUT,"Trim to selection","Ctrl T",range},
		{VK_ICON_WAVE,"Crossfade nearest join",NULL,DOC.n>1},{0},
		{VK_ICON_TRASH,"Delete","Del",range || picked>=0},{VK_ICON_TRASH,"Delete, leave the gap","Shift Del",range},{0},
		{VK_ICON_LIST,"Select everything","Ctrl A",DOC.n>0},{VK_ICON_SEARCH,"Zoom to selection","=",range},
	};
	int n=sizeof e/sizeof *e,x=137,y=93,width=270,height=menu_height(e,n);
	if (ui.press && !vui_over(&ui,box(x,y,width,height))) { page=MAIN; refresh(); return; }
	vui_popup(&ui,box(x,y,width,height));
	int k=menu_rows(x,y+6,width,e,n);
	if (k<0) return;
	page=MAIN;
	switch (k) {
	case 0: case 1: copy_region(k); break;
	case 2: paste_copy(); break;
	case 3: action(KEY_D); break;
	case 5: action(KEY_B); break;
	case 6: action(KEY_T); break;
	case 7: action(KEY_X); break;
	case 9: if (range) edit(REMOVE,0); else remove_clip(picked); break;
	case 10: edit(CLEAR,0); break;
	case 12: action(KEY_A); break;
	case 13: show(DOC.a,DOC.b-DOC.a); break;
	}
	refresh();
}

static void popover(int w,int h)
{
	int s=ui.s, idle=job==IDLE;
	if (page==CONTEXT) { context_menu(w,h); return; }
	if (page==EDIT_MENU) { edit_menu(); return; }
	if (page==OPTIONS) { roll_options(w,h); return; }
	if (page==LIBRARY) {
		if (DOC.tracks && button(108,RULER,96,"Loops",1,1)) { stop_preview(); page=MAIN; refresh(); return; }
		loop_library(w,h); return;
	}
	if (page==PATCHES) { patch_browser(w,h); return; }
	if (page==SOUNDS) { sounds(w,h); return; }
	if (page==SNAP_MENU) {
		struct vui_rect r=box(582,93,150,5*MENU_ROW+12);
		if (ui.press && !vui_over(&ui,r)) { page=MAIN; refresh(); return; }
		vui_popup(&ui,r);
		for (int i=0;i<5;i++) if (vui_popup_row(&ui,box(588,99+i*MENU_ROW,138,MENU_ROW),VK_ICON_NONE,snap_names[i],snap==i,1)) {
			snap=i; page=MAIN; refresh();
		}
		return;
	}
	int x=DOC.tracks?12:(w-658)/2,y=DOC.tracks?139:(h-352)/2;
	if (page==SETTINGS) { x=w-674; y=139; }
	int height=page==SETTINGS?356:284;
	if (page==ADD) {
		y=DOC.tracks?h-291:(h-height)/2;
		idle|=job==PLAY;
	}
	if (ui.press && !vui_over(&ui,box(x,y,658,height))) {
		stop_preview(); page=MAIN; refresh(); return;
	}
	vk_rrect_border(ui.cv,x*s,y*s,658*s,height*s,15*s,s,C_PANEL,C_BORDER);
	const char *title=page==ADD?"Add a track":"Session settings";
	label(x+20,y+12,300,title,18,C_TEXT);
	if (vui_row(&ui,box(x+606,y+9,36,34),0,8*s)) { stop_preview(); page=MAIN; refresh(); }
	icon(x+614,y+16,VK_ICON_CLOSE,20,C_TEXT);
	if (page==SETTINGS) {
		if (toggle(x+338,y+9,132,"Count-in",count_in,idle)) { count_in^=1; refresh(); }
		if (button(x+16,y+59,190,typing?"Typing keys on":"Typing keys off",typing,idle)) { typing^=1; refresh(); }
		if (button(x+220,y+59,190,midi_fd<0?"Enable MIDI input":"Disable MIDI input",midi_fd>=0,idle)) toggle_midi();
		if (button(x+424,y+59,210,autosave?"Turn off autosave":"Turn on autosave",autosave,idle)) autosave_toggle();
		label(x+20,y+104,610,"A W S E D F T G Y H U J K   ·   Enter notes on the selected instrument.",14,C_TEXT);
		label(x+20,y+138,610,"MIDI opens the first available keyboard for input until disabled or closed.",14,C_TEXT2);
		label(x+20,y+172,610,"Recovery saves all recordings privately every minute after edits.",14,C_TEXT2);
		label(x+20,y+209,610,"Output   ·   vaudio system device     Playback buffer request",14,C_TEXT);
		const int buffers[]={20,40,80,120,200};
		for (int i=0;i<5;i++) {
			char ms[24]; snprintf(ms,sizeof ms,"%d ms",buffers[i]);
			if (button(x+20+i*116,y+246,110,ms,buffer_ms==buffers[i],idle)) {
				buffer_ms=buffers[i]; buffer_frames=0; refresh();
			}
		}
		char latency[160];
		if (buffer_frames) snprintf(latency,sizeof latency,"%d Hz   ·   ALSA buffer %d frames (%.1f ms). Hardware latency unknown.",
		                            src.rate,(int)buffer_frames,1000.*buffer_frames/src.rate);
		else snprintf(latency,sizeof latency,"%d Hz   ·   Play once to query the ALSA buffer.",src.rate);
		label(x+20,y+293,620,latency,14,C_TEXT);
	} else {
		if (!DOC.tracks && toggle(x+282,y+9,110,"Count-in",count_in,1)) { count_in^=1; refresh(); }
		if (button(x+402,y+9,184,"Loops",0,idle)) {
			page=LIBRARY; refresh();
		}
		int count=10;
		for (int i=0;i<count;i++) {
			int kind=i;
			int col=5, width=620/col;
			int bx=x+20+(i%col)*width,by=y+51+95*(i/col);
			int preview=kind>0 && kind<9;
			if (vui_tile(&ui,box(bx,by,width-7,88),12*s) && idle) {
				stop_preview();
				if (job==PLAY && !preview) { after_play=kind==0?1:2; cancel=1; page=MAIN; refresh(); }
				else if (kind==0) picker();
				else if (kind==9) record();
				else if (patch_count) choose_patch(kind);
				else add_instrument(kind,-1);
			}
			sound_icon(bx+10,by+8,kind==9?10:kind,26,vk_blend(C_TEXT,VK_RGB(colors[i%TRACKS]),145));
			const char *name=i==0?"Import file":i==1?"Drums":i==9?"Microphone":instruments[i];
			vui_text(&ui,(bx+12)*s,(by+36)*s,24*s,name,14*s,C_TEXT,VK_SEMIBOLD,(width-24)*s);
			int listen=preview && vui_row(&ui,box(bx+4,by+60,width-15,25),0,8*s);
			if (preview) triangle(bx+12,by+68,9,0,C_LIGHT);
			vui_text(&ui,(bx+(preview?27:12))*s,(by+60)*s,25*s,preview?"Listen":kind?"Start a take":"Browse",12*s,C_TEXT2,VK_REGULAR,(width-30)*s);
			if (listen && idle) {
				struct sequence q={.instrument=kind,.octave=1};
				uint64_t mask=kind==BEAT_TRACK?5:1ULL<<(kind==BASS_TRACK?15:39);
				audition_note(&q,mask);
			}
		}
		if (button(x+20,y+240,214,"Guitar   /   USB amp",1,job==IDLE)) {
			stop_preview(); guitar_load(); page=GUITAR; message[0]=0; refresh();
		}
		if (!DOC.tracks) {
			int rates[]={44100,48000,96000};
			for (int i=0;i<3;i++) {
				char rate[32]; snprintf(rate,sizeof rate,"%d Hz",rates[i]);
				if (button(x+262+125*i,y+240,120,rate,rates[i]==new_rate,1)) { new_rate=rates[i]; refresh(); }
			}
		} else label(x+252,y+241,390,"Monitor live or record a processed take.",14,C_TEXT2);
	}
}

static void transport(int w)
{
	int idle=job==IDLE,s=ui.s,live_edit=idle || job==PLAY;
	char t[64];
	int x=transport_x(w);
	if (button(x,7,56,"",0,live_edit)) action(KEY_HOME);
	vk_rrect(ui.cv,(x+16)*s,16*s,3*s,16*s,s,live_edit?C_TEXT:C_OFF);
	triangle(x+19,16,11,1,live_edit?C_TEXT:C_OFF);
	triangle(x+29,16,11,1,live_edit?C_TEXT:C_OFF);
	if (vui_over(&ui,box(x,7,56,34))) hint="Go to start   ·   Home";
	if (button(x+62,7,60,"",job==PLAY,idle || job==PLAY)) action(KEY_SPACE);
	triangle(x+85,15,16,0,idle || job==PLAY?VK_RGB(0x78ddaf):C_OFF);
	if (vui_over(&ui,box(x+62,7,60,34))) hint="Play   ·   Space";
	if (button(x+128,7,60,"",0,job==PLAY || job==RECORD || previewing)) { cancel=1; stop_preview(); }
	vk_rrect(ui.cv,(x+151)*s,17*s,14*s,14*s,2*s,C_TEXT);
	if (vui_over(&ui,box(x+128,7,60,34))) hint="Stop   ·   Space";
	int rec_on=(idle && DOC.tracks<TRACKS && DOC.n<CLIPS)||job==RECORD;
	if (button(x+194,7,38,"",job==RECORD?2:0,rec_on)) record();
	vk_circle(ui.cv,(x+213)*s,24*s,7*s,rec_on?C_DANGER:C_OFF);
	if (vui_over(&ui,box(x+194,7,38,34))) hint="Record a microphone take   ·   R";
	int beats=bar_beats(&DOC);
	vk_rrect(ui.cv,(x+241)*s,7*s,106*s,34*s,7*s,C_FIELD);
	position_text(w);
	snprintf(t,sizeof t,"%d BPM",DOC.bpm);
	if (button(x+354,7,94,t,0,live_edit)) {
		minimum=40; maximum=240; numeric=PARAMS;
		strcpy(value_title,"Tempo in BPM   ·   40 to 240");
		value_text[0]=0; page=NUMBER; vui_focus_next(&ui); refresh();
	}
	snprintf(t,sizeof t,"%d/4",beats);
	if (button(x+454,7,52,t,0,live_edit)) { choice=4; page=OPTIONS; refresh(); }
	if (button(w-189,7,80,"Save",0,live_edit)) action(KEY_P);
	if (button(w-103,7,88,"Export",0,idle && DOC.length)) action(KEY_S);
	vk_rrect(ui.cv,12*s,53*s,279*s,38*s,8*s,C_PANEL);
	for (int i=0;i<2;i++) {
		int pos=14+i*61, enabled=can_step(index_now+(i?1:-1));
		if (vui_row(&ui,box(pos,55,60,34),0,6*s) && enabled) action(i?KEY_Y:KEY_Z);
		if (i) {
			vk_line(ui.cv,(pos+21)*s,64*s,(pos+28)*s,72*s,2*s,enabled?C_TEXT:C_OFF);
			vk_line(ui.cv,(pos+21)*s,80*s,(pos+28)*s,72*s,2*s,enabled?C_TEXT:C_OFF);
		} else icon(pos+18,62,VK_ICON_BACK,20,enabled?C_TEXT:C_OFF);
		if (vui_over(&ui,box(pos,55,60,34))) hint=i?"Redo   ·   Ctrl Shift Z":"Undo   ·   Ctrl Z";
	}
	if (button(137,55,64,"Edit",page==EDIT_MENU,live_edit)) { page=EDIT_MENU; refresh(); }
	if (vui_row(&ui,box(207,55,84,34),0,5*s) && live_edit) action(KEY_C);
	icon(211,62,VK_ICON_CUT,19,cut_tool?C_LIGHT:C_TEXT);
	label(236,56,52,"Split",14,cut_tool?C_LIGHT:C_TEXT);
	if (cut_tool) vk_rrect(ui.cv,211*s,86*s,75*s,2*s,s,C_LIGHT);
	if (vui_over(&ui,box(296,55,71,34))) hint="Loop   ·   L";
	if (vui_over(&ui,box(207,55,84,34))) hint="Cut clips with the pointer   ·   C     At the playhead   ·   S";
	if (vui_over(&ui,box(137,55,64,34))) hint="Copy, paste, trim, delete and more";
	if (vui_over(&ui,box(w-189,7,80,34))) hint="Save project   ·   Ctrl S";
	if (toggle(296,55,71,"Loop",loop,1)) { loop=!loop; refresh(); }
	if (toggle(370,55,121,"Metronome",metronome,live_edit)) { metronome^=1; refresh(); }
	snprintf(t,sizeof t,"Key  %s",roots[DOC.tonic]);
	if (button(494,55,82,t,0,live_edit)) { choice=3; page=OPTIONS; refresh(); }

	snprintf(t,sizeof t,"Grid  %s",snap_names[snap]);
	if (button(582,55,106,t,page==SNAP_MENU,live_edit)) { page=SNAP_MENU; refresh(); }
	if (vui_over(&ui,box(582,55,106,34))) hint="Set grid spacing. Hold Alt to move freely.";
	int wide=w>=1000,at=w-(wide?94:52);
	if (vui_row(&ui,box(at,55,wide?78:36,34),0,6*s) && idle) { page=SETTINGS; refresh(); }
	icon(at+(wide?0:8),62,VK_ICON_SETTINGS,20,C_TEXT2);
	if (wide) label(w-69,56,61,"Setup",14,C_TEXT);
	if (vui_over(&ui,box(at,55,wide?78:36,34))) hint="Audio buffer, MIDI, typing keys and autosave";
	if (button(at-56,55,50,"Fit",0,1)) action(KEY_F);
	if (vui_over(&ui,box(at-56,55,50,34))) hint="Show the whole song   ·   F";
	for (int i=0;i<2;i++) {
		int bx=at-130+37*i;
		if (button(bx,55,34,"",0,1)) action(i?KEY_EQUAL:KEY_MINUS);
		icon(bx+8,63,i?VK_ICON_PLUS:VK_ICON_MINUS,18,C_TEXT);
		if (vui_over(&ui,box(bx,55,34,34))) hint=i?"Zoom in   ·   = or Ctrl + scroll":"Zoom out   ·   - or Ctrl + scroll";
	}
	if (w>=1050) {
		if (button(694,55,104,"Duplicate",0,live_edit && (DOC.b>DOC.a || clip_at(DOC.a)>=0))) action(KEY_D);
		if (vui_over(&ui,box(694,55,104,34))) hint="Duplicate selection   ·   Ctrl D";
	}
	if (w>=1230) {
		label(169,8,w<1230?130:x-180,recovering?"Saving recovery…":autosave?dirty?"Autosave pending":"Autosaved":saved==index_now?"Saved":"Unsaved",13,C_TEXT2);
	}
	if (w<1230) {
		label(87,0,86,"Master",13,C_TEXT);
		level_meter(87,30,80,7,&master_level,C_PANEL);
	}
	if (w>=1230) {
		label(w-386,55,60,"Master",14,C_TEXT);
		level_meter(w-326,66,90,12,&master_level,C_BG);
	}
}

static void studio(int w,int h)
{
	transport(w);
	waveform(w,h);
	if (page==ADD || page==LIBRARY || page==PATCHES || page==SOUNDS) return;
	if (!collapsed) {
		int top=h-footer(h);
		vk_rrect(ui.cv,12*ui.s,(top-3)*ui.s,(w-24)*ui.s,2*ui.s,0,C_BORDER);
		vk_rrect(ui.cv,(w/2-38)*ui.s,(top-4)*ui.s,76*ui.s,4*ui.s,2*ui.s,C_TEXT2);
		if (panel==WAVE) {
			int mid=(top+h-76)/2,radius=mid-top-12;
			label(18,mid-16,185,track_name(selected),15,C_TEXT);
			int width=(w-TRACK_X-TRACK_END)*ui.s;
			for (int j=0;j<DOC.n;j++) {
				struct clip c=DOC.clips[j];
				if (c.track!=selected) continue;
				if (j==moving && moved) c=dragged(c);
				if (c.at>=right || c.at+c.len<=left) continue;
				int l=c.at<=left?0:pixel(c.at,width),r=c.at+c.len>=right?width:pixel(c.at+c.len,width);
				vk_rrect(ui.cv,TRACK_X*ui.s+l,(top+4)*ui.s,r-l,(h-84-top)*ui.s,4*ui.s,C_PANEL);
				clip_wave(c,TRACK_X*ui.s,l,r,width,mid*ui.s,radius*ui.s,C_LIGHT);
			}
		}
		else if (panel==SIMPLE) simple_controls(w,top+14);
		else if (panel==EFFECTS) controls(w,top+8);
		else if (panel==RACK) rack(w,top);
		else if (panel==CURVES) curves(w,h,top);
		else if (panel==MIXER) mixer(w,h-footer(h));
		else grid(w,h);
	}
	int kind=DOC.sequence[selected].instrument;
	if (button(12,h-42,148,advanced?"Mode   Advanced":"Mode   Simple",advanced,1)) {
		advanced_track[selected]=advanced^=1;
		panel=advanced?MIXER:SIMPLE; mode=collapsed=0; refresh();
	}
	if (!collapsed && button(166,h-42,62,"Hide",0,1)) { collapsed=1; refresh(); }
	if (advanced && !collapsed) {
		static const char *views[]={"Effects","Mixer","Beats","Piano roll","Automation"};
		int x=235;
		for (int i=0;i<5;i++) {
			if ((i==BEATS && kind>BEAT_TRACK) || (i==ROLL && kind==BEAT_TRACK)) continue;
			if (tab_button(x,h-42,105,views[i],panel==i && !collapsed)) {
				collapsed=panel==i?!collapsed:0; panel=i;
				if (i==BEATS || i==ROLL) mode=!kind;
				refresh();
			}
			x+=110;
		}
	}
	if (advanced && !collapsed && button(16,h-76,104,"Track FX",panel==RACK,1)) { panel=RACK; refresh(); }
	if (advanced && !collapsed && button(126,h-76,106,"Curves",panel==CURVES,1)) { panel=CURVES; refresh(); }
	if (w<=1130 && !advanced && !collapsed)
		label(w-297,h-42,145,recovering?"Saving…":autosave?dirty?"Pending":"Autosaved":saved==index_now?"Saved":"Unsaved",13,C_TEXT2);
	if (kind && toggle(w-144,h-42,128,"Typing keys",typing,1)) { typing^=1; refresh(); }
	const char *status="";

	if (!collapsed && panel==MIXER) status="Select a channel name for Track FX. Master sets bus returns.";
	if (panel==RACK) status="Select a slot, then an effect above it.";
	if (writing) status="Recording control moves during playback";
	if (!collapsed && panel==BEATS && kind) status=pad_open?"Listen to a sound, then select its name to assign it. Pitch is in semitones.":"Click a drum name to change its sound, volume or pitch.";
	if (!collapsed && panel==ROLL && !typing) status="Drag the right edge of a note to hold it. Lock highlights the scale and snaps new notes.";
	if (cut_tool) status="Split   ·   Click the dashed guide to divide a region. Esc exits.";
	if (recovering) status="Saving recovery project…";
	if (job==RECORD) status="Recording microphone   ·   Stop or Space finishes the take";
	char layout[256]={0};
	if (typing && kind>BEAT_TRACK) {
		const char *keys="AWSEDFTGYHUJK";
		int base=pitch_base>PITCHES-13?PITCHES-13:pitch_base;
		for (int i=0;i<13;i++) snprintf(layout+strlen(layout),sizeof layout-strlen(layout),
		                                "%c=%s ",keys[i],roots[(base+i)%12]);
		status=layout;
	}
	if (hint) status=hint;
	if (message[0]) status=message;
	if (saving) status="Saving the project in Downloads…";
	if (collapsed && *status) label(237,h-42,w-560,status,14,C_TEXT);
	else if (!collapsed) label(advanced?242:18,h-77,w-(advanced?380:156),status,14,C_TEXT);
	char text[64];
	cpu_x=collapsed?w-280:w-130; cpu_y=collapsed?h-42:h-77;
	timecode(text,sizeof text,output_length());
	if (job==PLAY) cpu_text();
	else if (!collapsed) label(cpu_x,cpu_y,114,text,14,C_TEXT2);
	grid_step=playing_step();
	parts_ok=collapsed || panel!=CURVES;
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	vui_begin(&ui,cv);
	meter_count=parts_ok=0;
	int W=cv->w/ui.s,H=cv->h/ui.s, idle=job==IDLE;
	char line[512];
	vk_fill(cv,C_BG);
	int named=W>=1230 || !DOC.tracks || page==PICK || page==SAVE || page==RENAME || page==NUMBER || page==DISCARD;
	vui_header(&ui,!named?NULL:saved==index_now?"V-Media":"V-Media  •",0);
	static int titled=1;                            /* the desktop asks before shutting down while a title has this mark */
	if (titled!=(saved==index_now)) {
		titled=saved==index_now;
		vwin_set_title(w,titled?"V-Media":"Project * - V-Media");
	}
	if (page==GUITAR) guitar_panel(W,H);
	else if (job==RECORD && !DOC.tracks) {
		label(28,100,W-56,"Recording microphone",20,C_TEXT);
		snprintf(line,sizeof line,"%.2f seconds",(double)(sound_at()-from)/(DOC.tracks?src.rate:48000));
		label(28,150,W-56,line,18,C_LIGHT);
		if (DOC.tracks) label(28,260,W-56,"Backing plays at source speed without master effects.",14,C_TEXT2);
		if (button(28,210,160,"Stop recording",2,1)) record();
	} else if (page==RENAME) {
		label(28,86,W-56,context_clip>=0?"Clip name and colour":"Track name and colour",18,C_TEXT);
		vui_field(&ui,box(28,136,400,40),rename_text,sizeof rename_text,0,context_clip>=0?"Clip name":"Track name");
		for (int i=0;i<TRACKS;i++) {
			if (vui_row(&ui,box(28+i*46,190,40,40),rename_color==i+1,5*ui.s)) {
				rename_color=i+1; refresh();
			}
			vk_circle(cv,(48+i*46)*ui.s,210*ui.s,13*ui.s,VK_RGB(colors[i]));
		}
		if (button(28,252,110,"Cancel",0,1)) action(KEY_ESC);
		if (button(150,252,110,"Apply",1,1)) action(KEY_ENTER);
	} else if (page==NUMBER) {
		label(28,86,W-56,value_title,18,C_TEXT);
		vui_field(&ui,box(28,136,220,40),value_text,sizeof value_text,0,"Value");
		if (button(28,200,110,"Cancel",0,1)) action(KEY_ESC);
		if (button(150,200,110,"Apply",1,1)) number_done();
	} else if (page==DISCARD) {
		label(28,84,W-56,"Save your changes?",18,C_TEXT);
		label(28,114,W-56,"This project has changes that are not saved.",14,C_TEXT2);
		if (button(28,160,110,"Cancel",0,1)) { page=MAIN; refresh(); }
		if (button(148,160,130,"Don't save",2,1)) vwin_quit(w);
		if (button(288,160,110,"Save",1,idle)) action(KEY_ENTER);
	} else if (page==SAVE) {
		label(28,86,W-56,project?"Save project to Downloads":"Export to Downloads",18,C_TEXT);
		if (project && job==PLAY) idle=1;
		if (idle) vui_field(&ui,box(28,136,W-56,40),filename,sizeof filename,0,"File name");
		snprintf(line,sizeof line,"%d Hz    /    %d-bit PCM    /    %s    /    %.3f s",src.rate,src.bits,
		         src.channels==1?"Mono":"Stereo",(double)output_length()/src.rate);
		label(28,184,W-56,line,14,C_TEXT2);
		if (project) label(28,282,W-56,"Includes full source recordings, even trimmed or muted audio.",14,C_TEXT2);
		if (button(28,236,110,"Cancel",0,idle)) action(KEY_ESC);
		if (!project && export_type!=3 && export_type!=2 && button(310,236,186,FX.tail?"Tail   +2 seconds":"Tail   Off",FX.tail,idle && !bypass && (effective().v[WET] || effective().v[ECHO]))) {
			checkpoint(); FX.tail^=1; refresh();
		}
		if (button(150,236,140,project?"Save project":"Export",1,idle)) save();
		if (!project) {
			const char *formats[]={"WAV","FLAC","MIDI","Stems",
#ifdef VMEDIA_LAME
				"MP3",
#endif
			};
			for (int i=0;i<(int)(sizeof formats/sizeof *formats);i++) if (button(28+116*i,298,110,formats[i],i==export_type,idle)) {
				export_type=i;
				char *ext=strrchr(filename,'.');
				if (ext) *ext=0;
				if (strlen(filename)+strlen(suffixes[i])<sizeof filename) strcat(filename,suffixes[i]);
				refresh();
			}
			if (export_type==1) label(28,345,W-56,"FLAC   ·   Stereo 16-bit at the project rate",14,C_TEXT2);
			if (export_type==3) label(28,345,W-56,"One full-length WAV per track including inserts and sends, before master processing.",14,C_TEXT2);
			if (export_type==4) label(28,345,W-56,"MP3   ·   LAME   ·   Target 192 kbps",14,C_TEXT2);
			if (export_type==2) label(28,345,W-56,"MIDI   ·   Instrument and drum regions only",14,C_TEXT2);
		}
	} else if (page==PICK) {
		label(24,56,W-180,DOC.tracks?"Import audio or MIDI from Downloads":"Open audio, MIDI or a project from Downloads",17,C_TEXT);
		if (button(W-124,55,100,"Cancel",0,idle)) action(KEY_ESC);
		if (strcmp(browser,folder) && button(W-250,55,116,"Up a folder",0,idle)) {
			*strrchr(browser,'/')=0; browse();
		}
		if (count<=0) label(24,112,W-48,"Drop a recording from Files or choose another folder.",14,C_TEXT2);
		else {
			vui_scroll_begin(&ui,box(20,104,W-40,H-158),count*44*ui.s,&scroll_y);
			for (int i=scroll_y/(44*ui.s); i<count && i*44*ui.s<scroll_y+H*ui.s; i++) {
				int dir=files[i]->d_type==DT_DIR;
				int picked=vui_row(&ui,box(24,104+i*44,W-64,40),0,10*ui.s) && idle;
				vk_icon(cv,dir?VK_ICON_FOLDER:VK_ICON_WAVE,VX(&ui,36*ui.s),VY(&ui,(114+i*44)*ui.s),20*ui.s,dir?C_TEXT:C_TEXT2);
				label(68,107+i*44,W-120,files[i]->d_name,14,idle?C_TEXT:C_OFF);
				if (picked) {
					char path[4608];
					snprintf(path,sizeof path,"%s/%s",browser,files[i]->d_name);
					if (files[i]->d_type==DT_DIR) {
						if (strlen(path)<sizeof browser) { strcpy(browser,path); browse(); }
					} else open_wave(path);
					break;
				}
			}
			vui_scroll_end(&ui);
		}
	} else {
		int overlay=page!=MAIN || saving;
		int click=ui.click,press=ui.press,down=ui.down,active=ui.active;
		hint=NULL;
		if (overlay) { ui.click=ui.press=ui.down=0; ui.active=-1; }
		if (!DOC.tracks) {
			int cx=W/2,cy=H/2;
			label(cx-94,cy-85,270,"Start a new song",22,C_TEXT);
			label(cx-177,cy-44,400,"Drop an audio file or MIDI clip here to start.",16,C_TEXT2);
			if (button(cx-162,cy+12,150,"Open file",0,idle)) picker();
			if (button(cx+12,cy+12,150,"Add a track",1,idle)) add_menu();
			/* (everything was removed from the song: it can come back) */
			if (index_now && button(cx-162,cy+56,150,"Undo",0,can_step(index_now-1))) action(KEY_Z);
			if (index_now<last && button(cx+12,cy+56,150,"Redo",0,can_step(index_now+1))) action(KEY_Y);
		} else studio(W,H);
		if (overlay) {
			ui.click=click; ui.press=press; ui.down=down; ui.active=active;
			if (!saving) popover(W,H);
		}
	}
	if (autosave && dirty && DOC.tracks && !due && !recovering) {
		due=vwin_now_ms()+60000;
		vwin_wake_sooner(w,due);
	}
	if (page!=GUITAR && ((page!=MAIN && page!=ADD && page!=LIBRARY && page!=SETTINGS && page!=EDIT_MENU && page!=PATCHES && page!=SOUNDS && page!=OPTIONS && page!=CONTEXT && page!=SNAP_MENU) || !DOC.tracks))
		label(20,H-38,W-40,job==WRITE?"Saving…":job==IMPORT?"Decoding audio…":message,13,C_TEXT2);
	vui_end(&ui);
}

int main(int argc,char **argv)
{
	static const struct vwin_ops ops={.timer=recovery_timer,.draw=draw,.pointer=pointer,.scroll=scroll,.scroll_x=scroll_x,.pinch=pinch,.key=key,.drop=drop,.close=closing,.moving=moving_parts};
	struct vwin *w=vwin_create("V-Media","vmedia",LOOK_WIDTH(560),560,880,540,&ops,NULL);
	if (!w || pipe(done) || vwin_watch_fd(w,done[0],finished,NULL)) return 1;
	vui_init(&ui,w);
	vwin_page(w);
	ui.caret_still=1;
	empty_session(&session);
	snprintf(folder,sizeof folder,"%s/Downloads",getenv("HOME")?getenv("HOME"):"/home/app");
	snprintf(layout_path,sizeof layout_path,"%s/.vmedia-dock",getenv("HOME")?getenv("HOME"):"/home/app");
	FILE *prefs=fopen(layout_path,"r");
	if (prefs) {
		if (fscanf(prefs,"%d",&dock_size)!=1 || dock_size<202 || dock_size>8192) dock_size=0;
		fclose(prefs);
	}
	open_bank(getenv("HOME")?getenv("HOME"):"/home/app");
	snprintf(loop_dir,sizeof loop_dir,"%s/.vmedia-loops",getenv("HOME")?getenv("HOME"):"/home/app");
	DIR *loops=opendir(loop_dir);
	if (loops) {
		struct dirent *entry;
		while ((entry=readdir(loops))) {
			const char *ext=strrchr(entry->d_name,'.');
			if (!ext || strcmp(ext,".vmedia")) continue;
			char path[4608]; snprintf(path,sizeof path,"%s/%s",loop_dir,entry->d_name);
			add_phrase(path);
		}
		closedir(loops);
	}
	if (argc==2) open_wave(argv[1]);
	else {
		const char *home=getenv("HOME")?getenv("HOME"):"/home/app";
		DIR *dir=opendir(home);
		struct dirent *entry;
		while (dir && (entry=readdir(dir))) {
			if (strncmp(entry->d_name,".vmedia-recovery-",17) || strlen(entry->d_name)!=23) continue;
			if (snprintf(recovery_dir,sizeof recovery_dir,"%s/%s",home,entry->d_name)>=(int)sizeof recovery_dir) continue;
			if (!lock_recovery()) continue;
			if (project_load(recovery,&session,&DOC)) {
				char edits[4400];
				static struct session newer;
				static struct song song;
				kept_count=SOURCES;
				memcpy(kept,session.sources,sizeof kept);
				snprintf(edits,sizeof edits,"%s/edits.vmedia",recovery_dir);
				if (edits_load(edits,&session,&newer,&song)) {
					release_sources(&session);
					session=newer; DOC=song;
				}
				saved=-1; expand_patterns(); fit(); resolve_patches(&DOC);
				strcpy(message,"Recovered after interruption. Save a copy with Ctrl S.");
				break;
			}
			close(recovery_lock); recovery_lock=-1;
		}
		if (dir) closedir(dir);
	}
	vwin_run(w);
	if (recovering) pthread_join(recovery_thread,NULL);
	if (recovery_lock>=0) {
		unlinkat(recovery_lock,"song.vmedia",0);
		unlinkat(recovery_lock,"song.vmedia.partial",0);
		unlinkat(recovery_lock,"edits.vmedia",0);
		rmdir(recovery_dir); close(recovery_lock);
	}
	if (job!=IDLE) { decoder.stop=1; cancel=1; pthread_join(worker,NULL); if (job==IMPORT) forget_copy(decoder.path); }
	if (saving) pthread_join(save_thread,NULL);
	stop_preview();
	free_waves();
	midi_close();
	release_sources(&session);
	vwin_destroy(w);
	return 0;
}
