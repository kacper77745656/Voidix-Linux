// Short, offline comparisons only. Read and write interleaved native float PCM.
#include "pitch.h"
#include "meter.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
extern "C" {
#include "m88.h"
#include "music_timing.h"
}
using ve::Audio;

static Audio normal(const Audio &x, int ch, int rate, double pitch, double speed)
{
	AVFilterGraph *graph=nullptr;
	AVFilterContext *in=nullptr, *out=nullptr;
	AVFrame *f=nullptr;
	if (!build_timing(&graph,&in,&out,&f,ch,rate,rate,speed,pitch))
		throw std::runtime_error("Normal timing filters unavailable");
	Audio y;
	for (size_t i=0;;) {
		int count=std::min<size_t>(1024,(x.size()-i)/ch);
		if (count) {
			f->format=AV_SAMPLE_FMT_FLT;
			f->sample_rate=rate;
			f->nb_samples=count;
			av_channel_layout_default(&f->ch_layout,ch);
			if (av_frame_get_buffer(f,0)<0) throw std::bad_alloc();
			std::copy_n(&x[i],count*ch,(float *)f->data[0]);
			i+=count*ch;
		}
		if (av_buffersrc_add_frame(in,count?f:nullptr)<0)
			throw std::runtime_error("Normal input failed");
		for (;;) {
			int status=av_buffersink_get_frame(out,f);
			if (status==AVERROR_EOF || status==AVERROR(EAGAIN)) break;
			if (status<0) throw std::runtime_error("Normal output failed");
			float *data=(float *)f->data[0];
			y.insert(y.end(),data,data+f->nb_samples*ch);
			av_frame_unref(f);
		}
		if (!count) break;
	}
	av_frame_free(&f);
	avfilter_graph_free(&graph);
	return y;
}

struct Sink {
	Audio samples;
	int channels;
	static int add(void *arg,float *p,int n) {
		auto sink=static_cast<Sink *>(arg);
		sink->samples.insert(sink->samples.end(),p,p+n*sink->channels);
		return 1;
	}
};

static Audio high(const Audio &x, int ch, int rate, double pitch, double speed, bool voice)
{
	auto s=stretch_player(ch,rate,speed,pitch,voice);
	Sink sink{{},ch};
	bool ok=s;
	for (size_t i=0;ok && i<x.size();i+=1024*ch)
		ok=stretch_play(s,&x[i],std::min<size_t>(1024,(x.size()-i)/ch),Sink::add,&sink);
	ok=ok && stretch_finish(s,Sink::add,&sink);
	stretch_close(s);
	if (!ok) throw std::runtime_error("High Quality failed");
	return std::move(sink.samples);
}

int main(int argc, char **argv) try {
	bool keep=argc==7 && std::string(argv[6])=="--keep-formants";
	if (argc!=6 && !keep)
		throw std::invalid_argument("Usage: compare METHOD CHANNELS RATE SEMITONES SPEED [--keep-formants]");
	std::string method=argv[1];
	if (keep && method!="phase" && method!="phase-raw")
		throw std::invalid_argument("--keep-formants requires phase or phase-raw");
	int ch=std::stoi(argv[2]), rate=std::stoi(argv[3]);
	double pitch=std::exp2(std::stod(argv[4])/12), speed=std::stod(argv[5]);
	if (ch<1 || ch>2 || rate<8000 || rate>192000 || !(pitch>=.5 && pitch<=2 && speed>=.5 && speed<=2))
		throw std::invalid_argument("Unsupported format or ratio");
	Audio x(ch*rate*15);
	size_t bytes=fread(x.data(),1,x.size()*sizeof(float),stdin);
	if (getc(stdin)!=EOF || ferror(stdin) || bytes==0 || bytes%(ch*sizeof(float)))
		throw std::invalid_argument("Expected complete PCM frames, up to 15 seconds");
	x.resize(bytes/sizeof(float));
	for (float v:x) if (!std::isfinite(v)) throw std::invalid_argument("Non-finite input");
	if (method=="meter") {
		if (ch!=2 || rate!=48000) throw std::invalid_argument("Meter requires stereo 48 kHz");
		printf("%.5f %.5f\n",ve::loudness(x),ve::peak4(x));
		return 0;
	}
	Audio y;
	if (method=="protect") {
		double reduction=ve::protect(x,ch);
		fprintf(stderr,"Attenuation %.5f dB\n",reduction);
		y=std::move(x);
	} else if (method=="phase-raw") y=ve::renderRaw(x,ch,rate,pitch,speed,ve::Method::spectral,keep);
	else if (method=="wave" || method=="phase")
		y=ve::render(x,ch,rate,pitch,speed,method=="wave"?ve::Method::waveform:ve::Method::spectral,keep);
	else if (method!="normal" && method!="hq" && method!="formants")
		throw std::invalid_argument("Unknown method");
	else if (pitch==1 && speed==1) y=x;
	else if (method=="normal") y=normal(x,ch,rate,pitch,speed);
	else y=high(x,ch,rate,pitch,speed,method=="formants");
	for (float v:y) if (!std::isfinite(v)) throw std::runtime_error("Non-finite output");
	if (y.empty() || fwrite(y.data(),sizeof(float),y.size(),stdout)!=y.size() || fflush(stdout)) return 1;
	return 0;
} catch (const std::exception &e) {
	fprintf(stderr,"%s\n",e.what());
	return 1;
}
