/* Shared V-Media and V-Music streaming tempo and pitch chain. */
#include "stretch.h"
#include <libavfilter/buffersrc.h>
#include <libavfilter/buffersink.h>

static int build_timing(AVFilterGraph **graph, AVFilterContext **input, AVFilterContext **output,
                        AVFrame **frame,int channels,int rate,int dest,double speed,double pitch)
{
	if (speed==1 && pitch==1 && dest==rate) return 1;
	if (rate<8000 || rate>192000) return 0;
	char args[256],filters[384];
	(*graph)=avfilter_graph_alloc();
	(*frame)=av_frame_alloc();
	if (!(*graph) || !(*frame)) return 0;
	(*graph)->nb_threads=1;
	snprintf(args,sizeof args,"sample_rate=%d:sample_fmt=flt:time_base=1/%d:channel_layout=%s",
	         rate,rate,channels==1?"mono":"stereo");
	if (!avfilter_get_by_name("abuffer") || !avfilter_get_by_name("abuffersink")) return 0;
	if (avfilter_graph_create_filter(input,avfilter_get_by_name("abuffer"),"in",args,NULL,(*graph))<0 ||
	    avfilter_graph_create_filter(output,avfilter_get_by_name("abuffersink"),"out",NULL,NULL,(*graph))<0) return 0;
	int shifted=lround(rate*pitch);
	snprintf(filters,sizeof filters,"asetrate=%d,aresample=%d:filter_size=128:phase_shift=12:cutoff=0.97:filter_type=kaiser:kaiser_beta=12",shifted,dest);
	/* Split large stretches into stages in the 0.5 to 2 range. */
	double tempo=speed/pitch;
	if (fabs(tempo-1)>1e-9) {
		int stages=tempo>=0.5 && tempo<=2?1:tempo>=0.25 && tempo<=4?2:tempo>=.125 && tempo<=8?3:4;
		double step=pow(tempo,1./stages);
		for (int i=0;i<stages;i++)
			snprintf(filters+strlen(filters),32,",atempo=%.10f",step);
	}
	strcat(filters,",aformat=sample_fmts=flt");
	AVFilterInOut *inputs=avfilter_inout_alloc(), *outputs=avfilter_inout_alloc();
	int ok=0;
	if (inputs && outputs) {
		inputs->name=av_strdup("out"); inputs->filter_ctx=*output;
		outputs->name=av_strdup("in"); outputs->filter_ctx=*input;
		ok=inputs->name && outputs->name &&
		   avfilter_graph_parse_ptr((*graph),filters,&inputs,&outputs,NULL)>=0 &&
		   avfilter_graph_config((*graph),NULL)>=0;
	}
	avfilter_inout_free(&inputs);
	avfilter_inout_free(&outputs);
	return ok;
}
