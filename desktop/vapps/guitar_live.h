/* One capture worker owns the ALSA streams. Only block-boundary controls
   cross threads. Monitoring alone never creates a clip. */
#include "guitar.h"
static const char *guitar_names[G_COUNT]={"Clean","Nylon","Steel","Lo-fi Tape","Dusty","Drift"};
static atomic_int guitar_tone=G_NYLON,guitar_mix=100,guitar_gain=90,guitar_record,guitar_peak;
static int guitar_active,guitar_error;
static atomic_int guitar_boost=12,guitar_sampled=0,guitar_key,guitar_limiting;
static const int16_t *guitar_samples[G_COUNT];

static void guitar_load(void)
{
	/* Map before starting the capture thread. Keep real-time work free of file I/O. */
	for (int i=0;i<patch_count;i++) {
		struct patch *p=patches+i;
		if (strcmp(p->category,"Guitars")) continue;
		int tone=!strcmp(p->name,"Nylon Guitar")?G_NYLON:!strcmp(p->name,"Steel Guitar")?G_STEEL:0;
		if (tone && map_patch(p)) guitar_samples[tone]=p->pcm;
	}
}

static int guitar_stream(void)
{
	snd_pcm_t *in=NULL,*out=NULL;
	int rate=frozen.tracks?frozen.format.rate:48000,playing=0,peak=0,started=0;
	pthread_t player;
	struct guitar_fx fx;
	guitar_setup(&fx,guitar_tone,rate);
	take=(struct source){.fd=-1};
	guitar_error=1;
	if (snd_pcm_open(&in,"voidix_guitar",SND_PCM_STREAM_CAPTURE,0)<0) goto end;
	if (snd_pcm_set_params(in,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,rate,1,80000)<0) goto end;
	guitar_error=2;
	if (snd_pcm_open(&out,"default",SND_PCM_STREAM_PLAYBACK,0)<0) goto end;
	if (snd_pcm_set_params(out,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,rate,1,60000)<0) goto end;
	/* Allow for the initial hardware buffer fill. A slow output must not stall capture. */
	snd_pcm_sw_params_t *params;
	snd_pcm_sw_params_alloca(&params);
	if (snd_pcm_sw_params_current(out,params)<0 ||
	    snd_pcm_sw_params_set_start_threshold(out,params,rate/40)<0 ||
	    snd_pcm_sw_params(out,params)<0 || snd_pcm_nonblock(out,1)<0) goto end;
	int elapsed=0;
	while (!cancel) {
		int16_t buf[1920];
		int block=rate/200;
		if (block<1 || block>(int)(sizeof buf/sizeof buf[0]/2)) { guitar_error=1; break; }
		int n=snd_pcm_readi(in,buf,block);
		if (n==-EPIPE && snd_pcm_prepare(in)>=0) continue;
		if (n<=0) { guitar_error=1; break; }
		int preset=guitar_tone;
		int mode=guitar_sampled;
		const int16_t *samples=mode?guitar_samples[preset]:NULL;
		if (preset!=fx.preset || fx.pick.bank!=samples) {
			guitar_setup(&fx,preset,rate);
			if (samples) pick_setup(&fx.pick,samples,rate);
			fx.mix=guitar_mix*.01;
		}
		fx.boost=guitar_boost;
		int value=guitar_process(&fx,buf,n,guitar_mix,guitar_gain);
		if (value>peak) peak=value;
		if (guitar_record) {
			if (!started) {
				if (!temp_audio(&take,rate,16)) { guitar_error=3; break; }
				started=1;
				playing=frozen.tracks && from<frozen.length && !pthread_create(&player,NULL,backing,NULL);
			}
			if (write(take.fd,buf,n*4)!=n*4) { guitar_error=3; break; }
			take.frames+=n;
			position=from+take.frames;
		}
		guitar_error=0;
		for (int i=0,retry=1;i<n && !cancel;) {
			int sent=snd_pcm_writei(out,buf+2*i,n-i);
			/* Retry the same frames once. Bound backpressure to one input block. */
			if (sent==-EPIPE || sent==-EAGAIN) {
				if (!retry) break;
				retry=0;
				int ready=sent==-EPIPE?snd_pcm_prepare(out):snd_pcm_wait(out,5);
				if (ready==-EPIPE) ready=snd_pcm_prepare(out);
				if (ready<0) { guitar_error=2; goto end; }
				continue;
			}
			if (sent<=0) { guitar_error=2; goto end; }
			i+=sent;
		}
		elapsed+=n;
		if (elapsed>=rate/24) {
			guitar_key=fx.pick.note; guitar_limiting=fx.limited!=0;
			guitar_peak=(peak*100+32767)/32768;
			elapsed=peak=0;
			if (!atomic_exchange(&pending,1) && write(done[1],"+",1)!=1) break;
		}
	}
end:
	if (in) snd_pcm_close(in);
	if (out) { snd_pcm_drop(out); snd_pcm_close(out); }
	if (playing) {
		int stopped=atomic_exchange(&cancel,1);
		pthread_join(player,NULL);
		if (!stopped) cancel=0;
	}
	if (take.fd>=0) {
		if (take.frames && !fstat(take.fd,&take.original)) return 1;
		close(take.fd);
	}
	return 0;
}
