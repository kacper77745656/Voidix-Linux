/* V-Editor. One document per window. Only the preview touches ALSA. */
#include "vui.h"
#include "editwav.h"
#include <alsa/asoundlib.h>
#include <linux/input-event-codes.h>
#include <pthread.h>
#include <stdatomic.h>
#include <dirent.h>
#include <errno.h>
#include <math.h>
#include <unistd.h>

static struct vui ui;
static struct source src = {.fd=-1};
static struct cut history[129];
static int index_now, last, saved;
#define DOC history[index_now]
static Frame left, right, anchor;
static int dragging;
static char name[256], message[512], folder[4096], output[4608], filename[240];
static enum { MAIN, PICK, SAVE, DISCARD } page;
static struct dirent **files;
static int count, scroll_y;

static enum { IDLE, PLAY, WRITE, SCAN } job;
static int done[2], result;
static pthread_t worker;
static atomic_int cancel;
static struct cut snapshot;
static Frame from, to;
struct peak { double low, high; };
static struct peak *peaks;
static _Atomic Frame position;
static atomic_int pending;
static Frame notified;
static int columns;
static Frame scanned;
static void refresh(void) { vwin_redraw(ui.win); }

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
				struct peak *p=&peaks[j*2+ch];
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
	for (int pos=0; pos<n;) {
		if (cancel) return 0;
		snd_pcm_sframes_t k = snd_pcm_writei(ctx,samples+pos*src.channels,n-pos);
		if (k<=0) return 0;
		pos += k;
	}
	/* Coalesce progress from completed audio writes. No playback timer. */
	Frame sent=(position+=n);
	if (sent-notified>=src.rate/12) {
		notified=sent;
		if (!atomic_exchange(&pending,1)) {
			ssize_t written=write(done[1],"+",1);
			if (written!=1) return 0;
		}
	}
	return 1;
}

static void *run(void *unused)
{
	(void)unused;
	result=0;
	if (job==WRITE) result=export_wave(&src,&snapshot,output);
	else if (job==SCAN) result=stream(&src,&snapshot,from,to,collect,NULL);
	else {
		snd_pcm_t *pcm;
		if (!snd_pcm_open(&pcm,"default",SND_PCM_STREAM_PLAYBACK,0)) {
			if (!snd_pcm_set_params(pcm,SND_PCM_FORMAT_S32_LE,SND_PCM_ACCESS_RW_INTERLEAVED,
			                        src.channels,src.rate,1,200000))
				result=stream(&src,&snapshot,from,to,listen_pcm,pcm);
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
	if (job==WRITE) {
		if (result==1) {
			saved=index_now;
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
	snapshot=DOC;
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
	left=0; right=DOC.length;
	columns=0; dragging=0;
	message[0]=0;
	refresh();
}

static void edit(int remove)
{
	if (DOC.a>=DOC.b || DOC.b-DOC.a==DOC.length) return;
	if (index_now==128) {
		strcpy(message,"128 edits reached. Export and reopen to continue.");
		refresh();
		return;
	}
	if (!slice(&history[index_now+1],&DOC,DOC.a,DOC.b,remove)) return;
	if (saved>index_now) saved=-1;
	last=++index_now;
	fit();
}

static void open_wave(const char *path)
{
	if (!wav_read(&src,path)) {
		strcpy(message,"Cannot open file. Choose a mono or stereo PCM WAV at 16, 24 or 32 bits.");
		refresh();
		return;
	}
	const char *base=strrchr(path,'/');
	snprintf(name,sizeof name,"%s",base?base+1:path);
	strcpy(filename,"Edited.wav");
	DOC=(struct cut){.length=src.frames,.n=1,.parts={{0,src.frames}}};
	page=MAIN;
	fit();
}

static int drop(struct vwin *w, const char *path)
{
	(void)w;
	if (src.fd>=0 || page!=MAIN) return 0;
	if (!path) return 1;
	open_wave(path);
	return 0;
}

static int wav_name(const struct dirent *entry)
{
	const char *ext=strrchr(entry->d_name,'.');
	return ext && !strcasecmp(ext,".wav");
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

static void save(void)
{
	if (!filename[0] || strchr(filename,'/') || strpbrk(filename,"\r\n\t")) {
		strcpy(message,"Enter a file name without slashes.");
		refresh(); return;
	}
	const char *ext=strrchr(filename,'.');
	if (!ext || strcasecmp(ext,".wav")) {
		if (strlen(filename)+5>sizeof filename) { strcpy(message,"Choose a shorter name."); refresh(); return; }
		strcat(filename,".wav");
	}
	snprintf(output,sizeof output,"%s/%s",folder,filename);
	start(WRITE,0,0);
}

static int closing(struct vwin *w)
{
	(void)w;
	if (job==WRITE) return 0;
	if (saved==index_now) return 1;
	page=DISCARD; if (job==PLAY) cancel=1; dragging=0; refresh();
	return 0;
}

static void action(unsigned key)
{
	if (job==PLAY && (key==KEY_SPACE || key==KEY_ESC)) { cancel=1; return; }
	if (job!=IDLE) return;
	if (page!=MAIN) {
		if (key==KEY_ESC) { page=MAIN; message[0]=0; refresh(); }
		else if (page==SAVE && key==KEY_ENTER) save();
		return;
	}
	if (src.fd<0) { if (key==KEY_O) picker(); return; }
	dragging=0;
	switch (key) {
	case KEY_S: page=SAVE; message[0]=0; vui_focus_next(&ui); break;
	case KEY_Z: if (index_now) { index_now--; fit(); } break;
	case KEY_Y: if (index_now<last) { index_now++; fit(); } break;
	case KEY_A: fit(); DOC.a=0; DOC.b=DOC.length; break;
	case KEY_ESC: DOC.b=DOC.a; break;
	case KEY_DELETE: edit(1); break;
	case KEY_T: edit(0); break;
	case KEY_F: fit(); break;
	case KEY_EQUAL: if (DOC.b>DOC.a) { left=DOC.a; right=DOC.b; columns=0; } break;
	case KEY_SPACE:
		start(PLAY,DOC.a==DOC.length?0:DOC.a,DOC.b>DOC.a?DOC.b:DOC.length);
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
	if (page==SAVE && k!=KEY_ESC && k!=KEY_ENTER) { vui_key(&ui,k,ch,mods); return; }
	if (mods&VW_CTRL) {
		if (k==KEY_Z && (mods&VW_SHIFT)) k=KEY_Y;
		if (k==KEY_S || k==KEY_A || k==KEY_O || k==KEY_Z || k==KEY_Y || k==KEY_T) action(k);
	} else if (k==KEY_ESC || k==KEY_ENTER || k==KEY_DELETE || k==KEY_SPACE ||
	           k==KEY_F || k==KEY_EQUAL || k==KEY_LEFT || k==KEY_RIGHT) action(k);
}

static void pointer(struct vwin *w, int what, int x, int y, int button)
{
	int pad=28*w->scale, width=w->w-2*pad;
	if (page==MAIN && job==IDLE && src.fd>=0 && width>0) {
		int press=what==VW_PTR_DOWN && button==BTN_LEFT;
		if (press && x>=pad && x<=pad+width && y>=134*w->scale && y<w->h-130*w->scale)
			dragging=1;
		if (dragging) {
			if (what==VW_PTR_LEAVE) { dragging=0; return; }
			Frame p=x<=pad?left:x>=pad+width?right:left+(Frame)((long double)(x-pad)*(right-left)/width+0.5L);
			if (press) anchor=p;
			DOC.a=p<anchor?p:anchor; DOC.b=p>anchor?p:anchor;
			if (what==VW_PTR_UP || what==VW_PTR_LEAVE) dragging=0;
			refresh(); return;
		}
	}
	vui_pointer(&ui,what,x,y,button);
}

static void scroll(struct vwin *w, int x, int y, int dy)
{
	(void)w; (void)x; (void)y;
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

static void waveform(int w,int h)
{
	int s=ui.s, width=(w-56)*s, height=(h-264)*s, x=28*s, y=134*s;
	vk_rrect(ui.cv,16*s,100*s,(w-32)*s,(h-218)*s,14*s,C_PANEL);
	if (job==IDLE && columns!=width) {
		free(peaks);
		peaks=calloc(width*2,sizeof *peaks);
		columns=width; scanned=0;
		if (peaks) start(SCAN,left,right);
	}
	char t[128];
	snprintf(t,sizeof t,"%.3f s",(double)left/src.rate);
	label(28,101,150,t,12,C_TEXT2);
	snprintf(t,sizeof t,"%.3f s",(double)right/src.rate);
	label(w-120,101,100,t,12,C_TEXT2);
	if (job==SCAN || !peaks || columns!=width) {
		label(32,h/2-24,w-64,peaks?"Reading waveform…":"Waveform unavailable",14,C_TEXT2);
		return;
	}
	int a=(int)((long double)(DOC.a-left)*width/(right-left));
	int b=(int)((long double)(DOC.b-left)*width/(right-left));
	if (b>a) vk_rrect(ui.cv,x+a,y,b-a,height,0,vk_blend(C_PANEL,C_ACCENT,84));
	int lane=height/src.channels;
	for (int ch=0;ch<src.channels;ch++) {
		int mid=y+lane*ch+lane/2;
		vk_rrect(ui.cv,x,mid,width,1,0,C_BORDER);
		for (int i=0;i<width;i++) {
			struct peak p=peaks[2*i+ch];
			int high=p.high*(lane/2-5*s), low=p.low*(lane/2-5*s);
			if (high>low) vk_rrect(ui.cv,x+i,mid-high,1,high-low,0,i>=a&&i<b?C_TEXT:C_LIGHT);
		}
	}
	vk_rrect(ui.cv,x+a,y,s,height,0,C_ACCENT);
	if (b>a) vk_rrect(ui.cv,x+b,y,s,height,0,C_ACCENT);
	if (job==PLAY) {
		Frame pos=position;
		if (pos>=left && pos<=right) {
			int cursor=x+(int)((long double)(pos-left)*width/(right-left));
			vk_rrect(ui.cv,cursor-s,y,3*s,height,0,C_BG);
			vk_rrect(ui.cv,cursor,y,s,height,0,C_TEXT);
		}
	}
}

static void draw(struct vwin *w,struct vk_canvas *cv)
{
	vui_begin(&ui,cv);
	int W=cv->w/ui.s,H=cv->h/ui.s, idle=job==IDLE;
	char line[512];
	vk_fill(cv,C_BG);
	vui_top_row(&ui,box(0,0,W,LOOK_TOP));
	label(LOOK_DOTS_W+6,8,W-400,saved==index_now?"V-Editor":"V-Editor  •",16,C_TEXT);
	if (page==DISCARD) {
		label(28,90,W-56,"Close without exporting your edits?",18,C_TEXT);
		if (button(28,146,140,"Keep editing",0,1)) { page=MAIN; refresh(); }
		if (button(180,146,120,"Discard",2,1)) vwin_quit(w);
	} else if (page==SAVE) {
		label(28,86,W-56,"Export WAV to Downloads",18,C_TEXT);
		if (idle) vui_field(&ui,box(28,136,W-56,40),filename,sizeof filename,0,"File name");
		snprintf(line,sizeof line,"%d Hz    /    %d-bit PCM    /    %s    /    %.3f s",src.rate,src.bits,
		         src.channels==1?"Mono":"Stereo",(double)DOC.length/src.rate);
		label(28,184,W-56,line,14,C_TEXT2);
		if (button(28,236,110,"Cancel",0,idle)) action(KEY_ESC);
		if (button(150,236,140,"Export WAV",1,idle)) save();
	} else if (page==PICK) {
		label(24,56,W-180,"WAV files in Downloads",17,C_TEXT);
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
	} else if (src.fd<0) {
		int cx=W/2, cy=H/2;
		vk_rrect(cv,20*ui.s,60*ui.s,(W-40)*ui.s,(H-120)*ui.s,16*ui.s,C_PANEL);
		for (int i=-8;i<=8;i++) {
			int amp=5+(int)(24*fabs(cos(i*0.72))*(9-abs(i))/9);
			vk_rrect(cv,(cx+i*7-2)*ui.s,(cy-68-amp)*ui.s,4*ui.s,2*amp*ui.s,2*ui.s,C_LIGHT);
		}
		label(cx-102,cy-28,250,"Drop a WAV file here",20,C_TEXT);
		label(cx-127,cy+6,290,"Mono or stereo   ·   16, 24 or 32-bit PCM",13,C_TEXT2);
		if (button(cx-80,cy+60,160,"Open WAV",1,1)) picker();
	} else {
		if (button(W-310,7,78,"Undo",0,idle&&index_now)) action(KEY_Z);
		if (button(W-224,7,78,"Redo",0,idle&&index_now<last)) action(KEY_Y);
		if (button(W-138,7,122,"Export WAV",1,idle)) action(KEY_S);
		label(22,58,W-318,name,16,C_TEXT);
		snprintf(line,sizeof line,"%d Hz    /    %d-bit PCM    /    %s",src.rate,src.bits,src.channels==1?"Mono":"Stereo");
		label(W-276,58,262,line,14,C_TEXT2);
		waveform(W,H);
		snprintf(line,sizeof line,"%.4f – %.4f s     ·     %lld frames selected",(double)DOC.a/src.rate,
		         (double)DOC.b/src.rate,(long long)(DOC.b-DOC.a));
		label(22,H-114,W-44,line,13,C_TEXT2);
		int sel=idle && DOC.b>DOC.a, partial=sel && DOC.b-DOC.a<DOC.length;
		if (button(18,H-76,108,job==PLAY?"Stop":"Play",1,idle||job==PLAY)) action(KEY_SPACE);
		if (button(138,H-76,102,"Trim",0,partial)) action(KEY_T);
		if (button(248,H-76,102,"Delete",0,partial)) action(KEY_DELETE);
		if (button(W-250,H-76,146,"Zoom selection",0,sel)) action(KEY_EQUAL);
		if (button(W-96,H-76,78,"Fit",0,idle)) action(KEY_F);
	}
	label(20,H-38,W-40,job==WRITE?"Exporting WAV…":job==PLAY?"Playing preview":message[0]?message:
	      page==MAIN&&src.fd>=0?"Drag to select   ·   Trim keeps the selection   ·   Space plays   ·   Esc clears":"",13,C_TEXT2);
	vui_end(&ui);
}

int main(int argc,char **argv)
{
	static const struct vwin_ops ops={.draw=draw,.pointer=pointer,.scroll=scroll,.key=key,.drop=drop,.close=closing};
	struct vwin *w=vwin_create("V-Editor","veditor",LOOK_WIDTH(560),560,640,380,&ops,NULL);
	if (!w || pipe(done) || vwin_watch_fd(w,done[0],finished,NULL)) return 1;
	vui_init(&ui,w);
	ui.caret_still=1;
	snprintf(folder,sizeof folder,"%s/Downloads",getenv("HOME")?getenv("HOME"):"/home/app");
	if (argc==2) open_wave(argv[1]);
	vwin_run(w);
	if (job!=IDLE) { cancel=1; pthread_join(worker,NULL); }
	vwin_destroy(w);
	return 0;
}
