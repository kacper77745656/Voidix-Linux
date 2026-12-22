#ifndef ARRANGE_H
#define ARRANGE_H
#include "mediafx.h"

enum { TRACKS=8, CLIPS=128, STEPS=16, BANKS=4, BARS=8, NOTES=13, DRUMS=3, PITCHES=60, PADS=6, PATTERNS=8, PATTERN_STEPS=64 };
#define MAX_FRAMES ((Frame)1<<45)
struct clip {
	Frame at, start, len, fadein, fadeout;
	int track, gain, pattern; /* 0 follows the original sequence, 1–8 loop one bank. */
	char title[48];
	int color;
};
enum { EMPTY, CRUSH, SATURATE, LOWPASS, TONE_EQ, DYNAMICS, TAP_DELAY, AMBIENCE, CHORUS, WOW };
enum { SLOTS=4, POINTS=128, LANES=18 };
struct unit { int kind,amount,bypass; };
struct strip {
	int gain, pan, mute, solo, send, room, frozen_from, automation[STEPS];
	struct unit chain[SLOTS];
	unsigned enabled;
	unsigned char curve[LANES][POINTS];
};
enum instrument { AUDIO_TRACK, BEAT_TRACK, PIANO_TRACK, BASS_TRACK, ORGAN_TRACK, SYNTH_TRACK, BELL_TRACK, PLUCK_TRACK, PAD_TRACK, REED_TRACK };
struct sequence {
	int instrument, octave, kit, swing, brightness;
	int patch, strum, stagger, humanize;
	int shape,attack,release,lfo,cutoff,tune,offset;
	const int16_t *samples; /* Immutable library mapping. Projects store only patch IDs. */
	int lane_swing[PADS], lane_patch[PADS];
	const int16_t *lane_pcm[PADS];
	int pad_gain[PADS], pad_pitch[PADS], pad_sound[PADS];
	int length[PATTERNS];
	uint64_t steps[PATTERNS*PATTERN_STEPS];
	uint64_t ties[PATTERNS*PATTERN_STEPS]; /* pitches sustaining from the preceding column */
	unsigned bars[BARS];
	unsigned char velocity[PATTERNS*PATTERN_STEPS];
};
struct song {
	Frame length, a,b;
	int tracks,n,bpm, beats, master, tonic;
	int returns[2];
	int color[TRACKS];
	char title[TRACKS][48];
	struct clip clips[CLIPS];
	struct strip mixer[TRACKS+1];
	unsigned steps[BANKS*STEPS], bars[BARS];
	struct sequence sequence[TRACKS];
	struct effects fx;
};
struct session {
	struct source sources[TRACKS];
	char names[TRACKS][256];
	float *hits[TRACKS];
	int hit_len[TRACKS];
};
struct arrangement {
	const struct session *session;
	const struct song *song;
	Frame a,b;
	void (*update)(struct song *);
	void (*level)(int track,int peak);
	int click;
};
static inline int bar_beats(const struct song *s) { return s->beats?s->beats:4; }
static inline int pattern_steps(const struct song *s,const struct sequence *q,int bank)
{
	return q->length[bank]?q->length[bank]:bar_beats(s)*4;
}
Frame beat_frame(int rate,int bpm,Frame step);
int sequence_step(const struct song *,const struct clip *,Frame local,int rate,double *phase);
int cache_hit(struct session *,int track);
double voice(const struct session *,uint64_t mask,double t,double remaining,Frame frame,const struct sequence *seq);
double step_sound(const struct session *,const struct sequence *,int k,int length,double phase,int bpm,Frame frame);
void merge_repeats(struct song *,int track,int rate);
double click_sample(Frame frame,int rate,int bpm,int beats);
int retime(struct song *,int bpm,int beats);
enum operation { TRIM, REMOVE, SPLIT, DUPLICATE, CROSSFADE, MOVE, CLEAR /* REMOVE that leaves the gap */ };
int arrange(struct song *,int track,int op,Frame amount);
int split_clip(struct song *,int clip,Frame at);
int add_track(struct song *,Frame frames,Frame at);
void extent(struct song *);
int arrange_double(void *,wave_sink,void *);
int arrange_stream(void *,wave_sink,void *);
int project_save(const char *,const struct session *,const struct song *);
int project_load(const char *,struct session *,struct song *);
int edits_save(const char *,const struct session *,const struct song *,const int from[TRACKS]);
int edits_load(const char *,const struct session *full,int tracks,struct session *,struct song *);
void release_sources(struct session *,int first,int end);
#endif
