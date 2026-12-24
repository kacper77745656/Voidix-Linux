/* Exercise native output conversion and external volume without a sound card.
 * cc -O2 tests/audio/output.c -lasound -Wl,--wrap=snd_pcm_writei -o OUTPUT
 */
#define main vaudio_main
#include "../../core/vaudio/vaudio.c"
#undef main
#include <assert.h>

static unsigned char written[MAX_PERIOD * VA_FRAME32];
static int result;

snd_pcm_sframes_t __wrap_snd_pcm_writei(snd_pcm_t *p, const void *buf, snd_pcm_uframes_t n)
{
	(void)p;
	size_t frame = hw_format == SND_PCM_FORMAT_S16_LE ? VA_FRAME :
	               hw_format == SND_PCM_FORMAT_S24_3LE ? 6 : VA_FRAME32;
	memcpy(written, buf, (size_t)n * frame);
	return result ? result : (snd_pcm_sframes_t)n;
}

int main(void)
{
	int32_t in[] = { 0x12345678, -0x12345678, INT32_MAX, INT32_MIN };
	hw_format = SND_PCM_FORMAT_S32_LE;
	external_output = 1;
	output_volume = 100;
	assert(be_write(in, 2) == 2 && !memcmp(in, written, sizeof in));
	/* A new volume glides there, and only as far as the device took frames. */
	int32_t even[960], last;
	for (unsigned i = 0; i < 960; i++) even[i] = 1000000000;
	output_volume = 50;
	result = 100;
	assert(be_write(even, 480) == 100);
	memcpy(&last, written + 99 * 8, 4);
	result = 0;
	assert(be_write(even, 480) == 480);
	int32_t glide[960];
	memcpy(glide, written, sizeof glide);
	assert(last > 700000000 && last - glide[0] > 0 && last - glide[0] <= 2084000);
	for (unsigned i = 2; i < 960; i += 2) assert(glide[i] <= glide[i - 2] && glide[i - 2] - glide[i] <= 2084000 && glide[i] == glide[i + 1]);
	assert(glide[958] == 125000000);
	assert(be_write(in, 2) == 2);
	int32_t samples[4];
	memcpy(samples, written, sizeof samples);
	for (unsigned i = 0; i < 4; i++) assert(samples[i] == in[i] / 8);
	output_muted = 1;
	output_gain = -1;
	assert(be_write(in, 2) == 2);
	for (unsigned i = 0; i < sizeof in; i++) assert(!written[i]);
	output_muted = 0;
	output_gain = -1;
	output_volume = 100;
	hw_format = SND_PCM_FORMAT_S24_3LE;
	assert(be_write(in, 2) == 2);
	assert(!memcmp(written, (unsigned char[]){0x56,0x34,0x12,0xaa,0xcb,0xed,0xff,0xff,0x7f,0,0,0x80}, 12));
	hw_format = SND_PCM_FORMAT_S16_LE;
	assert(be_write(in, 2) == 2);
	int16_t narrow[4];
	memcpy(narrow, written, sizeof narrow);
	assert(abs(narrow[0] - 0x1234) <= 1 && abs(narrow[1] + 0x1234) <= 1 && narrow[2] >= 32766 && narrow[3] == -32768);
	/* 16-bit sound at full volume and silence are not dithered; what lies between two steps is kept on average. */
	int32_t whole[4] = { 0, 0x7fff0000, -0x12340000, 65536 };
	assert(be_write(whole, 2) == 2);
	memcpy(narrow, written, sizeof narrow);
	assert(!narrow[0] && narrow[1] == 32767 && narrow[2] == -0x1234 && narrow[3] == 1);
	double sum = 0;
	for (int k = 0; k < 200; k++) {
		for (unsigned i = 0; i < 960; i++) even[i] = 65536 / 4;
		assert(be_write(even, 480) == 480);
		int16_t low[960];
		memcpy(low, written, sizeof low);
		for (unsigned i = 0; i < 960; i++) { assert(abs(low[i]) <= 1); sum += low[i]; }
	}
	assert(sum / 192000 > .24 && sum / 192000 < .26);
	result = -EAGAIN;
	assert(be_write(in, 2) == 0);
	result = 1;
	assert(be_write(in, 2) == 1);
	puts("PASS: full precision at unity, USB/HDMI attenuation and mute, 24/16-bit packing, volume glide, dither, EAGAIN and short writes");
	return 0;
}
