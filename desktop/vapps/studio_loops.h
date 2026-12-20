/* Original one-bar phrases. Pitches count from C1. A dash sustains the
   preceding pitches, a dot rests. Drum values combine the six pad bits. */
#ifndef STUDIO_LOOPS_H
#define STUDIO_LOOPS_H
#include "arrange.h"
enum { GROOVE, LOW_END, KEYS, LEAD, TEXTURE };
static const char *categories[]={"Drums","Bass","Keys","Melody","Pads"};
struct phrase {
	const char *name,*key;
	int bpm,category,kind,kit;
	signed char notes[16];
	int harmony; /* 1 major, 2 minor, 3 fifths */
};
#define H -1
#define R 0
static const struct phrase library[]={
	{"Backbeat","",100,GROOVE,BEAT_TRACK,0,{5,0,4,0,6,0,4,1,5,0,4,0,10,0,4,0}},
	{"Night drive","",124,GROOVE,BEAT_TRACK,1,{5,0,4,32,9,0,16,0,5,0,4,1,10,4,16,0}},
	{"Glass keys","C maj",108,KEYS,PIANO_TRACK,0,{36,H,40,43,47,H,43,R,41,H,45,48,43,H,40,H}},
	{"Low pulse","C maj",112,LOW_END,BASS_TRACK,0,{12,H,H,24,R,19,H,R,17,H,R,17,19,H,23,H}},
	{"Sunrise","C maj",88,TEXTURE,PAD_TRACK,0,{36,H,H,H,H,H,H,H,41,H,H,H,43,H,H,H},1},
	{"Plucked","C maj",116,LEAD,PLUCK_TRACK,0,{36,R,43,40,R,43,R,38,41,R,48,45,R,43,40,R}},
	{"Side street","",96,GROOVE,BEAT_TRACK,0,{5,4,0,5,10,0,4,0,4,1,5,0,10,4,16,0}},
	{"After hours","",128,GROOVE,BEAT_TRACK,1,{1,0,16,4,9,0,16,0,1,4,16,0,9,0,16,4}},
	{"Broken clock","",142,GROOVE,BEAT_TRACK,2,{5,0,4,1,6,0,4,4,0,5,4,0,6,4,1,16}},
	{"Half step","",78,GROOVE,BEAT_TRACK,1,{5,0,4,0,4,1,4,4,14,0,4,0,4,1,4,32}},
	{"Tightrope","A min",96,LOW_END,BASS_TRACK,0,{21,H,R,21,24,R,28,H,17,H,H,17,R,16,19,20}},
	{"Downstairs","D min",105,LOW_END,BASS_TRACK,0,{14,H,26,R,21,19,17,H,12,H,24,R,19,H,13,H}},
	{"Undertow","E min",124,LOW_END,SYNTH_TRACK,0,{R,R,16,H,R,R,28,H,R,R,16,H,R,23,19,H}},
	{"Long shadows","A min",78,LOW_END,BASS_TRACK,0,{21,H,H,H,H,H,16,H,17,H,H,H,19,H,H,H}},
	{"Roller","C maj",128,LOW_END,BASS_TRACK,0,{12,R,24,12,R,12,24,R,19,R,31,19,R,19,26,R}},
	{"Rain on glass","A min",82,KEYS,PIANO_TRACK,0,{33,H,H,H,40,H,36,H,29,H,H,H,36,H,33,H}},
	{"Open window","D min",94,KEYS,PIANO_TRACK,0,{38,H,H,R,38,H,R,R,33,H,H,H,38,H,H,R},2},
	{"Sunday","C maj",106,KEYS,ORGAN_TRACK,0,{R,R,36,H,R,36,R,R,R,R,41,H,R,43,H,R},1},
	{"Soft focus","E min",86,KEYS,PIANO_TRACK,0,{28,H,H,H,35,H,H,H,31,H,H,H,26,H,H,H},3},
	{"Blue hour","A min",92,KEYS,ORGAN_TRACK,0,{33,H,H,H,H,H,R,33,38,H,H,H,40,H,H,H},2},
	{"Lanterns","A min",94,LEAD,BELL_TRACK,0,{45,H,48,R,52,H,H,R,50,H,48,47,45,H,H,H}},
	{"Skylight","D min",117,LEAD,REED_TRACK,0,{38,H,H,41,45,H,R,48,50,H,H,H,48,45,41,H}},
	{"Skip stones","E min",132,LEAD,PLUCK_TRACK,0,{40,43,47,52,R,47,43,R,38,43,47,50,R,47,43,R}},
	{"Night train","A min",110,LEAD,SYNTH_TRACK,0,{45,H,40,R,43,H,R,40,45,H,H,H,48,H,47,R}},
	{"Overtones","C maj",90,LEAD,BELL_TRACK,0,{48,H,H,H,R,52,55,R,57,H,55,H,52,H,H,R}},
	{"Low cloud","A min",76,TEXTURE,PAD_TRACK,0,{33,H,H,H,H,H,H,H,38,H,H,H,H,H,H,H},2},
	{"Still water","D min",80,TEXTURE,PAD_TRACK,0,{26,H,H,H,H,H,H,H,H,H,H,H,33,H,H,H},3},
	{"High tide","E min",104,TEXTURE,PAD_TRACK,0,{40,H,H,H,H,H,35,H,H,H,H,H,40,H,H,H},2},
	{"Cathedral","C maj",72,TEXTURE,ORGAN_TRACK,0,{24,H,H,H,H,H,H,H,29,H,H,H,31,H,H,H},3},
	{"Satellite","A min",120,TEXTURE,SYNTH_TRACK,0,{33,H,H,R,33,H,H,R,40,H,H,R,38,H,H,R},3}
};
#undef R
#undef H
enum { LOOP_COUNT=sizeof library/sizeof library[0] };

static void seed_loop(struct sequence *q,int preset)
{
	const struct phrase *p=&library[preset];
	*q=(struct sequence){.instrument=p->kind,.octave=1,.kit=p->kit};
	for (int i=0;i<16;i++) {
		int n=p->notes[i];
		if (p->kind==BEAT_TRACK) q->steps[i]=n;
		else if (n<0 && i) q->ties[i]=q->steps[i]=q->steps[i-1];
		else if (n>0) {
			uint64_t root=1ULL<<(DRUMS+n);
			q->steps[i]=root;
			if (p->harmony) q->steps[i]|=root<<7;
			if (p->harmony==1 || p->harmony==2) q->steps[i]|=root<<(p->harmony==1?4:3);
		}
		q->velocity[i]=i%4==0?101:i%2?70:86;
	}
}
#endif
