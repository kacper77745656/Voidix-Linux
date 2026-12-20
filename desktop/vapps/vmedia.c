/* V-Media. One document per window. Playback and microphone input use ALSA. */
#include "vui.h"
#include "arrange.h"
#include <fcntl.h>
#include <alsa/asoundlib.h>
#include <linux/input-event-codes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <unistd.h>

static struct vui ui;
static struct session session={.sources={{.fd=-1}}};
#define src session.sources[0]
static struct song history[129], frozen;
static struct arrangement arrangement;
static int bank,collapsed,handle;
static Frame fade;
static int selected, allocated, panel, project, lane0, moving=-1, mode;
static int cut_tool, hover_clip=-1, previous_track;
static Frame hover_at;
static Frame shift;
static struct source take;
static atomic_int meter;
static int knob=-1;
static int index_now, last, saved;
#define DOC history[index_now]
static Frame left, right, anchor;
static int dragging;
static char message[512], folder[4096], output[4608], filename[240];
static enum { MAIN, ADD, PICK, SAVE, DISCARD, NUMBER } page;
static struct dirent **files;
static int count, scroll_y;

static enum { IDLE, PLAY, WRITE, SCAN, RECORD } job;
static int done[2], result;
static pthread_t worker;
static atomic_int cancel;
static struct cut snapshot;
#define FX DOC.fx
static struct render audio;
static atomic_int live[PARAMS],loop;
static int numeric,minimum,maximum;
static char value_text[24],value_title[128];
static int tab, adjusting=-1, bypass;
static Frame played;
static const char *instruments[]={"Audio","Beat creator","Piano","Bass","Organ","Synth"};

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
struct peak { double low, high; };
static struct peak *peaks;
static _Atomic Frame position;
static atomic_int pending;
static Frame notified;
static int columns;
static Frame scanned;
static int scanning;
/* Publish mixer and sequencer changes at block boundaries. Audio never reads UI history. */
static pthread_mutex_t mix_lock=PTHREAD_MUTEX_INITIALIZER;
static struct song pending_mix;
static void read_mix(struct song *s)
{
	pthread_mutex_lock(&mix_lock);
	memcpy(s->bars,pending_mix.bars,sizeof s->bars);
	memcpy(s->steps,pending_mix.steps,sizeof s->steps);
	memcpy(s->sequence,pending_mix.sequence,sizeof s->sequence);
	memcpy(s->mixer,pending_mix.mixer,sizeof s->mixer);
	s->bpm=pending_mix.bpm;
	pthread_mutex_unlock(&mix_lock);
}

static void send_mix(void)
{
	pthread_mutex_lock(&mix_lock);
	memcpy(pending_mix.bars,DOC.bars,sizeof DOC.bars);
	memcpy(pending_mix.steps,DOC.steps,sizeof DOC.steps);
	memcpy(pending_mix.sequence,DOC.sequence,sizeof DOC.sequence);
	memcpy(pending_mix.mixer,DOC.mixer,sizeof DOC.mixer);
	pending_mix.bpm=DOC.bpm;
	pthread_mutex_unlock(&mix_lock);
}

static void refresh(void)
{
	if (job==PLAY) send_mix();
	vwin_redraw(ui.win);
}

static int collect(void *ctx, const unsigned char *buf, int n)
{
	(void)ctx;
	for (int i=0; i<n; i++, scanned++) {
		int x = (int)((long double)scanned*columns/(to-from));
		int end = (int)((long double)(scanned+1)*columns/(to-from));
		if (end<=x) end=x+1;
		for (int ch=0; ch<src.channels; ch++,buf+=src.bits/8) {
			double v = sample32(buf,src.bits)/2147483648.0;
			for (int j=x;j<end && j<columns;j++) {
				/* One envelope retains peaks even for opposite-phase stereo. */
				struct peak *p=&peaks[scanning*columns+j];
				if (v>p->high) p->high=v;
				if (v<p->low) p->low=v;
			}
		}
	}
	return !cancel;
}

static int listen_pcm(void *ctx, const unsigned char *buf, int n)
{
	int32_t samples[2048];
	for (int i=0; i<n*src.channels; i++,buf+=src.bits/8) samples[i]=sample32(buf,src.bits);
	double peak=0;
	for (int i=0;i<n*src.channels;i++) peak=fmax(peak,fabs(samples[i]/2147483648.));
	meter=(int)round(100*peak);
	for (int pos=0; pos<n;) {
		if (cancel) return 0;
		snd_pcm_sframes_t k = snd_pcm_writei(ctx,samples+pos*src.channels,n-pos);
		if (k<=0) return 0;
		pos += k;
	}
	if (job==RECORD) return 1;
	/* Coalesce progress from completed audio writes. No playback timer. */
	played+=n;
	Frame sent=from+(Frame)((long double)played*audio.fx.v[SPEED]/100);
	if (sent>to) sent=to;
	position=sent;
	if (sent-notified>=src.rate/12) {
		notified=sent;
		if (!atomic_exchange(&pending,1)) {
			ssize_t written=write(done[1],"+",1);
			if (written!=1) return 0;
		}
	}
	return 1;
}

static int checkpoint(void)
{
	message[0]=0;
	if (index_now==128) {
		memmove(history,history+1,128*sizeof *history);
		index_now--; if (saved>=0) saved--;
	}
	if (saved>index_now) saved=-1;
	history[index_now+1]=DOC;
	last=++index_now;
	return 1;
}

static int temp_audio(struct source *t,int rate,int bits)
{
	char path[]="/tmp/vmedia-XXXXXX";
	*t=(struct source){.fd=mkstemp(path),.rate=rate,.channels=2,.bits=bits,.stride=bits/4};
	if (t->fd<0) return 0;
	unlink(path);
	return 1;
}

static void *backing(void *unused)
{
	(void)unused;
	snd_pcm_t *pcm;
	if (!snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)) {
		if (!snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,
		                        src.channels,src.rate,1,80000)) {
			struct arrangement a={&session,&frozen,from,frozen.length,-1,NULL};
			if (arrange_stream(&a,listen_pcm,pcm) && !cancel) snd_pcm_drain(pcm);
			else snd_pcm_drop(pcm);
		}
		snd_pcm_close(pcm);
	}
	return NULL;
}

static int capture(void)
{
	snd_pcm_t *pcm;
	if (snd_pcm_open(&pcm,"default",SND_PCM_STREAM_CAPTURE,0)<0) return 0;
	int rate=frozen.tracks?src.rate:48000;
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

static void fit(void);
static void insert(struct source t,const char *title,Frame at,int instrument)
{
	if (DOC.tracks>=TRACKS || DOC.n>=CLIPS || t.frames>MAX_FRAMES-at ||
	    (DOC.tracks && src.rate!=t.rate)) {
		if (t.fd>=0) close(t.fd);
		strcpy(message,"Use the same sample rate and up to eight tracks or 128 clips.");
		refresh(); return;
	}
	if (DOC.tracks || job==RECORD) checkpoint();
	else if (instrument) saved=-1;
	if (!DOC.tracks) { FX=DEFAULT_FX; DOC.bpm=120; }
	selected=DOC.tracks;
	release_sources(&session,selected,allocated);
	allocated=selected+1;
	session.sources[selected]=t;
	snprintf(session.names[selected],256,"%s",title);
	add_track(&DOC,t.frames,at);
	DOC.sequence[selected]=(struct sequence){.instrument=instrument,.octave=instrument==BASS_TRACK?2:4};
	bank=mode=0;
	if (instrument) {
		panel=instrument==BEAT_TRACK?2:3;
		collapsed=0;
	} else if (panel>=2) panel=1;
	DOC.a=DOC.b=at;
	page=MAIN;
	fit();
}

static void add_instrument(int instrument)
{
	int rate=DOC.tracks?src.rate:48000, bpm=DOC.tracks?DOC.bpm:120;
	Frame at=DOC.a, frames=DOC.length-at;
	if (frames<1) frames=(Frame)rate*60*4*BARS/bpm;
	struct source t={.fd=-1,.rate=rate,.bits=DOC.tracks?src.bits:24,
	                 .channels=DOC.tracks?src.channels:2,.frames=frames};
	t.stride=t.bits/8*t.channels;
	insert(t,instruments[instrument],at,instrument);
}

static void *run(void *unused)
{
	(void)unused;
	result=0;
	if (job==WRITE) result=project?project_save(output,&session,&frozen):save_mix(&audio,output);
	else if (job==RECORD) result=capture();
	else if (job==SCAN) {
		result=1;
		for (scanning=0;scanning<frozen.tracks;scanning++) {
			if (frozen.sequence[scanning].instrument) continue;
			scanned=0;
			arrangement.lane=scanning;
			result=arrange_stream(&arrangement,collect,NULL);
			if (!result) break;
		}
	}
	else {
		snd_pcm_t *pcm;
		if (!snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)) {
			if (!snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,
			                        src.channels,src.rate,1,200000))
				do {
					played=0; notified=position=from;
					result=process_audio(&audio,listen_pcm,pcm);
				} while (result && loop && !cancel);
			if (!result || cancel) snd_pcm_drop(pcm);
			else result=snd_pcm_drain(pcm)>=0;
			snd_pcm_close(pcm);
		}
	}
	while (write(done[1],"!",1)<0 && errno==EINTR) {}
	return NULL;
}

static void finished(struct vwin *w, int fd, void *ud)
{
	(void)w; (void)ud;
	char byte;
	if (read(fd,&byte,1)!=1) return;
	if (byte=='+') { pending=0; refresh(); return; }
	pthread_join(worker,NULL);
	if (job==RECORD) {
		if (result) {
			insert(take,"Voice recording",from,AUDIO_TRACK);
			if (!cancel) strcpy(message,"Input ended. Captured audio kept.");
		} else strcpy(message,"No audio. Check the system microphone switch and input device.");
	} else if (job==WRITE) {
		if (result==1) {
			if (project) saved=index_now;
			page=MAIN;
			snprintf(message,sizeof message,"Saved to Downloads / %s",filename);
		} else strcpy(message,result<0?"Name already used. Choose another name.":"Export failed. Check the source and free space.");
	} else if (!result && !cancel)
		strcpy(message,job==PLAY?"Preview failed. Check the file and audio output.":"Cannot read waveform. Check the source file.");
	job=IDLE;
	refresh();
}

static void start(int task, Frame a, Frame b)
{
	if (job!=IDLE) return;
	if (task!=SCAN) message[0]=0;
	frozen=DOC;
	snapshot=(struct cut){.length=DOC.length};
	arrangement=(struct arrangement){&session,&frozen,a,b,-1,task==PLAY?read_mix:NULL};
	send_mix();
	publish_fx();
	audio=(struct render){&src,&snapshot,a,b,effective(),
	                       task==PLAY && !bypass?update_fx:NULL,arrange_stream,&arrangement};
	from=a; to=b;
	position=notified=a;
	cancel=0;
	job=task;
	if (pthread_create(&worker,NULL,run,NULL)) {
		job=IDLE;
		strcpy(message,"Could not start audio work.");
	}
	refresh();
}

static void fit(void)
{
	if (selected>=DOC.tracks) selected=0;
	int instrument=DOC.sequence[selected].instrument;
	if (!mode && (panel==2 || panel==3))
		panel=instrument==BEAT_TRACK?2:instrument?3:1;
	left=0; right=DOC.length;
	columns=0; dragging=0;
	hover_clip=-1;
	message[0]=0;
	refresh();
}

static void edit(int op,Frame amount)
{
	struct song next=DOC;
	if (!arrange(&next,selected,op,amount)) {
		strcpy(message,op==CROSSFADE?"Split a clip first. Crossfade uses the nearest join.":"Check the selection and clip limits.");
		refresh(); return;
	}
	checkpoint();
	DOC=next;
	fit();
}

static void open_wave(const char *path)
{
	const char *base=strrchr(path,'/'), *ext=strrchr(path,'.');
	if (ext && !strcasecmp(ext,".vmedia")) {
		if (!DOC.tracks && project_load(path,&session,&DOC)) {
			allocated=DOC.tracks;
			page=MAIN;
			fit();
		} else { strcpy(message,"Open a valid project in an empty window."); refresh(); }
		return;
	}
	struct source t;
	if (!wav_read(&t,path)) {
		strcpy(message,"Choose a mono or stereo 16-, 24- or 32-bit PCM WAV.");
		refresh(); return;
	}
	insert(t,base?base+1:path,DOC.a,AUDIO_TRACK);
}

static int drop(struct vwin *w,const char *path)
{
	(void)w;
	if (page!=MAIN || job!=IDLE || DOC.tracks>=TRACKS) return 0;
	if (!path) return 1;
	open_wave(path);
	return 0;
}

static int wav_name(const struct dirent *entry)
{
	const char *ext=strrchr(entry->d_name,'.');
	return ext && (!strcasecmp(ext,".wav") || (!DOC.tracks && !strcasecmp(ext,".vmedia")));
}

static void picker(void)
{
	for (int i=0;i<count;i++) free(files[i]);
	free(files); files=NULL;
	count=scandir(folder,&files,wav_name,alphasort);
	scroll_y=0;
	page=PICK;
	message[0]=0;
	refresh();
}

static void add_menu(void)
{
	if (job!=IDLE || DOC.tracks>=TRACKS || DOC.n>=CLIPS) return;
	page=ADD;
	hover_clip=-1;
	refresh();
}

static void suggest_name(void)
{
	const char *base=project?"Song":"Edited",*ext=project?".vmedia":".wav";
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
	const char *suffix=project?".vmedia":".wav";
	if (!ext || strcasecmp(ext,suffix)) {
		if (strlen(filename)+strlen(suffix)+1>sizeof filename) { strcpy(message,"Choose a shorter name."); refresh(); return; }
		strcat(filename,suffix);
	}
	snprintf(output,sizeof output,"%s/%s",folder,filename);
	start(WRITE,0,DOC.length);
}

static int closing(struct vwin *w)
{
	(void)w;
	if (job==RECORD) { cancel=1; return 0; }
	if (job==WRITE) return 0;
	if (saved==index_now) return 1;
	page=DISCARD; if (job==PLAY) cancel=1; dragging=0; refresh();
	return 0;
}

static void change_fx(int id,int value);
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
	if (FX.v[numeric]!=v) change_fx(numeric,v);
	refresh();
}

static void action(unsigned key)
{
	adjusting=-1;
	if ((job==PLAY || job==RECORD) && (key==KEY_SPACE || key==KEY_ESC)) { cancel=1; return; }
	if (job!=IDLE) return;
	if (page!=MAIN) {
		if (key==KEY_ESC) { page=MAIN; message[0]=0; refresh(); }
		else if (page==SAVE && key==KEY_ENTER) save();
		else if (page==NUMBER && key==KEY_ENTER) number_done();
		return;
	}
	if (key==KEY_O) { picker(); return; }
	if (!DOC.tracks) return;
	dragging=0; moving=-1;
	switch (key) {
	case KEY_P: case KEY_S:
		project=key==KEY_P;
		suggest_name();
		page=SAVE; message[0]=0; vui_focus_next(&ui); break;
	case KEY_Z: if (index_now && history[index_now-1].tracks) { index_now--; fit(); } break;
	case KEY_Y: if (index_now<last) { index_now++; fit(); } break;
	case KEY_A: fit(); DOC.a=0; DOC.b=DOC.length; break;
	case KEY_ESC: DOC.b=DOC.a; cut_tool=0; hover_clip=-1; break;
	case KEY_C: cut_tool=!cut_tool; hover_clip=-1; break;
	case KEY_DELETE: edit(REMOVE,0); break;
	case KEY_T: edit(TRIM,0); break;
	case KEY_D: edit(DUPLICATE,0); break;
	case KEY_B: edit(SPLIT,0); break;
	case KEY_X: edit(CROSSFADE,src.rate/50); break;
	case KEY_F: fit(); break;
	case KEY_HOME: DOC.a=DOC.b=left; break;
	case KEY_EQUAL: if (DOC.b>DOC.a) { left=DOC.a; right=DOC.b; columns=0; } break;
	case KEY_SPACE:
		if (DOC.a==DOC.length) DOC.a=DOC.b=left;
		start(PLAY,DOC.a,DOC.b>DOC.a?DOC.b:DOC.length);
		break;
	case KEY_LEFT: case KEY_RIGHT: {
		Frame p=(ui.win->mods&VW_SHIFT)?DOC.b:DOC.a;
		p+=key==KEY_LEFT?-1:1;
		if (p>=left && p<=right) {
			if (!(ui.win->mods&VW_SHIFT)) DOC.a=DOC.b=p;
			else if (p>=DOC.a) DOC.b=p;
		}
		break;
	}
	}
	refresh();
}

static void key(struct vwin *w, unsigned k, uint32_t ch, int mods)
{
	if ((mods&VW_CTRL) && k==KEY_W) { vwin_close(w); return; }
	if (job==WRITE) return;
	if ((page==SAVE || page==NUMBER) && k!=KEY_ESC && k!=KEY_ENTER) { vui_key(&ui,k,ch,mods); return; }
	if (mods&VW_CTRL) {
		if (k==KEY_Z && (mods&VW_SHIFT)) k=KEY_Y;
		if (k==KEY_S && (mods&VW_SHIFT)) k=KEY_P;
		if (k==KEY_D || k==KEY_B || k==KEY_P || k==KEY_S || k==KEY_A || k==KEY_O || k==KEY_Z || k==KEY_Y || k==KEY_T) action(k);
	} else if (k==KEY_ESC || k==KEY_ENTER || k==KEY_DELETE || k==KEY_SPACE ||
	           k==KEY_C || k==KEY_HOME || k==KEY_F || k==KEY_EQUAL || k==KEY_LEFT || k==KEY_RIGHT) action(k);
}

enum { TRACK_X=160, TRACK_END=16, RULER=104, CLIP=144 };
static int footer(int height)
{
	if (collapsed) return 86;
	int size=panel==3?height/2+34:panel>=2?height/3+110:202;
	return size>height-240?height-240:size;
}

static int lanes(int height)
{
	int rows=(height-footer(height)-CLIP)/48;
	if (rows<1) return 1;
	return rows>TRACKS?TRACKS:rows;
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
	mode=0;
	bank=0;
	int instrument=DOC.sequence[id].instrument;
	if (instrument) {
		panel=instrument==BEAT_TRACK?2:3;
		collapsed=0;
	} else if (panel>=2) panel=1;
	refresh();
}

static void pointer(struct vwin *w, int what, int x, int y, int button)
{
	int s=w->scale,pad=TRACK_X*s,width=(w->w/s-TRACK_X-TRACK_END)*s;
	int h=w->h/s, bottom=h-footer(h);
	if (page==MAIN && job==IDLE && DOC.tracks && width>0) {
		int press=what==VW_PTR_DOWN && button==BTN_LEFT;
		Frame p=x<=pad?left:x>=pad+width?right:left+(Frame)((long double)(x-pad)*(right-left)/width+0.5L);
		int lane=(bottom-CLIP)/lanes(h);
		int row=lane>0?(y/s-CLIP)/lane:-1;
		int on_track=what!=VW_PTR_LEAVE && x>=pad && x<pad+width && y>=CLIP*s &&
		             y<bottom*s && row>=0 && row<lanes(h) && lane0+row<DOC.tracks;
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
					columns=0;
					hover_clip=-1;
					refresh();
				}
				return;
			}
		}
		if (press && x>=pad && x<=pad+width && y>=RULER*s && y<bottom*s) {
			dragging=1; anchor=p; moving=-1; handle=0; shift=0;
			previous_track=selected;
			if (on_track) {
				selected=lane0+row;
				if ((y/s-CLIP)%lane<23) {
					moving=clip_at(p);
					if (moving>=0) {
						struct clip c=DOC.clips[moving];
						double unit=(double)width/(right-left);
						if (c.len*unit>44*s) {
							if ((p-c.at)*unit<13*s) handle=1;
							else if ((c.at+c.len-p)*unit<13*s) handle=2;
						}
					}
				}
			}
		}
		if (dragging) {
			if (what==VW_PTR_LEAVE) {
				dragging=0; moving=-1;
				if (selected!=previous_track) select_track(selected);
				refresh(); return;
			}
			if (moving>=0) {
				struct clip c=DOC.clips[moving];
				if (handle) {
					fade=handle==1?p-c.at:c.at+c.len-p;
					if (fade<0) fade=0;
					if (fade>c.len) fade=c.len;
					if (what==VW_PTR_UP) {
						checkpoint();
						if (handle==1) DOC.clips[moving].fadein=fade;
						else DOC.clips[moving].fadeout=fade;
						columns=0; moving=-1; dragging=0;
						if (selected!=previous_track) select_track(selected);
					}
					refresh(); return;
				}
				shift=p-anchor;
				if (shift< -c.at) shift=-c.at;
				if (shift>MAX_FRAMES-c.at-c.len) shift=MAX_FRAMES-c.at-c.len;
				DOC.a=c.at; DOC.b=c.at+c.len;
				if (what==VW_PTR_UP) {
					if (shift) {
						checkpoint();
						DOC.clips[moving].at+=shift;
						DOC.a+=shift; DOC.b+=shift;
						extent(&DOC); fit();
					}
					moving=-1;
				}
			} else {
				DOC.a=p<anchor?p:anchor; DOC.b=p>anchor?p:anchor;
			}
			if (what==VW_PTR_UP) {
				dragging=0;
				if (selected!=previous_track) select_track(selected);
			}
			refresh(); return;
		}
	}
	vui_pointer(&ui,what,x,y,button);
}

static void scroll(struct vwin *w, int x, int y, int dy)
{
	(void)x;
	if (page==MAIN && y>=CLIP*w->scale && y<(w->h/w->scale-footer(w->h/w->scale))*w->scale && !dragging) {
		int rows=lanes(w->h/w->scale);
		if (dy>0 && lane0+rows<DOC.tracks) lane0++;
		else if (dy<0 && lane0>0) lane0--;
		else return;
		if (selected<lane0) select_track(lane0);
		if (selected>=lane0+rows) select_track(lane0+rows-1);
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

/* Sample the pattern at screen resolution even for very long arrangements. */
static void pattern_preview(int x,int y,int width,int height,Frame start,Frame span,
                            const unsigned *steps,const unsigned *bars,int instrument)
{
	int s=ui.s;
	Frame unit=(Frame)src.rate*15;
	int first=instrument>=PIANO_TRACK?DRUMS:0;
	int end=instrument==BEAT_TRACK?DRUMS:DRUMS+NOTES;
	for (int i=0;i<width;i+=s) {
		Frame frame=start+(Frame)((long double)i*span/width);
		Frame step=frame*DOC.bpm/unit;
		int pattern=bars[step/STEPS%BARS];
		unsigned notes=steps[pattern*STEPS+step%STEPS];
		for (int k=first;k<end;k++) {
			if (notes&(1<<k)) {
				int dy=(end-1-k)*(height-6*s)/(end-first);
				vk_rrect(ui.cv,x+i,y+3*s+dy,s,2*s,0,C_LIGHT);
			}
		}
	}
}

static void waveform(int w,int h)
{
	int s=ui.s, width=(w-TRACK_X-TRACK_END)*s, x=TRACK_X*s;
	int height=(h-footer(h)-CLIP)*s;
	char t[64];
	if (button(12,RULER,82,"+ Add",0,job==IDLE && DOC.tracks<TRACKS && DOC.n<CLIPS)) add_menu();
	int rows=lanes(h);
	if (selected<lane0) lane0=selected;
	if (selected>=lane0+rows) lane0=selected-rows+1;
	if (lane0+rows>DOC.tracks) lane0=DOC.tracks>rows?DOC.tracks-rows:0;
	if (button(98,RULER,54,"More",0,DOC.tracks>rows)) {
		lane0=lane0+rows<DOC.tracks?DOC.tracks-rows:0;
		select_track(lane0);
	}
	/* Keep ruler labels apart even when zoomed to individual frames. */
	int divisions=width/(172*s);
	if (divisions<1) divisions=1;
	Frame span=right-left;
	if (divisions>span) divisions=(int)span;
	for (int i=0;i<=divisions;i++) {
		Frame f=left+span/divisions*i+span%divisions*i/divisions;
		int tick=x+pixel(f,width);
		if (span/divisions<src.rate/1000+1)
			snprintf(t,sizeof t,"%lld fr",(long long)f);
		else timecode(t,sizeof t,f);
		label(tick/s-(i==0?0:i==divisions?72:34),RULER,98,t,12,C_TEXT2);
		vk_rrect(ui.cv,tick,(CLIP-10)*s,s,8*s,0,C_BORDER);

	}
	if (job==IDLE && columns!=width) {
		free(peaks);
		peaks=calloc(width*DOC.tracks,sizeof *peaks);
		columns=width; scanned=0;
		if (peaks) start(SCAN,left,right);
	}
	int ready=job!=SCAN && peaks && columns==width;
	int a=pixel(DOC.a,width), b=pixel(DOC.b,width);
	int lane=(height/s)/rows;
	static const uint32_t colors[TRACKS]={
		0x396ba6,0x237966,0x7955a6,0xa65b38,0x287389,0xa34c72,0x717633,0x525cb2
	};
	for (int row=0;row<rows;row++) {
		int id=lane0+row,top=CLIP+lane*row;
		int ty=top*s,lh=(lane-3)*s;
		vk_rrect(ui.cv,x,ty,width,lh,3*s,C_PANEL);
		if (id>=DOC.tracks) {
			long double beat=(long double)src.rate*60/DOC.bpm;
			if (beat*width/(right-left)>22*s)
				for (long long k=(long long)(left/beat)+1;k*beat<right;k++)
					vk_rrect(ui.cv,x+pixel((Frame)(k*beat),width),ty,s,lh,0,k%4?C_TILE:C_BORDER);
			if (id==DOC.tracks+1) {
				int legacy=0;
				for (int k=0;k<BANKS*STEPS;k++) legacy|=DOC.steps[k];
				if (legacy) {
					if (button(12,top+(lane-34)/2,140,"Edit pattern",0,1)) {
						mode=1; panel=2; collapsed=0; refresh();
					}
					pattern_preview(x,ty,width,lh,left,right-left,DOC.steps,DOC.bars,AUDIO_TRACK);
				}
			}
			if (id==DOC.tracks && job==RECORD) {
				label(16,top,136,"Voice recording",12,C_DANGER);
				int start=pixel(from<left?left:from,width);
				Frame end=position;
				int finish=pixel(end>right?right:end<left?left:end,width);
				if (finish>start && start<width)
					vk_rrect(ui.cv,x+start,ty,finish-start,lh,4*s,C_DANGER);
			} else if (id==DOC.tracks && button(12,top+(lane-34)/2,140,"+ Add",0,job==IDLE && DOC.n<CLIPS)) add_menu();
			continue;
		}
		uint32_t color=VK_RGB(colors[id]);
		struct strip *m=&DOC.mixer[id];
		struct sequence *seq=&DOC.sequence[id];
		vk_rrect(ui.cv,12*s,ty,140*s,lh,4*s,id==selected?C_HOVER:C_PANEL);
		vk_rrect(ui.cv,12*s,ty,4*s,lh,2*s,color);
		const char *title=seq->instrument?instruments[seq->instrument]:session.names[id];
		snprintf(t,sizeof t,"%d   %s",id+1,title);
		if (vui_row(&ui,box(18,top,134,21),0,3*s)) select_track(id);
		label(21,top-6,128,t,12,C_TEXT);
		int enabled=job==IDLE || job==PLAY;
		if (vui_button(&ui,box(19,top+21,26,23),"M",m->mute,enabled)) {
			checkpoint(); DOC.mixer[id].mute^=1; refresh();
		}
		if (vui_button(&ui,box(48,top+21,26,23),"S",m->solo,enabled)) {
			checkpoint(); DOC.mixer[id].solo^=1; refresh();
		}
		int level=m->gain+60;
		if (vui_slider(&ui,box(76,top+21,76,23),&level,72) && enabled)
			adjust(10+id,&DOC.mixer[id].gain,level-60);
		if (lane>=70) {
			if (seq->instrument) snprintf(t,sizeof t,"%+d dB    %s",DOC.mixer[id].gain,seq->instrument==BEAT_TRACK?"Drums":"Instrument");
			else snprintf(t,sizeof t,"%+d dB    %d Hz",DOC.mixer[id].gain,session.sources[id].rate);
			label(20,top+40,132,t,12,C_TEXT2);
		}
		if (DOC.mixer[id].mute) color=C_BORDER;
		for (int j=0;j<DOC.n;j++) {
			struct clip c=DOC.clips[j];
			if (id!=c.track) continue;
			if (j==moving) {
				c.at+=shift;
				if (handle==1) c.fadein=fade;
				if (handle==2) c.fadeout=fade;
			}
			if (c.at>=right || c.at+c.len<=left) continue;
			int l=c.at<=left?0:pixel(c.at,width);
			int r=c.at+c.len>=right?width:pixel(c.at+c.len,width);
			if (r-l<=s) continue;
			vk_rrect(ui.cv,x+l,ty,r-l-s,lh,5*s,vk_blend(C_PANEL,color,106));
			vk_rrect(ui.cv,x+l,ty,r-l-s,22*s,4*s,color);
			if (r-l>44*s) {
				if (c.at>=left) vk_circle(ui.cv,x+l+7*s,ty+11*s,3*s,C_LIGHT);
				if (c.at+c.len<=right) vk_circle(ui.cv,x+r-8*s,ty+11*s,3*s,C_LIGHT);
				if (r-l>64*s) label((x+l)/s+16,top-5,(r-l)/s-32,title,12,C_TEXT);
			}
			if (c.fadein && c.at>=left) {
				int end=c.at+c.fadein>right?r:pixel(c.at+c.fadein,width);
				vk_rrect(ui.cv,x+l,ty+20*s,end-l,2*s,0,C_LIGHT);
			}
			if (c.fadeout && c.at+c.len<=right) {
				int start=c.at+c.len-c.fadeout<left?l:pixel(c.at+c.len-c.fadeout,width);
				vk_rrect(ui.cv,x+start,ty+20*s,r-start,2*s,0,C_LIGHT);
			}
			if (seq->instrument && lh>28*s)
				pattern_preview(x+l,ty+23*s,r-l,lh-23*s,c.start+(c.at<left?left-c.at:0),
				                (c.at+c.len>right?right:c.at+c.len)-(c.at<left?left:c.at),
				                seq->steps,seq->bars,seq->instrument);
		}
		if (b>a && id==selected) vk_rrect(ui.cv,x+a,ty+22*s,b-a,lh-22*s,0,C_ACCENT);
		long double beat=(long double)src.rate*60/DOC.bpm;
		if (beat*width/(right-left)>22*s)
			for (long long k=(long long)(left/beat)+1;k*beat<right;k++) {
				int tick=x+pixel((Frame)(k*beat),width);
				vk_rrect(ui.cv,tick,ty+22*s,s,lh-22*s,0,k%4?C_BORDER:C_ACCENT);
			}
		if (seq->instrument) continue;
		int radius=(lh-24*s)/2,mid=ty+22*s+radius;
		vk_rrect(ui.cv,x,mid,width,1,0,C_BORDER);
		for (int i=0;ready && i<width;i++) {
			struct peak p=peaks[id*columns+i];
			int hi=p.high*radius,lo=p.low*radius;
			if (hi>lo) vk_rrect(ui.cv,x+i,mid-hi,1,hi-lo,0,id==selected && i>=a && i<b?C_TEXT:C_LIGHT);
		}
	}
	if (!ui.down) knob=-1;
	if (cut_tool && hover_clip>=0 && hover_clip<DOC.n && job==IDLE) {
		int id=DOC.clips[hover_clip].track;
		int cut=x+pixel(hover_at,width);
		int top=(CLIP+(id-lane0)*lane)*s;
		if (id>=lane0 && id<lane0+rows) {
			for (int i=0;i<lane*s-3*s;i+=7*s) vk_rrect(ui.cv,cut,top+i,2*s,4*s,0,C_LIGHT);
		}
	}
	Frame p=position;
	int cursor=x+((job==PLAY || job==RECORD)?pixel(p>right?right:p<left?left:p,width):a);
	vk_rrect(ui.cv,cursor-s,(CLIP-6)*s,3*s,height+6*s,0,C_BG);
	vk_rrect(ui.cv,cursor,(CLIP-6)*s,s,height+6*s,0,C_TEXT);
	vk_rrect(ui.cv,cursor-5*s,(CLIP-10)*s,11*s,7*s,2*s,C_TEXT);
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
	if (button(w-278,y+10,78,"Loop",loop,1)) { loop=!loop; refresh(); }
	if (button(w-194,y+10,90,"Bypass",bypass,job==IDLE)) { bypass=!bypass; refresh(); }
	if (button(w-98,y+10,74,"Reset",0,job==IDLE && !bypass)) change_fx(PARAMS,0);
	int enabled=active && !bypass && (job==IDLE || (job==PLAY && tab!=0));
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
		int editable=enabled;
		const struct control *control=&knobs[advanced?LOW:id];
		char frequency[24];
		if (advanced) {
			snprintf(frequency,sizeof frequency,"%d Hz",eq_hz[i]);
			if (2*eq_hz[i]>=src.rate) editable=0;
		}
		if (id==TAPE) {
			if (button(x+4,y+62,col-12,FX.v[id]?"Tape linked":"Independent",FX.v[id],editable))
				change_fx(id,!FX.v[id]);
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
		if (vui_slider(&ui,box(x,y+(advanced?86:76),col-10,28),&value,control->max-control->min) && editable)
			change_fx(id,value+control->min);
	}
	if (!ui.down) adjusting=-1;
}

static void adjust(int id,int *v,int value)
{
	int offset=(int)((char *)v-(char *)&DOC);
	if (knob!=id) { checkpoint(); knob=id; }
	*(int *)((char *)&DOC+offset)=value;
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

static void mixer(int w,int y)
{
	int s=ui.s,col=(w-48)/4;
	vk_rrect(ui.cv,12*s,y*s,(w-24)*s,116*s,12*s,C_PANEL);
	int id=mode?TRACKS:selected;
	struct strip *m=&DOC.mixer[id];
	char text[64];
	snprintf(text,sizeof text,"Track %d",selected+1);
	if (button(24,y+8,100,text,!mode,1)) { mode=0; refresh(); }
	if (button(132,y+8,100,"Pattern",mode,!DOC.sequence[selected].instrument)) { mode=1; refresh(); }
	if (button(250,y+8,78,"Mute",m->mute,job==IDLE || job==PLAY)) { checkpoint(); DOC.mixer[id].mute^=1; refresh(); }
	if (button(336,y+8,78,"Solo",m->solo,job==IDLE || job==PLAY)) { checkpoint(); DOC.mixer[id].solo^=1; refresh(); }
	label(430,y+10,96,"Delay send",13,C_TEXT2);
	int send=m->send;
	if (vui_slider(&ui,box(526,y+12,w-660,26),&send,100) && (job==IDLE || job==PLAY))
		adjust(5,&DOC.mixer[id].send,send);
	if (button(w-112,y+8,86,"Loop",loop,1)) { loop=!loop; refresh(); }
	slider(1,24,y+46,col-10,"Level dB",&m->gain,-60,12);
	if (src.channels==2) slider(2,24+col,y+46,col-10,"Pan",&DOC.mixer[id].pan,-100,100);
	int clip=clip_at(DOC.a);
	if (clip>=0 && !mode) slider(3,24+col*2,y+46,col-10,"Clip dB",&DOC.clips[clip].gain,-36,12);
	slider(4,24+col*3,y+46,col-10,"Tempo BPM",&DOC.bpm,40,240);
	if (!ui.down) { if (knob==3) { columns=0; refresh(); } knob=-1; }
}

static struct sequence *track_sequence(void)
{
	return !mode && DOC.sequence[selected].instrument?&DOC.sequence[selected]:NULL;
}

static Frame pattern_position(void)
{
	if (job!=PLAY) return -1;
	Frame p=position;
	if (!track_sequence() || panel==4) return p;
	int j=clip_at(p);
	return j<0?-1:DOC.clips[j].start+p-DOC.clips[j].at;
}

static void patterns(int w,int y)
{
	struct sequence *seq=track_sequence();
	unsigned *bars=seq?seq->bars:DOC.bars;
	Frame p=pattern_position();
	int current=p>=0?(int)(p*DOC.bpm/(src.rate*15)/STEPS%BARS):-1;
	label(160,y,66,"Pattern",13,C_TEXT2);
	for (int i=0;i<BANKS;i++) {
		char text[]={(char)('A'+i),0};
		if (button(222+32*i,y,29,text,bank==i,1)) { bank=i; refresh(); }
	}
	label(354,y,48,"Bars",13,C_TEXT2);
	int cell=(w-412)/BARS;
	for (int i=0;i<BARS;i++) {
		char text[]={(char)('1'+i),' ',(char)('A'+bars[i]),0};
		if (button(400+i*cell,y,cell-3,text,current==i,job==IDLE || job==PLAY) && bars[i]!=(unsigned)bank) {
			checkpoint();
			if (seq) DOC.sequence[selected].bars[i]=bank;
			else DOC.bars[i]=bank;
			refresh();
		}
	}
}

static void grid(int w,int h)
{
	static const char *notes[]={"C","C#","D","D#","E","F","F#","G","G#","A","A#","B","C"};
	static const char *drums[]={"Kick","Snare","Hat"};
	struct sequence *seq=track_sequence();
	int top=h-footer(h)+4, bottom=h-86;
	int rows=panel==2?3:panel==3?NOTES:9;
	int cell=(w-TRACK_X-16)/STEPS, rh=(bottom-top-57)/rows,s=ui.s;
	Frame p=pattern_position();
	int current=p>=0?(int)(p*DOC.bpm/(src.rate*15)%STEPS):-1;
	vk_rrect(ui.cv,12*s,top*s,(w-24)*s,(bottom-top)*s,8*s,C_PANEL);
	if (panel==4) label(20,top,140,"Volume automation",14,C_TEXT);
	else {
		patterns(w,top);
		if (panel==2) label(20,top,140,"Beat creator",14,C_TEXT);
		else if (seq && seq->instrument>=PIANO_TRACK) {
			char patch[32];
			snprintf(patch,sizeof patch,"%s  >",instruments[seq->instrument]);
			if (button(18,top,132,patch,0,job==IDLE || job==PLAY)) {
				int next=seq->instrument==SYNTH_TRACK?PIANO_TRACK:seq->instrument+1;
				checkpoint();
				DOC.sequence[selected].instrument=next;
				refresh();
			}
			int octave=seq->octave;
			if (vui_button(&ui,box(18,top+36,32,21),"-",0,octave>2 && job==IDLE)) {
				checkpoint(); DOC.sequence[selected].octave--; refresh();
			}
			if (vui_button(&ui,box(118,top+36,32,21),"+",0,octave<6 && job==IDLE)) {
				checkpoint(); DOC.sequence[selected].octave++; refresh();
			}
			char t[24]; snprintf(t,sizeof t,"Octave %d",octave);
			vui_text(&ui,52*s,(top+35)*s,23*s,t,11*s,C_TEXT,VK_REGULAR,66*s);
		} else label(20,top,140,"Piano roll",14,C_TEXT);
	}
	unsigned *steps=seq?seq->steps:DOC.steps;
	for (int col=0;col<STEPS;col++) {
		char t[32];
		snprintf(t,sizeof t,"%d",col+1);
		int x=TRACK_X+col*cell;
		vui_text(&ui,(x+4)*s,(top+36)*s,21*s,t,11*s,col==current?C_LIGHT:C_TEXT2,VK_REGULAR,cell*s);
		for (int row=0;row<rows;row++) {
			int y=top+57+row*rh,bit=panel==3?DRUMS+rows-row-1:row;
			int id=mode?TRACKS:selected;
			if (!col) {
				snprintf(t,sizeof t,"%d%%",100-row*12);
				if (panel==3) snprintf(t,sizeof t,"%s%d",notes[rows-row-1],(seq?seq->octave:4)+(row==0));
				const char *str=panel==2?drums[row]:t;
				vui_text(&ui,22*s,y*s,rh*s,str,11*s,C_TEXT2,VK_REGULAR,116*s);
				if (panel==3) {
					int black=strchr(notes[rows-row-1],'#')!=NULL;
					vk_rrect(ui.cv,(black?78:54)*s,y*s,(black?76:100)*s,(rh-1)*s,2*s,black?C_BG:C_TEXT2);
				}
			}
			int active=panel==4?DOC.mixer[id].automation[col]==-row*12:!!(steps[bank*STEPS+col]&(1u<<bit));
			struct vui_rect r=box(x,y,cell-3,rh-2);
			int clicked;
			if (panel==3) {
				vk_rrect(ui.cv,r.x,r.y,r.w,r.h,1*s,active?VK_RGB(0x478e79):C_TILE);
				clicked=vui_row(&ui,r,0,1*s);
			} else clicked=vui_button(&ui,r,"",active,job==IDLE || job==PLAY);
			if (clicked && (job==IDLE || job==PLAY)) {
				checkpoint();
				if (panel==4) DOC.mixer[id].automation[col]=-row*12;
				else if (seq) DOC.sequence[selected].steps[bank*STEPS+col]^=1u<<bit;
				else DOC.steps[bank*STEPS+col]^=1u<<bit;
				refresh();
			}
			if (col==current || col%4==0) vk_rrect(ui.cv,x*s,y*s,2*s,(rh-2)*s,0,col==current?C_TEXT:C_BORDER);
		}
	}
}

static void record(void)
{
	if (job==RECORD) cancel=1;
	else if (job==IDLE && DOC.tracks<TRACKS && DOC.n<CLIPS) {
		page=MAIN;
		start(RECORD,DOC.a,DOC.a);
	}
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	vui_begin(&ui,cv);
	int W=cv->w/ui.s,H=cv->h/ui.s, idle=job==IDLE;
	char line[512];
	vk_fill(cv,C_BG);
	vui_top_row(&ui,box(0,0,W,LOOK_TOP));
	label(LOOK_DOTS_W+6,8,W-400,saved==index_now?"V-Media":"V-Media  •",16,C_TEXT);
	if (job==RECORD && !DOC.tracks) {
		label(28,100,W-56,"Recording microphone",20,C_TEXT);
		snprintf(line,sizeof line,"%.2f seconds",(double)(position-from)/(DOC.tracks?src.rate:48000));
		label(28,150,W-56,line,18,C_LIGHT);
		if (DOC.tracks) label(28,260,W-56,"Backing plays at source speed without master effects.",14,C_TEXT2);
		if (button(28,210,160,"Stop recording",2,1)) record();
	} else if (page==NUMBER) {
		label(28,86,W-56,value_title,18,C_TEXT);
		vui_field(&ui,box(28,136,220,40),value_text,sizeof value_text,0,"Value");
		if (button(28,200,110,"Cancel",0,1)) action(KEY_ESC);
		if (button(150,200,110,"Apply",1,1)) number_done();
	} else if (page==DISCARD) {
		label(28,90,W-56,"Close without saving your project?",18,C_TEXT);
		if (button(28,146,140,"Keep editing",0,1)) { page=MAIN; refresh(); }
		if (button(180,146,120,"Discard",2,1)) vwin_quit(w);
	} else if (page==SAVE) {
		label(28,86,W-56,project?"Save project to Downloads":"Export WAV to Downloads",18,C_TEXT);
		if (idle) vui_field(&ui,box(28,136,W-56,40),filename,sizeof filename,0,"File name");
		snprintf(line,sizeof line,"%d Hz    /    %d-bit PCM    /    %s    /    %.3f s",src.rate,src.bits,
		         src.channels==1?"Mono":"Stereo",(double)output_length()/src.rate);
		label(28,184,W-56,line,14,C_TEXT2);
		if (project) label(28,282,W-56,"Includes full source recordings, even trimmed or muted audio.",14,C_TEXT2);
		if (button(28,236,110,"Cancel",0,idle)) action(KEY_ESC);
		if (!project && button(310,236,186,FX.tail?"Tail   +2 seconds":"Tail   Off",FX.tail,idle && !bypass && (effective().v[WET] || effective().v[ECHO]))) {
			checkpoint(); FX.tail^=1; refresh();
		}
		if (button(150,236,140,project?"Save project":"Export WAV",1,idle)) save();
	} else if (page==PICK) {
		label(24,56,W-180,DOC.tracks?"Add WAV at cursor":"WAV files and projects in Downloads",17,C_TEXT);
		if (button(W-124,55,100,"Cancel",0,1)) action(KEY_ESC);
		if (count<=0) label(24,112,W-48,"Open a WAV from Files or drop it here after cancelling.",14,C_TEXT2);
		else {
			vui_scroll_begin(&ui,box(20,104,W-40,H-158),count*44*ui.s,&scroll_y);
			for (int i=scroll_y/(44*ui.s); i<count && i*44*ui.s<scroll_y+H*ui.s; i++) {
				if (button(24,104+i*44,W-64,files[i]->d_name,0,1)) {
					char path[4608];
					snprintf(path,sizeof path,"%s/%s",folder,files[i]->d_name);
					open_wave(path);
				}
			}
			vui_scroll_end(&ui);
		}
	} else if (page==ADD) {
		label(24,56,W-160,"Add a track",20,C_TEXT);
		if (button(W-124,55,100,"Cancel",0,1)) action(KEY_ESC);
		int col=(W-64)/2;
		if (button(24,110,col, "Audio file",0,1)) picker();
		label(30,144,col-12,"Import a WAV recording from Downloads",13,C_TEXT2);
		if (button(40+col,110,col,"Voice recording",0,1)) record();
		label(46+col,144,col-12,"Record microphone with the arrangement playing",13,C_TEXT2);
		if (button(24,192,col,"Beat creator",0,1)) add_instrument(BEAT_TRACK);
		label(30,226,col-12,"Create kick, snare and hi-hat patterns",13,C_TEXT2);
		label(40+col,190,col,"Piano roll instruments",16,C_TEXT);
		for (int i=PIANO_TRACK;i<=SYNTH_TRACK;i++) {
			int n=i-PIANO_TRACK, width=(col-8)/2;
			if (button(40+col+(n%2)*(width+8),230+(n/2)*44,width,instruments[i],0,1))
				add_instrument(i);
		}
	} else if (!DOC.tracks) {
		int cx=W/2, cy=H/2;
		vk_rrect(cv,20*ui.s,60*ui.s,(W-40)*ui.s,(H-120)*ui.s,16*ui.s,C_PANEL);
		for (int i=-8;i<=8;i++) {
			int amp=5+(int)(24*fabs(cos(i*0.72))*(9-abs(i))/9);
			vk_rrect(cv,(cx+i*7-2)*ui.s,(cy-68-amp)*ui.s,4*ui.s,2*amp*ui.s,2*ui.s,C_LIGHT);
		}
		label(cx-102,cy-28,250,"Create a song",20,C_TEXT);
		label(cx-164,cy+6,340,"Add a recording, beats or a software instrument",13,C_TEXT2);
		if (button(cx-224,cy+60,144,"Open file",0,1)) picker();
		if (button(cx-72,cy+60,144,"+ Add",1,1)) add_menu();
		if (button(cx+80,cy+60,144,"Record mic",0,1)) record();
	} else {
		int cx=W/2, s=ui.s;
		if (button(cx-142,7,70,"Home",0,idle)) action(KEY_HOME);
		if (button(cx-64,7,78,job==PLAY||job==RECORD?"Stop":"Play",1,idle||job==PLAY||job==RECORD)) action(KEY_SPACE);
		vk_rrect(cv,(cx+22)*s,7*s,120*s,34*s,8*s,C_PANEL);
		timecode(line,sizeof line,job==PLAY||job==RECORD?position:DOC.a);
		label(cx+34,8,104,line,15,C_LIGHT);
		int rec_on=(idle && DOC.tracks<TRACKS && DOC.n<CLIPS)||job==RECORD;
		if (button(cx+148,7,34,"",job==RECORD?2:0,rec_on)) record();
		if (job==RECORD) vk_rrect(cv,(cx+159)*s,18*s,12*s,12*s,2*s,C_TEXT);
		else vk_circle(cv,(cx+165)*s,24*s,7*s,rec_on?C_DANGER:C_OFF);
		if (button(W-258,7,110,"Save song",0,idle)) action(KEY_P);
		if (button(W-138,7,122,"Export WAV",1,idle)) action(KEY_S);

		int sel=idle && DOC.b>DOC.a, partial=sel && DOC.b-DOC.a<DOC.length;
		if (button(12,59,64,"Undo",0,idle&&index_now&&history[index_now-1].tracks)) action(KEY_Z);
		if (button(82,59,64,"Redo",0,idle&&index_now<last)) action(KEY_Y);
		{
			if (button(160,59,64,"Trim",0,partial)) action(KEY_T);
			if (button(230,59,74,"Delete",0,partial || (sel && DOC.tracks>1))) action(KEY_DELETE);
			if (button(310,59,62,"Cut",cut_tool,idle)) action(KEY_C);
			if (button(378,59,100,"Duplicate",0,sel)) action(KEY_D);
			if (button(484,59,100,"Crossfade",0,idle)) action(KEY_X);
			if (button(590,59,108,job==RECORD?"Stop rec":"Record mic",job==RECORD?2:0,
			           (idle && DOC.tracks<TRACKS && DOC.n<CLIPS)||job==RECORD)) record();
			if (button(W-160,59,76,"Zoom",0,sel)) action(KEY_EQUAL);
			if (button(W-78,59,62,"Fit",0,idle)) action(KEY_F);
		}
		waveform(W,H);
		if (!collapsed) {
			if (panel>=2) grid(W,H);
			else if (panel) mixer(W,H-194);
			else controls(W,H-194);
		}
		static const char *views[]={"Effects","Mixer","Beats","Piano roll","Automation"};
		for (int i=0;i<5;i++) {
			int instrument=DOC.sequence[selected].instrument;
			int available=i==2?instrument<=BEAT_TRACK:i==3?instrument!=BEAT_TRACK:1;
			if (button(12+i*112,H-42,106,views[i],panel==i,available)) {
				collapsed=panel==i?!collapsed:0; panel=i;
				if (i==2 || i==3) mode=!instrument;
				refresh();
			}
		}
		if (job==PLAY) {
			int peak=meter;
			vk_rrect(cv,(W-182)*s,(H-30)*s,164*s,9*s,4*s,C_PANEL);
			vk_rrect(cv,(W-182)*s,(H-30)*s,164*s*peak/100,9*s,4*s,peak>=100?C_DANGER:C_LIGHT);
		} else label(W-308,H-42,296,job==RECORD?"Recording microphone":collapsed?"Click a tab to expand":bypass?"Effects bypassed":panel==4?"Level repeats every 16 steps":panel>=2?"Pick a pattern, then assign bars":panel?"Track and pattern levels":"Master effects",13,C_TEXT2);
		snprintf(line,sizeof line,"%.4f – %.4f s     ·     %lld frames selected",(double)DOC.a/src.rate,
		         (double)DOC.b/src.rate,(long long)(DOC.b-DOC.a));
		label(20,H-80,W-190,message[0]?message:cut_tool?"Cut tool: click a region at the point to split. Esc to exit.":line,13,C_TEXT2);
		timecode(line,sizeof line,output_length());
		label(W-160,H-80,60,"Length",13,C_TEXT2);
		label(W-104,H-80,98,line,13,C_TEXT);
	}
	if (page!=MAIN || !DOC.tracks)
		label(20,H-38,W-40,job==WRITE?"Saving…":message,13,C_TEXT2);
	vui_end(&ui);
}

int main(int argc,char **argv)
{
	static const struct vwin_ops ops={.draw=draw,.pointer=pointer,.scroll=scroll,.key=key,.drop=drop,.close=closing};
	struct vwin *w=vwin_create("V-Media","vmedia",LOOK_WIDTH(560),560,880,540,&ops,NULL);
	if (!w || pipe(done) || vwin_watch_fd(w,done[0],finished,NULL)) return 1;
	vui_init(&ui,w);
	ui.caret_still=1;
	snprintf(folder,sizeof folder,"%s/Downloads",getenv("HOME")?getenv("HOME"):"/home/app");
	if (argc==2) open_wave(argv[1]);
	vwin_run(w);
	if (job!=IDLE) { cancel=1; pthread_join(worker,NULL); }
	release_sources(&session,0,allocated);
	vwin_destroy(w);
	return 0;
}
