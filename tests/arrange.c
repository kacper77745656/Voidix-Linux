/* cc -Idesktop/vapps tests/arrange.c desktop/vapps/{arrange,project,editwav}.c -lm */
#include "arrange.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static int16_t pcm[8192],got[16384],before[16384];
static int count;
static int fill(void *ctx,wave_sink fn,void *out)
{
	(void)ctx;
	for (int i=0;i<8192;i++) pcm[i]=i+1;
	return fn(out,(unsigned char *)pcm,4096);
}
static int sink(void *ctx,const unsigned char *buf,int n)
{
	(void)ctx;
	assert(n>0 && n<=1024 && count+n<=8192);
	memcpy(got+count*2,buf,n*4);
	count+=n;
	return 1;
}
static void render(struct session *d,struct song *s)
{
	count=0;
	struct arrangement a={d,s,0,s->length,NULL};
	assert(arrange_stream(&a,sink,NULL) && count==s->length);
}
int main(void)
{
	char dir[]="/tmp/arrange.XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	struct source fmt={.rate=48000,.bits=16,.channels=2,.stride=4};
	assert(write_wave(&fmt,4096,"tone.wav",fill,NULL)==1);
	struct session d={.names={"First","Second"}};
	struct song s={.bpm=120,.fx=DEFAULT_FX};
	assert(wav_read(d.sources,"tone.wav") && add_track(&s,4096,0));
	s.a=s.b=2048;
	assert(arrange(&s,0,SPLIT,0) && s.n==2);
	render(&d,&s);
	assert(!memcmp(pcm,got,sizeof pcm));
	struct song processed=s;
	for (int kind=CRUSH;kind<=WOW;kind++) {
		processed.mixer[0].chain[0]=(struct unit){kind,96,0};
		render(&d,&processed);
		assert(memcmp(pcm,got,sizeof pcm));
		processed.mixer[0].chain[0].bypass=1;
		render(&d,&processed);
		assert(!memcmp(pcm,got,sizeof pcm));
	}
	processed.mixer[0].enabled=3;
	memset(processed.mixer[0].curve[0],100,POINTS);
	render(&d,&processed);
	assert(got[2048]==pcm[2048] && got[2049]==0);
	memset(processed.mixer[0].curve[0],0,POINTS);
	render(&d,&processed);
	for (int i=0;i<8192;i++) assert(!got[i]);
	struct song copy=s;
	assert(arrange(&copy,0,CROSSFADE,480) && copy.length==3616);
	render(&d,&copy);
	assert(got[3200]>pcm[3200] && got[3200]<pcm[4160]);
	s.a=0; s.b=2048;
	assert(arrange(&s,0,DUPLICATE,0) && s.length==6144);
	render(&d,&s);
	assert(!memcmp(got,got+4096,8192));
	struct song hole=s;
	hole.a=1024; hole.b=2048;
	assert(arrange(&hole,0,CLEAR,0) && hole.length==6144 && hole.a==1024 && hole.b==1024);
	render(&d,&hole);
	assert(!got[2048] && !got[4095] && got[4096]==pcm[0]);
	assert(arrange(&s,0,REMOVE,0) && s.length==4096);
	s.a=2048;s.b=4096;
	assert(arrange(&s,0,MOVE,512) && s.length==4608);
	render(&d,&s);
	assert(!got[4100] && got[5120]==pcm[4096]);
	assert(wav_read(d.sources+1,"tone.wav") && add_track(&s,4096,0));
	render(&d,&s);
	assert(got[0]==2 && got[1]==4);
	s.mixer[1].mute=1;
	render(&d,&s); assert(got[0]==1);
	s.mixer[1].mute=0; s.mixer[1].solo=1;
	render(&d,&s); assert(!memcmp(got,pcm,sizeof pcm));
	s.mixer[1].automation[0]=-100;
	render(&d,&s); assert(got[0]==0 && got[1000]<pcm[1000]);
	s.mixer[1].solo=0;
	s.steps[0]=1 | (1u<<DRUMS);
	s.bars[3]=2;
	s.steps[2*STEPS]=7;
	s.mixer[0].send=50;
	s.fx.v[GAIN]=-8;
	render(&d,&s); assert(got[400]!=pcm[400]);
	memcpy(before,got,count*4);
	assert(project_save("test.vmedia",&d,&s)==1 && project_save("test.vmedia",&d,&s)==-1);
	release_sources(&d,0,2);
	assert(!unlink("tone.wav"));
	struct song restored;
	assert(project_load("test.vmedia",&d,&restored));
	assert(restored.bars[3]==2 && restored.steps[2*STEPS]==7 && restored.mixer[0].send==50);
	assert(restored.fx.v[GAIN]==-8 && restored.steps[0]==9);
	render(&d,&restored); assert(!memcmp(before,got,count*4));
	assert(!restored.fx.v[ADVANCED]);
	restored.fx.v[ADVANCED]=1;
	restored.fx.v[EQ_FIRST+3]=-7;
	assert(project_save("advanced.vmedia",&d,&restored)==1);
	release_sources(&d,0,2);
	assert(project_load("advanced.vmedia",&d,&restored));
	assert(restored.fx.v[ADVANCED] && restored.fx.v[EQ_FIRST+3]==-7);
	release_sources(&d,0,2);
	assert(!unlink("advanced.vmedia"));
	assert(!truncate("test.vmedia",3000) && !project_load("test.vmedia",&d,&s));
	struct song typed={.bpm=120,.fx=DEFAULT_FX};
	struct session instruments={.names={"Beats","Piano"}};
	for (int i=0;i<2;i++) {
		instruments.sources[i]=fmt;
		instruments.sources[i].fd=-1;
		instruments.sources[i].frames=4096;
		assert(add_track(&typed,4096,0));
	}
	typed.sequence[0]=(struct sequence){.instrument=BEAT_TRACK,.octave=4,.steps={1}};
	typed.sequence[1]=(struct sequence){.instrument=PIANO_TRACK,.octave=4,.steps={1u<<DRUMS}};
	render(&instruments,&typed);
	memcpy(before,got,count*4);
	assert(split_clip(&typed,1,1800) && typed.n==3 && typed.clips[0].len==4096);
	render(&instruments,&typed);
	assert(!memcmp(before,got,count*4));
	typed.mixer[0].mute=1;
	render(&instruments,&typed);
	assert(memcmp(before,got,count*4));
	int16_t piano[8192];
	memcpy(piano,got,count*4);
	for (int kind=BASS_TRACK;kind<=SYNTH_TRACK;kind++) {
		typed.sequence[1].instrument=kind;
		render(&instruments,&typed);
		assert(memcmp(piano,got,count*4));
	}
	typed.sequence[1].instrument=PIANO_TRACK;
	typed.mixer[0].mute=0;
	assert(project_save("instruments.vmedia",&instruments,&typed)==1);
	assert(project_load("instruments.vmedia",&d,&restored));
	assert(restored.sequence[0].instrument==BEAT_TRACK && restored.sequence[1].instrument==PIANO_TRACK);
	assert(restored.sequence[0].steps[0]==1 && restored.sequence[1].steps[0]==1u<<DRUMS);
	assert(d.sources[0].fd==-1 && d.sources[1].fd==-1);
	render(&d,&restored);
	assert(!memcmp(before,got,count*4));
	release_sources(&d,0,2);
	assert(write_wave(&fmt,4096,"tone.wav",fill,NULL)==1);
	assert(wav_read(instruments.sources+2,"tone.wav") && add_track(&typed,4096,0));
	strcpy(instruments.names[2],"Audio");
	render(&instruments,&typed);
	memcpy(before,got,count*4);
	strcpy(typed.clips[0].title,"Verse A"); typed.clips[0].color=3;
	assert(project_save("mixed.vmedia",&instruments,&typed)==1);
	release_sources(&instruments,0,3);
	assert(!unlink("tone.wav"));
	assert(project_load("mixed.vmedia",&d,&restored));
	assert(!strcmp(restored.clips[0].title,"Verse A") && restored.clips[0].color==3);
	render(&d,&restored);
	assert(!memcmp(before,got,count*4));
	release_sources(&d,0,3);
	/* Autosave: the edits alone, on top of a full copy whose recordings they share. Rows may be empty. */
	struct session full,joined;
	struct song edits,back;
	assert(project_load("mixed.vmedia",&full,&edits) && edits.tracks==3);
	int from[TRACKS]={-1,-1,2};
	assert(edits_save("edits.vmedia",&full,&edits,from));
	struct stat small,large;
	assert(!stat("edits.vmedia",&small) && !stat("mixed.vmedia",&large) && small.st_size+16000<large.st_size);
	assert(edits_load("edits.vmedia",&full,3,&joined,&back));
	render(&joined,&back);
	assert(!memcmp(before,got,count*4));
	release_sources(&joined,0,3);
	assert(!edits_load("edits.vmedia",&full,2,&joined,&back) && !edits_load("mixed.vmedia",&full,3,&joined,&back));
	assert(!project_load("edits.vmedia",&joined,&back));
	edits.a=0; edits.b=edits.length;
	int clips=edits.n;
	assert(arrange(&edits,2,CLEAR,0) && edits.n==clips-1);
	for (int i=0;i<2;i++) { edits.a=0; edits.b=edits.length; assert(arrange(&edits,i,REMOVE,0)); }
	assert(!edits.n && !edits.length && edits.tracks==3);
	assert(project_save("empty.vmedia",&full,&edits)==1 && project_load("empty.vmedia",&joined,&back));
	assert(!back.n && back.tracks==3 && !back.length);
	release_sources(&joined,0,3); release_sources(&full,0,3);
	assert(!unlink("edits.vmedia") && !unlink("empty.vmedia"));
	assert(!unlink("mixed.vmedia"));
	assert(!unlink("instruments.vmedia"));
	assert(!unlink("test.vmedia") && !chdir("/") && !rmdir(dir));
	puts("Arrangement, independent instruments, pointer split, mixer, automation, autosaved edits and portable projects passed");
}
