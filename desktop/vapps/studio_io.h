#ifndef STUDIO_IO_H
#define STUDIO_IO_H
#include "arrange.h"
int midi_input_open(void);
int read_midi(const char *path,struct sequence *seq,int *bpm,int *beats);
int write_midi(const char *path,const struct song *s,int rate);
int write_flac(const char *path,struct render *audio);
#endif
