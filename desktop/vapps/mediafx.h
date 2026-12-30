#ifndef MEDIAFX_H
#define MEDIAFX_H
#include "editwav.h"

enum { EQ_BANDS=8 };
enum { SPEED, PITCH, FINE, TAPE, GAIN, PAN, FADE_IN, FADE_OUT,
       LOW, MID, HIGH, FREQ, WET, DECAY, DELAY, ECHO,
       THRESHOLD, RATIO, ATTACK, RELEASE, ADVANCED, EQ_FIRST, PARAMS=EQ_FIRST+EQ_BANDS };
extern const int eq_hz[EQ_BANDS];
struct effects { int v[PARAMS],order[4],disabled,tail; };
#define DEFAULT_FX ((struct effects){.order={4,2,1,3},.v={[SPEED]=100,[FREQ]=1000,[DECAY]=60,[DELAY]=250, \
                        [THRESHOLD]=-18,[RATIO]=1,[ATTACK]=10,[RELEASE]=120}})
struct render {
	const struct source *s;
	const struct cut *cut;
	Frame a,b;
	struct effects fx;
	void (*update)(struct effects *);
	wave_render input;
	void *context;
	double tempo_ratio; /* Optional exact loop conversion, destination BPM / source BPM. */
	int destination_rate;
	int quality,formants,floating;
	int (*cancelled)(void);
};
Frame duration(Frame n,int speed);
struct effects effects_on(struct effects fx);   /* the groups that are switched off do nothing */
Frame mixed_length(Frame n,const struct effects *fx,int rate); /* with the tail of the delays */
int process_audio(void *ctx,wave_sink sink,void *out);
int save_mix(struct render *r,const char *path);
#endif
