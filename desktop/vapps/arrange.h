#ifndef ARRANGE_H
#define ARRANGE_H
#include "mediafx.h"

enum { TRACKS=8, CLIPS=128, STEPS=16, BANKS=4, BARS=8, NOTES=13, DRUMS=3 };
#define MAX_FRAMES ((Frame)1<<45)
struct clip {
	Frame at, start, len, fadein, fadeout;
	int track, gain;
};
struct strip { int gain, pan, mute, solo, send, automation[STEPS]; };
enum instrument { AUDIO_TRACK, BEAT_TRACK, PIANO_TRACK, BASS_TRACK, ORGAN_TRACK, SYNTH_TRACK };
struct sequence {
	int instrument, octave;
	unsigned steps[BANKS*STEPS], bars[BARS];
};
struct song {
	Frame length, a,b;
	int tracks,n,bpm;
	struct clip clips[CLIPS];
	struct strip mixer[TRACKS+1];
	unsigned steps[BANKS*STEPS], bars[BARS];
	struct sequence sequence[TRACKS];
	struct effects fx;
};
struct session {
	struct source sources[TRACKS];
	char names[TRACKS][256];
};
struct arrangement {
	const struct session *session;
	const struct song *song;
	Frame a,b;
	int lane; /* -1 renders the master. Other lanes feed the waveform scanner. */
	void (*update)(struct song *);
};
enum operation { TRIM, REMOVE, SPLIT, DUPLICATE, CROSSFADE, MOVE };
int arrange(struct song *,int track,int op,Frame amount);
int split_clip(struct song *,int clip,Frame at);
int add_track(struct song *,Frame frames,Frame at);
void extent(struct song *);
int arrange_stream(void *,wave_sink,void *);
int project_save(const char *,const struct session *,const struct song *);
int project_load(const char *,struct session *,struct song *);
void release_sources(struct session *,int first,int end);
#endif
