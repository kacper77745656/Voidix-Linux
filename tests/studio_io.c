/* Isolated tempo, pattern, portable sample, MIDI and codec checks. */
#include "studio_io.h"
#include "studio_loops.h"
#include "music_audio.h"
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The other apps run as other users of the same group: V-Music plays what V-Media saves. */
static int shared(const char *path)
{
	struct stat st;
	return !stat(path,&st) && (st.st_mode&0777)==0660;
}

int main(void)
{
	char dir[]="/tmp/studio.XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	umask(007);                                     /* (as in V-Media's sandbox) */
	struct source fmt={.rate=44100,.channels=2,.bits=16,.stride=4,.frames=88200,.fd=-1};
	struct song song={.bpm=120,.fx=DEFAULT_FX,.format=fmt};
	static struct session d;
	empty_session(&d);
	strcpy(d.names[2],"Sample");
	for (int i=0;i<2;i++) {
		assert(add_track(&song,0,fmt.frames,0));
		song.clips[i].pattern=1;
	}
	struct sequence *keys=song.sequence,*drums=keys+1;
	*keys=(struct sequence){.instrument=PIANO_TRACK,.octave=1,.steps={1ULL<<62},.velocity={93}};
	*drums=(struct sequence){.instrument=BEAT_TRACK,.octave=1,.steps={9},.swing=40,.kit=1};
	assert(sequence_step(&song,song.clips+1,5513,fmt.rate,NULL)==0);
	assert(sequence_step(&song,song.clips+1,8000,fmt.rate,NULL)==1);
	assert(retime(&song,90,3) && song.length==88200);
	assert(retime(&song,120,3) && song.length==66150);
	assert(!retime(&song,0,4));
	assert(beat_frame(44100,120,12)==66150);
	assert(click_sample(10,44100,120,3)!=0);
	assert(write_midi("notes.mid",&song,fmt.rate)==1 && write_midi("notes.mid",&song,fmt.rate)==-1 && shared("notes.mid"));
	struct sequence readback={0};
	int bpm=100,beats=4;
	assert(read_midi("notes.mid",&readback,&bpm,&beats)==1);
	assert(readback.steps[0]==keys->steps[0] && readback.velocity[0]==93 && bpm==120 && beats==3);
	assert(!truncate("notes.mid",18) && !read_midi("notes.mid",&readback,&bpm,&beats));
	assert(!unlink("notes.mid"));
	struct arrangement a={&d,&song,0,song.length,NULL};
	struct cut cut={.length=song.length};
	struct render render={&fmt,&cut,0,song.length,DEFAULT_FX,NULL,arrange_stream,&a};
	assert(write_flac("mix.flac",&render)==1 && write_flac("mix.flac",&render)==-1 && shared("mix.flac"));
	struct playback p={.decoding=1,.output_rate=48000,.path="mix.flac"};
	p.output_fd=open("mix.pcm",O_CREAT|O_EXCL|O_RDWR,0600);
	assert(p.output_fd>=0);
	music_play(&p);
	assert(!p.error && p.channels==2 && p.frames==72000);
	assert(lseek(p.output_fd,0,SEEK_END)==72000*8);
	close(p.output_fd);
	assert(!unlink("mix.flac") && !unlink("mix.pcm"));
	assert(save_mix(&render,"mix.wav")==1);
	assert(wav_read(d.sources+2,"mix.wav") && add_track(&song,2,song.length,0));
	assert(cache_hit(&d,2) && d.hit_len[2]==44100);
	song.clips[1].pattern=8;
	drums->pad_sound[0]=PADS+3;
	drums->pad_gain[0]=-5;
	drums->pad_pitch[0]=3;
	drums->length[7]=32;
	drums->steps[7*PATTERN_STEPS+31]=32;
	song.mixer[1].room=43;
	assert(project_save("song.vmedia",&d,&song)==1 && shared("song.vmedia"));
	release_sources(&d);
	assert(!unlink("mix.wav") && project_load("song.vmedia",&d,&song));
	assert(song.mixer[1].room==43 && song.clips[1].pattern==8 && drums->steps[7*PATTERN_STEPS+31]==32);
	assert(d.hits[2] && drums->pad_gain[0]==-5 && drums->pad_pitch[0]==3 && drums->length[7]==32);
	assert(voice(&d,1,.003,.1,0,drums,44100)!=0);
	release_sources(&d);
	assert(!unlink("song.vmedia"));
	for (int i=0;i<LOOP_COUNT;i++) {
		struct sequence seq;
		seed_loop(&seq,i);
		uint64_t attacks=0;
		for (int k=0;k<STEPS;k++) {
			assert(!(seq.ties[k]&~seq.steps[k]));
			assert(!seq.ties[k] || (k && !(seq.ties[k]&~seq.steps[k-1])));
			attacks|=seq.steps[k]&~seq.ties[k];
		}
		assert(attacks);
	}
	struct song notes={.bpm=113,.fx=DEFAULT_FX,.format=fmt};
	static struct session synth;
	empty_session(&synth);
	Frame bar=beat_frame(44100,113,16);
	assert(add_track(&notes,0,bar,0));
	seed_loop(notes.sequence,2);
	notes.clips[0].pattern=1;
	notes.b=bar;
	assert(arrange(&notes,0,DUPLICATE,0) && notes.n==2);
	notes.clips[1].gain=-2;
	merge_repeats(&notes,0,44100);
	assert(notes.n==2);
	notes.clips[1].gain=0;
	merge_repeats(&notes,0,44100);
	assert(notes.n==1 && notes.clips[0].len==2*bar);
	assert(split_clip(&notes,0,bar/2));
	merge_repeats(&notes,0,44100);
	assert(notes.n==2);
	assert(project_save("held.vmedia",&synth,&notes)==1);
	struct song again;
	assert(project_load("held.vmedia",&d,&again));
	assert(again.sequence[0].ties[1]==(1ULL<<39));
	release_sources(&d);
	assert(!unlink("held.vmedia"));
	assert(write_midi("held.mid",&notes,44100)==1);
	readback=(struct sequence){0};
	assert(read_midi("held.mid",&readback,&bpm,&beats)==2);
	assert(readback.ties[1]==(1ULL<<39));
	assert(!unlink("held.mid"));
	notes.tonic=2;
	notes.sequence[0].length[7]=64;
	notes.sequence[0].steps[8*PATTERN_STEPS-1]=1ULL<<39;
	notes.sequence[0].strum=1;
	notes.sequence[0].stagger=25;
	notes.sequence[0].attack=32;
	notes.mixer[0].chain[1]=(struct unit){CHORUS,41,1};
	notes.mixer[0].enabled=1<<2;
	notes.mixer[0].curve[2][127]=95;
	assert(project_save("rack.vmedia",&synth,&notes)==1);
	assert(project_load("rack.vmedia",&d,&again));
	assert(again.sequence[0].steps[511]==(1ULL<<39) && again.sequence[0].length[7]==64);
	assert(again.sequence[0].attack==32 && again.tonic==2 && again.sequence[0].stagger==25);
	assert(again.mixer[0].chain[1].kind==CHORUS && again.mixer[0].chain[1].bypass);
	assert(again.mixer[0].curve[2][127]==95);
	release_sources(&d);
	assert(!unlink("rack.vmedia"));
	assert(!chdir("/") && !rmdir(dir));
	puts("Tempo, MIDI, FLAC, samples, VMP4/5, loop library, region merging and held notes passed");
}
