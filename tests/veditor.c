/* cc -Idesktop/vapps tests/veditor.c desktop/vapps/editwav.c -o /tmp/test-veditor */
#include "editwav.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void roundtrip(int bits,int channels,int rate)
{
	int stride=bits/8*channels;
	unsigned char pcm[101*8], got[101*8];
	for (unsigned i=0;i<sizeof pcm;i++) pcm[i]=i*137+17;
	FILE *f=tmpfile();
	assert(f && fwrite(pcm,1,sizeof pcm,f)==sizeof pcm && !fflush(f));
	struct source s={.fd=fileno(f),.bits=bits,.stride=stride,.channels=channels,.rate=rate};
	assert(!fstat(s.fd,&s.original));
	struct cut original={.length=101,.n=1,.parts={{0,101}}},cut,trim;
	assert(!slice(&cut,&original,0,101,1));
	assert(slice(&cut,&original,13,43,1));
	assert(slice(&trim,&cut,4,57,0));
	assert(trim.length==53);
	assert(export_wave(&s,&trim,"test.wav")==1);
	assert(export_wave(&s,&original,"test.wav")==-1);
	struct source out;
	assert(wav_read(&out,"test.wav"));
	assert(out.bits==bits && out.channels==channels && out.rate==rate && out.frames==53);
	assert(pread(out.fd,got,53*stride,out.offset)==53*stride);
	assert(!memcmp(got,pcm+4*stride,9*stride));
	assert(!memcmp(got+9*stride,pcm+43*stride,44*stride));
	assert(out.original.st_size==44+53*stride+(stride&1));
	close(out.fd);
	assert(!truncate("test.wav",46));
	assert(!wav_read(&out,"test.wav"));
	assert(!unlink("test.wav"));
	assert(!ftruncate(s.fd,1));
	assert(!export_wave(&s,&original,"test.wav") && access("test.wav",F_OK));
	fclose(f);
}

/* Sparse RF64 with the same chunk layout as Audio Recorder. */
static void long_recording(void)
{
	unsigned char h[80]="RF64";
	memset(h+4,255,4);
	memcpy(h+8,"WAVEds64",8);
	h[16]=28;
	h[20]=72; h[24]=1; /* RIFF size 2^32 + 72 */
	h[32]=1;           /* 2^32 bytes */
	h[39]=32;          /* 2^29 stereo frames */
	memcpy(h+48,"fmt ",4);
	h[52]=16; h[56]=1; h[58]=2;
	h[60]=0x80; h[61]=0xbb;
	h[65]=0xdc; h[66]=5;
	h[68]=8; h[70]=32;
	memcpy(h+72,"data",4);
	memset(h+76,255,4);
	FILE *f=fopen("large.wav","wb");
	assert(f && fwrite(h,1,80,f)==80);
	assert(!fseeko(f,((Frame)1<<32)+72,SEEK_SET));
	assert(fwrite("last pcm",1,8,f)==8 && !fclose(f));
	struct source s;
	assert(wav_read(&s,"large.wav") && s.frames==((Frame)1<<29));
	struct cut tail={.length=1,.n=1,.parts={{s.frames-1,1}}};
	assert(export_wave(&s,&tail,"end.wav")==1);
	close(s.fd);
	assert(wav_read(&s,"end.wav") && s.frames==1);
	assert(pread(s.fd,h,8,s.offset)==8 && !memcmp(h,"last pcm",8));
	close(s.fd);
	assert(!unlink("end.wav") && !unlink("large.wav"));
}

int main(void)
{
	char dir[]="/tmp/veditor-test.XXXXXX";
	assert(mkdtemp(dir) && !chdir(dir));
	long_recording();
	for (int bits=16;bits<=32;bits+=8)
		for (int channels=1;channels<=2;channels++) {
			roundtrip(bits,channels,44100);
			roundtrip(bits,channels,48000);
			roundtrip(bits,channels,96000);
		}
	assert(sample32((unsigned char[]){1,0,0,128},32)==INT32_MIN+1);
	assert(sample32((unsigned char[]){1,0,128},24)==INT32_MIN+256);
	assert(!chdir("/") && !rmdir(dir));
	puts("V-Editor: RF64 and 18 PCM edit and export cases passed");
}
