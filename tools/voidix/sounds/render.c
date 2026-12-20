/* Offline instrument renderer. Only load the pinned local engines. */
#include <clap/clap.h>
#include <fluidsynth.h>
#include <sfizz.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

enum { RATE=24000, BLOCK=256, FRAMES=RATE*4 };
static const clap_plugin_t *plugin;
static const clap_plugin_entry_t *entry;
static const void *extensions(const clap_host_t *h,const char *id) { return NULL; }
static void ignore(const clap_host_t *h) {}
static int requested;
static void callback(const clap_host_t *h) { requested=1; }
static const clap_host_t host={CLAP_VERSION,NULL,"V-Media","Voidix","","1",extensions,ignore,ignore,callback};
static uint32_t count(const clap_input_events_t *list) { return list->ctx!=NULL; }
static const clap_event_header_t *get(const clap_input_events_t *list,uint32_t i) { return i?NULL:list->ctx; }
static bool accept(const clap_output_events_t *list,const clap_event_header_t *ev) { return true; }

static int load_surge(const char *path,const char *preset)
{
	void *handle=dlopen(path,RTLD_NOW|RTLD_LOCAL);
	if (!handle) { fprintf(stderr,"%s\n",dlerror()); return 0; }
	entry=dlsym(handle,"clap_entry");
	if (!entry || !clap_version_is_compatible(entry->clap_version) || !entry->init(path)) return 0;
	const clap_plugin_factory_t *f=entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
	if (!f || !f->get_plugin_count(f)) return 0;
	plugin=f->create_plugin(f,&host,f->get_plugin_descriptor(f,0)->id);
	if (!plugin || !plugin->init(plugin)) return 0;
	const clap_plugin_preset_load_t *p=plugin->get_extension(plugin,CLAP_EXT_PRESET_LOAD);
	if (!p || !p->from_location(plugin,CLAP_PRESET_DISCOVERY_LOCATION_FILE,preset,NULL)) {
		fprintf(stderr,"Cannot load factory preset\n"); return 0;
	}
	if (!plugin->activate(plugin,RATE,1,BLOCK)) return 0;
	return plugin->start_processing(plugin);
}

static int surge_block(float **channels,int n,int key)
{
	clap_audio_buffer_t out={.data32=channels,.channel_count=2};
	clap_event_midi_t ev={{sizeof ev,0,CLAP_CORE_EVENT_SPACE_ID,CLAP_EVENT_MIDI,0},0,{0x90,key,100}};
	clap_input_events_t events={key?(void *)&ev:NULL,count,get};
	clap_output_events_t sink={NULL,accept};
	clap_process_t process={.steady_time=-1,.frames_count=n,.audio_outputs=&out,.audio_outputs_count=1,
	                         .in_events=&events,.out_events=&sink};
	if (requested) { requested=0; plugin->on_main_thread(plugin); }
	return plugin->process(plugin,&process)!=CLAP_PROCESS_ERROR;
}

int main(int argc,char **argv)
{
	if (argc!=7) return 1;
	int bank=atoi(argv[3]),program=atoi(argv[4]),kit=bank==128;
	fluid_settings_t *settings=NULL;
	fluid_synth_t *fluid=NULL;
	sfizz_synth_t *sf=NULL;
	if (!strcmp(argv[1],"fluid")) {
		settings=new_fluid_settings();
		fluid_settings_setnum(settings,"synth.sample-rate",RATE);
		fluid_settings_setint(settings,"synth.reverb.active",0);
		fluid_settings_setint(settings,"synth.chorus.active",0);
		fluid_settings_setint(settings,"synth.cpu-cores",1);
		fluid=new_fluid_synth(settings);
		if (!fluid) return 2;
		int id=fluid_synth_sfload(fluid,argv[2],0);
		if (id<0 || fluid_synth_program_select(fluid,kit?9:0,id,bank,program)!=FLUID_OK) return 3;
	} else if (!strcmp(argv[1],"sfizz")) {
		sf=sfizz_create_synth();
		if (!sf) return 4;
		sfizz_set_sample_rate(sf,RATE);
		sfizz_set_samples_per_block(sf,BLOCK);
		if (!sfizz_load_file(sf,argv[2])) return 5;
	} else if (!load_surge(argv[1],argv[2])) return 6;
	FILE *f=fopen(argv[5],"wb");
	if (!f) return 7;
	float *pcm=calloc(FRAMES,sizeof *pcm);
	if (!pcm) return 8;
	double peak=0;
	int style=atoi(argv[6]);
	for (int i=0;i<(kit?6:16);i++) {
		int keys[]={36,38,42,39,46,45};
		int key=kit?keys[i]:24+5*i;
		if (fluid) {
			fluid_synth_all_sounds_off(fluid,-1);
			fluid_synth_noteon(fluid,kit?9:0,key,100);
		} else if (sf) {
			sfizz_all_sound_off(sf);
			sfizz_send_note_on(sf,0,key,100);
		} else plugin->reset(plugin);
		for (int j=0;j<FRAMES;j+=BLOCK) {
			int n=FRAMES-j<BLOCK?FRAMES-j:BLOCK;
			float a[BLOCK]={0},b[BLOCK]={0},*channels[]={a,b};
			if (fluid) fluid_synth_write_float(fluid,n,a,0,1,b,0,1);
			else if (sf) sfizz_render_block(sf,channels,2,n);
			else if (!surge_block(channels,n,j?0:key)) return 9;
			for (int k=0;k<n;k++) {
				double x=(a[k]+b[k])*.5;
				if (!isfinite(x)) return 10;
				pcm[j+k]=x;
				if (fabs(x)>peak) peak=fabs(x);
			}
		}
		/* Offline tape modulation and filtered sample-and-hold variants. */
		int16_t result[FRAMES];
		double low=0,held=0;
		for (int j=0;j<FRAMES;j++) {
			double t=(double)j/RATE;
			double pos=style==1?j+8*sin(2*M_PI*.7*t)+.8*sin(2*M_PI*6*t):style==3?j*.90:j;
			int k=(int)pos;
			double x=k>=FRAMES-1?0:pcm[k]+(pcm[k+1]-pcm[k])*(pos-k);
			if (style==1) { low+=.44*(x-low); x=tanh(low*2)*.63; }
			if (style==2) {
				if (!(j%3)) held=round(x*512)/512;
				low+=.37*(held-low); x=low;
			}
			double gain=fluid?3.0:0.5;
			result[j]=lrint(fmax(-1,fmin(1,x*gain))*32767);
		}
		if (fwrite(result,sizeof *result,FRAMES,f)!=FRAMES) return 11;
	}
	free(pcm);
	if (fluid) { delete_fluid_synth(fluid); delete_fluid_settings(settings); }
	if (sf) sfizz_free(sf);
	if (plugin) { plugin->stop_processing(plugin); plugin->deactivate(plugin); plugin->destroy(plugin); entry->deinit(); }
	if (fclose(f) || peak<0.0001) return 12;
	return 0;
}
