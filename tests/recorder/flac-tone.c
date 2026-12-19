/* The sound track enc-test.c wrote (440 Hz left, 660 Hz right), taken out of the MP4 by mp4check.py and decoded here by
   libFLAC (a test-only decoder): every sample must be the one sent. usage: flac-tone FILE.flac */
#include <FLAC/stream_decoder.h>
#include <math.h>
#include <stdio.h>

static unsigned long long at, wrong;

static FLAC__StreamDecoderWriteStatus on_write(const FLAC__StreamDecoder *d, const FLAC__Frame *f, const FLAC__int32 *const buf[], void *ud)
{
	(void)d; (void)ud;
	for (unsigned i = 0; i < f->header.blocksize; i++, at++) {
		double t = (double)at / 48000;
		if (buf[0][i] != lround(8000 * sin(2 * M_PI * 440 * t)) || buf[1][i] != lround(6000 * sin(2 * M_PI * 660 * t))) wrong++;
	}
	return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}
static void on_error(const FLAC__StreamDecoder *d, FLAC__StreamDecoderErrorStatus s, void *ud) { (void)d; (void)ud; fprintf(stderr, "FLAC error %d\n", (int)s); wrong++; }

int main(int argc, char **argv)
{
	if (argc != 2) return 2;
	FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
	if (FLAC__stream_decoder_init_file(d, argv[1], on_write, NULL, on_error, NULL) != FLAC__STREAM_DECODER_INIT_STATUS_OK) return 2;
	FLAC__stream_decoder_process_until_end_of_stream(d);
	FLAC__stream_decoder_delete(d);
	printf("%s: %llu sound frames, %llu wrong\n", wrong || !at ? "FAIL" : "PASS", at, wrong);
	return wrong || !at;
}
