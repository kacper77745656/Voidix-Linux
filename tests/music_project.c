/* V-Music plays V-Media's songs: the same sound as V-Media's export, from any place on.
   cd into a plain build's desktop, then:
   cc -Ivapps ../tests/music_project.c vapps/{music_project,music_audio,arrange,project,editwav,mediafx,stretch}.o \
      -lasound -lavfilter -lavformat -lavcodec -lswresample -lavutil -lstdc++ -lm -o /tmp/music-project
   Run it in an empty folder. With a .vmedia file: looks at that one, and how fast it is mixed. */
#include "arrange.h"
#include "music_audio.h"
#include "music_project.h"
#include <assert.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static double *sound;
static int64_t heard,room,most;
static struct playback p;
static int listen_to(void *ctx,double *samples,int frames,int rate,int channels)
{
	(void)ctx;
	assert(frames>0 && frames<=1024 && rate==p.output_rate && channels==p.channels);
	if (heard+frames>room) { room=2*(heard+frames); sound=realloc(sound,room*channels*sizeof *sound); assert(sound); }
	memcpy(sound+heard*channels,samples,frames*channels*sizeof *samples);
	heard+=frames;
	if (most && heard>=most) p.stop=1;
	return 1;
}

static double play(const char *path,int64_t start,int64_t end)
{
	struct timespec a,b;
	heard=0;
	p=(struct playback){.notify=-1,.start=start,.end=end,.output=listen_to};
	snprintf(p.path,sizeof p.path,"%s",path);
	clock_gettime(CLOCK_MONOTONIC,&a);
	project_play(&p);
	clock_gettime(CLOCK_MONOTONIC,&b);
	return b.tv_sec-a.tv_sec+(b.tv_nsec-a.tv_nsec)*1e-9;
}

/* How far the sound from `at` on is from the same place of `whole`: the largest difference, in dB of full scale. */
static double differs(const double *whole,int64_t total,int64_t at)
{
	double worst=0;
	assert(at+heard<=total);
	for (int64_t i=0;i<heard*p.channels;i++) worst=fmax(worst,fabs(sound[i]-whole[at*p.channels+i]));
	return 20*log10(worst+1e-12);
}

static double *keep(void)
{
	double *copy=malloc(heard*p.channels*sizeof *copy);
	assert(copy);
	memcpy(copy,sound,heard*p.channels*sizeof *copy);
	return copy;
}

static void look(const char *path)
{
	double took=play(path,0,0);
	if (p.error) { printf("%s\n",p.error); exit(1); }
	double *whole=keep();
	int64_t total=heard;
	printf("%d Hz, %d channels, %.1f s, mixed in %.2f s (%.0f times as fast as it plays)\n",p.output_rate,p.channels,
	       p.duration*1e-6,took,total/(double)p.output_rate/took);
	assert(llabs(p.duration*p.output_rate/1000000-total)<=1);
	for (int i=1;i<4;i++) {
		int64_t at=total*i/4;
		most=1;
		took=play(path,llround(at*1e6/p.output_rate),0);
		most=0;
		printf("from %.1f s: starts after %.0f ms",at*1./p.output_rate,took*1e3);
		play(path,llround(at*1e6/p.output_rate),llround(at*1e6/p.output_rate)+3000000);
		printf(", differs by %.0f dB\n",differs(whole,total,at));
	}
	free(whole);
}

enum { RATE=48000, LONG=6*RATE };
static void song(struct session *d,struct song *s,int bits)
{
	empty_session(d);
	memset(s,0,sizeof *s);
	int fd=open("tone.pcm",O_RDWR|O_CREAT|O_TRUNC,0600);
	assert(fd>=0);
	static int16_t pcm[LONG*2];
	for (int i=0;i<LONG;i++) {
		pcm[2*i]=8000*sin(i*2*M_PI*330/RATE)*(i%RATE<RATE/4);
		pcm[2*i+1]=6000*sin(i*2*M_PI*523/RATE)*(i%RATE<RATE/3);
	}
	assert(write(fd,pcm,sizeof pcm)==sizeof pcm);
	d->sources[0]=(struct source){.fd=fd,.channels=2,.bits=16,.stride=4,.rate=RATE,.frames=LONG};
	assert(!fstat(fd,&d->sources[0].original));
	strcpy(d->names[0],"tone");
	s->fx=DEFAULT_FX;
	s->bpm=120;
	s->format=(struct source){.fd=-1,.channels=2,.bits=bits,.stride=bits/4,.rate=RATE};
	assert(add_track(s,0,LONG,0));
	s->tracks=2;
	s->sequence[1].instrument=ORGAN_TRACK;
	s->sequence[1].octave=4;
	s->sequence[1].kit=0;
	for (int k=0;k<STEPS;k+=3) s->sequence[1].steps[k]=1<<(3+k%12);
	s->clips[s->n++]=(struct clip){.track=1,.len=LONG,.pattern=1,.gain=-6};
	s->mixer[0].send=40; s->mixer[1].room=30;
	extent(s);
}

/* The export V-Media writes, as numbers. */
static double *export(const struct session *d,struct song *s,int64_t *frames)
{
	struct cut whole={.length=s->length};
	struct arrangement a={.session=d,.song=s,.b=s->length};
	struct render r={.s=&s->format,.cut=&whole,.b=s->length,.fx=effects_on(s->fx),.input=arrange_double,.context=&a,.floating=1};
	assert(save_mix(&r,"export.wav")==1);
	struct source w;
	assert(wav_read(&w,"export.wav"));
	*frames=w.frames;
	unsigned char *raw=malloc(w.frames*w.stride);
	double *out=malloc(w.frames*w.channels*sizeof *out);
	assert(raw && out && pread(w.fd,raw,w.frames*w.stride,w.offset)==w.frames*w.stride);
	for (int64_t i=0;i<w.frames*w.channels;i++) out[i]=sample32(raw+i*(w.bits/8),w.bits)/2147483648.;
	free(raw); close(w.fd); unlink("export.wav");
	return out;
}

static void same(int bits,int speed,int wet,const char *what)
{
	static struct session d;
	static struct song s;
	song(&d,&s,bits);
	s.fx.v[SPEED]=speed;
	s.fx.v[WET]=wet; s.fx.v[ECHO]=wet; s.fx.tail=wet>0;
	int64_t frames;
	double *want=export(&d,&s,&frames);
	assert(project_save("song.vmedia",&d,&s)==1);
	play("song.vmedia",0,0);
	assert(!p.error && heard==frames && !p.reached_end);
	assert(p.duration==llround(frames*1e6/RATE) && p.output_rate==RATE && p.channels==2);
	double far=differs(want,frames,0);
	assert(far<(bits==16?-83:-180));             /* 16 bits: the export's own rounding */
	double *whole=keep();
	/* From the middle, and from inside the tail: as loud as if it had played up to there. */
	for (int i=1;i<20;i++) {
		int64_t at=frames*i/20;
		play("song.vmedia",llround(at*1e6/RATE),0);
		assert(!p.error && llabs(heard-(frames-at))<=1);
		if (speed==100) assert(differs(whole,frames,at)<-55);
	}
	/* Past the end there is nothing, and that is no error. */
	play("song.vmedia",p.duration+1000,0);
	assert(!p.error && !heard);
	/* A loop ends where it should. */
	play("song.vmedia",1000000,1500000);
	assert(!p.error && p.reached_end && heard==RATE/2);
	/* Stopping stops. */
	most=5000;
	play("song.vmedia",0,0);
	assert(p.stop && heard<most+1024);
	most=0;
	printf("%s: %.0f dB from the export\n",what,far);
	free(want); free(whole); release_sources(&d);
	unlink("song.vmedia"); unlink("tone.pcm");
}

int main(int argc,char **argv)
{
	if (argc>1) { look(argv[1]); return 0; }
	same(32,100,0,"32 bits");
	same(16,100,0,"16 bits");
	same(32,100,35,"with room and echo");
	same(32,150,35,"faster");
	same(32,60,0,"slower");

	/* Probing: how long it is, and nothing is played. */
	static struct session d;
	static struct song s;
	song(&d,&s,32);
	assert(project_save("song.vmedia",&d,&s)==1);
	p=(struct playback){.notify=-1,.probe=1};
	strcpy(p.path,"song.vmedia");
	project_play(&p);
	assert(!p.error && p.duration==6000000);
	/* A sound that is not installed, no clips, not a song at all, and a file that is cut off. */
	s.sequence[1].patch=0xffffff;
	unlink("song.vmedia");
	assert(project_save("song.vmedia",&d,&s)==1);
	play("song.vmedia",0,0);
	assert(p.error && strstr(p.error,"not installed") && !heard);
	s.sequence[1].patch=0; s.n=0; extent(&s);
	unlink("song.vmedia");
	assert(project_save("song.vmedia",&d,&s)==1);
	play("song.vmedia",0,0);
	assert(p.error && strstr(p.error,"empty") && !heard);
	assert(!truncate("song.vmedia",5000));
	play("song.vmedia",0,0);
	assert(p.error && strstr(p.error,"Cannot read") && !heard);
	unlink("song.vmedia"); unlink("tone.pcm");
	play("song.vmedia",0,0);
	assert(p.error && strstr(p.error,"unavailable"));
	release_sources(&d);
	puts("V-Media songs in V-Music passed");
	return 0;
}
