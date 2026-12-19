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
	output_volume = 50;
	assert(be_write(in, 2) == 2);
	int32_t samples[4];
	memcpy(samples, written, sizeof samples);
	for (unsigned i = 0; i < 4; i++) assert(samples[i] == in[i] / 8);
	output_muted = 1;
	assert(be_write(in, 2) == 2);
	for (unsigned i = 0; i < sizeof in; i++) assert(!written[i]);
	output_muted = 0;
	output_volume = 100;
	hw_format = SND_PCM_FORMAT_S24_3LE;
	assert(be_write(in, 2) == 2);
	assert(!memcmp(written, (unsigned char[]){0x56,0x34,0x12,0xaa,0xcb,0xed,0xff,0xff,0x7f,0,0,0x80}, 12));
	hw_format = SND_PCM_FORMAT_S16_LE;
	assert(be_write(in, 2) == 2);
	int16_t narrow[4];
	memcpy(narrow, written, sizeof narrow);
	assert(narrow[0] == 0x1234 && narrow[1] == -0x1234 && narrow[2] == 32767 && narrow[3] == -32768);
	result = -EAGAIN;
	assert(be_write(in, 2) == 0);
	result = 1;
	assert(be_write(in, 2) == 1);
	puts("PASS: full precision at unity, USB/HDMI attenuation and mute, 24/16-bit packing, EAGAIN and short writes");
	return 0;
}
