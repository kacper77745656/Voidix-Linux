/* Checks the Screen Recorder's FLAC encoder (desktop/vapps/rec_flac.c): sounds of every kind are coded into a .flac file,
   decoded again with the reference decoder libFLAC (used only here, by the test) and compared bit for bit.
   Usage: flac-test OUT.flac */
#include "rec_flac.h"
#include <FLAC/stream_decoder.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N (48000 * 6 + 1234)                  /* six seconds and a short last block */
static int16_t pcm[N * 2];
static uint64_t got, bad;

static FLAC__StreamDecoderWriteStatus on_write(const FLAC__StreamDecoder *d, const FLAC__Frame *fr, const FLAC__int32 *const buf[], void *ud)
{
	(void)d; (void)ud;
	for (unsigned i = 0; i < fr->header.blocksize; i++, got++) {
		if (got >= N) { bad++; continue; }
		if (buf[0][i] != pcm[2 * got] || buf[1][i] != pcm[2 * got + 1]) { if (!bad) fprintf(stderr, "first difference at frame %llu\n", (unsigned long long)got); bad++; }
	}
	return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}
static void on_meta(const FLAC__StreamDecoder *d, const FLAC__StreamMetadata *m, void *ud) { (void)d; (void)m; (void)ud; }
static void on_error(const FLAC__StreamDecoder *d, FLAC__StreamDecoderErrorStatus st, void *ud)
{
	(void)d; (void)ud;
	fprintf(stderr, "libFLAC: %s\n", FLAC__StreamDecoderErrorStatusString[st]);
	bad++;
}

int main(int argc, char **argv)
{
	if (argc < 2) return 2;
	uint32_t seed = 12345;
	for (int i = 0; i < N; i++) {
		int sec = i / 48000, l, r;
		seed = seed * 1103515245u + 12345u;
		int noise = (int)(seed >> 16) - 32768;
		switch (sec) {
		case 0: l = r = 0; break;                                          /* silence */
		case 1: l = (int)(20000 * sin(i * 0.0571)); r = (int)(20000 * sin(i * 0.0313)); break;   /* tones */
		case 2: l = noise; r = noise / 3; break;                           /* loud noise */
		case 3: l = i & 1 ? 32767 : -32768; r = -l - 1; break;             /* the extremes (the side channel needs 17 bits) */
		case 4: l = (int)(9000 * sin(i * 0.01)) + noise / 64; r = l; break;   /* the same on both sides */
		default: l = 7; r = -3; break;                                     /* constant, then the short last block */
		}
		if (l > 32767) l = 32767;
		if (l < -32768) l = -32768;
		if (r > 32767) r = 32767;
		if (r < -32768) r = -32768;
		pcm[2 * i] = (int16_t)l; pcm[2 * i + 1] = (int16_t)r;
	}
	FILE *f = fopen(argv[1], "wb");
	if (!f) return 2;
	static uint8_t buf[FLAC_MAX_FRAME];
	struct flac fl;
	flac_init(&fl);
	fwrite("fLaC\x80\0\0\x22", 1, 8, f);                                    /* STREAMINFO, the last metadata block */
	uint8_t si[34] = { 0 };
	fwrite(si, 1, 34, f);
	size_t total = 0;
	for (int i = 0; i < N; i += FLAC_BLOCK) {
		uint32_t n = N - i < FLAC_BLOCK ? (uint32_t)(N - i) : FLAC_BLOCK;
		size_t len = flac_frame(&fl, pcm + 2 * i, n, buf);
		fwrite(buf, 1, len, f);
		total += len;
	}
	flac_streaminfo(&fl, si);
	fseek(f, 8, SEEK_SET);
	fwrite(si, 1, 34, f);
	fclose(f);
	FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
	FLAC__stream_decoder_set_md5_checking(d, false);
	if (FLAC__stream_decoder_init_file(d, argv[1], on_write, on_meta, on_error, NULL) != FLAC__STREAM_DECODER_INIT_STATUS_OK) return 2;
	FLAC__stream_decoder_process_until_end_of_stream(d);
	FLAC__stream_decoder_finish(d);
	FLAC__stream_decoder_delete(d);
	printf("flac: %d frames in %zu bytes (%.1f%% of %d), decoded %llu, %llu wrong\n", N, total, 100.0 * total / (N * 4.0), N * 4,
	       (unsigned long long)got, (unsigned long long)bad);
	return got == N && !bad ? 0 : 1;
}
