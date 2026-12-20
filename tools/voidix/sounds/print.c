/* One-shot CLAP effect host. Input and output are interleaved signed PCM.
   Only the two pinned plug-ins beside this executable are accepted. */
#include <clap/clap.h>
#include <dlfcn.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdatomic.h>

static const void *extensions(const clap_host_t *host,const char *id) { return NULL; }
static void ignore(const clap_host_t *host) {}
static atomic_int pending;
static void callback(const clap_host_t *host) { pending=1; }
static const clap_host_t host={CLAP_VERSION,NULL,"V-Media","Voidix","","1",extensions,ignore,ignore,callback};
static uint32_t count(const clap_input_events_t *list) { return 0; }
static const clap_event_header_t *get(const clap_input_events_t *list,uint32_t i) { return NULL; }
static bool accept(const clap_output_events_t *list,const clap_event_header_t *ev) { return true; }
static const clap_plugin_t *plugin;
struct source { unsigned char *p; int remaining; };
static int64_t read_state(const clap_istream_t *s,void *data,uint64_t count)
{
	struct source *src=s->ctx;
	if (count>(unsigned)src->remaining) count=src->remaining;
	memcpy(data,src->p,count); src->p+=count; src->remaining-=count; return count;
}
static int set_effect(const char *fx)
{
	const clap_plugin_state_t *state=plugin->get_extension(plugin,CLAP_EXT_STATE);
	unsigned char doc[512]="VC2!";
	int n=snprintf((char *)doc+8,sizeof doc-8,"<awconsolidated streamingVersion=\"8524\" currentProcessorName=\"%s\" inlev=\"0.5011872\" outlev=\"0.5011872\" %s/>",fx,
		!strcmp(fx,"ToTape6")?"awp_0=\"0.5\" awp_1=\"0.5\" awp_2=\"0.5\" awp_3=\"0.5\" awp_4=\"0.5\" awp_5=\"1\"":
		"awp_0=\"0.2\" awp_1=\"0.34\" awp_2=\"0.32\" awp_3=\"0.16\"");
	memcpy(doc+4,&n,4);
	struct source src={doc,n+9};
	clap_istream_t stream={&src,read_state};
	return state && state->load(plugin,&stream);
}

int main(int argc,char **argv)
{
	if (argc!=6) return 1;
	int mode=atoi(argv[1]),rate=atoi(argv[2]),bytes=atoi(argv[3])/8,nc=atoi(argv[4]);
	long long length=atoll(argv[5]);
	if (mode<1 || mode>3 || rate<8000 || rate>192000 || bytes<2 || bytes>4 || nc<1 || nc>2 || length<1) return 2;
	char path[4096];
	ssize_t n=readlink("/proc/self/exe",path,sizeof path-24);
	if (n<0 || n>=(int)sizeof path-24) return 3;
	path[n]=0;
	strcpy(strrchr(path,'/')+1,mode==1?"chow.clap":"air.clap");
	void *handle=dlopen(path,RTLD_NOW|RTLD_LOCAL);
	if (!handle) return 4;
	const clap_plugin_entry_t *entry=dlsym(handle,"clap_entry");
	if (!entry || !entry->init(path)) return 5;
	const clap_plugin_factory_t *factory=entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
	if (!factory) return 6;
	plugin=factory->create_plugin(factory,&host,mode==1?"org.chowdsp.CHOWTapeModel":"com.airwindows.consolidated");
	if (!plugin || !plugin->init(plugin)) return 7;
	if (mode>1 && !set_effect(mode==2?"ToTape6":"ToVinyl4")) return 8;
	if (!plugin->activate(plugin,rate,1,512) || !plugin->start_processing(plugin)) return 9;
	const clap_plugin_latency_t *lat=plugin->get_extension(plugin,CLAP_EXT_LATENCY);
	long long latency=lat?lat->get(plugin):0;
	if (latency>rate*4LL) return 10;
	clap_input_events_t input={NULL,count,get};
	clap_output_events_t output={NULL,accept};
	for (long long pos=0;pos<length+latency;) {
		int frames=length+latency-pos>512?512:length+latency-pos;
		unsigned char buf[4096]={0};
		int read_frames=pos>=length?0:pos+frames>length?length-pos:frames;
		if (fread(buf,bytes*nc,read_frames,stdin)!=(size_t)read_frames) return 11;
		float a[512],b[512],c[512]={0},d[512]={0},*in[]={a,b},*out[]={c,d};
		for (int i=0;i<frames;i++) for (int ch=0;ch<2;ch++) {
			uint32_t v=0;
			memcpy(&v,buf+(i*nc+ch%nc)*bytes,bytes);
			in[ch][i]=(int32_t)(v<<(32-bytes*8))/2147483648.;
		}
		clap_audio_buffer_t src={.data32=in,.channel_count=2},dst={.data32=out,.channel_count=2};
		clap_process_t proc={.steady_time=pos,.frames_count=frames,.audio_inputs=&src,.audio_inputs_count=1,
		                     .audio_outputs=&dst,.audio_outputs_count=1,.in_events=&input,.out_events=&output};
		if (atomic_exchange(&pending,0)) plugin->on_main_thread(plugin);
		if (plugin->process(plugin,&proc)==CLAP_PROCESS_ERROR) return 12;
		int written=0;
		for (int i=0;i<frames;i++) if (pos+i>=latency) for (int ch=0;ch<nc;ch++) {
			double value=nc==1?(c[i]+d[i])*.5:out[ch][i];
			if (!isfinite(value)) return 13;
			uint32_t word=(uint32_t)(int32_t)llround(fmin(2147483647.,fmax(-2147483648.,value*2147483648.)));
			word>>=32-bytes*8;
			memcpy(buf+written,&word,bytes); written+=bytes;
		}
		if (fwrite(buf,1,written,stdout)!=(size_t)written) return 14;
		pos+=frames;
	}
	plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); entry->deinit();
	return fflush(stdout)!=0;
}
