/* Decodes a raw H.264 (Annex B) or ADTS AAC file with the minimal libavcodec and prints one hash per frame. */
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint64_t h = 1469598103934665603ULL;
static void mix(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ULL; } }

static void frame_out(AVFrame *f, int video)
{
	h = 1469598103934665603ULL;
	if (video) {
		for (int pl = 0; pl < 3; pl++) {
			int w = pl ? (f->width + 1) / 2 : f->width, hh = pl ? (f->height + 1) / 2 : f->height;
			for (int y = 0; y < hh; y++) mix(f->data[pl] + (size_t)y * f->linesize[pl], w);
		}
		printf("%dx%d %016llx\n", f->width, f->height, (unsigned long long)h);
	} else {
		int ch = f->ch_layout.nb_channels;
		for (int c = 0; c < ch; c++) mix(f->extended_data[c], (size_t)f->nb_samples * 4);
		printf("%d %d %016llx\n", ch, f->nb_samples, (unsigned long long)h);
	}
}

int main(int argc, char **argv)
{
	if (argc < 3) return 2;
	int video = !strcmp(argv[1], "h264");
	enum AVCodecID id = video ? AV_CODEC_ID_H264 : AV_CODEC_ID_AAC;
	const AVCodec *codec = avcodec_find_decoder(id);
	if (!codec) { fprintf(stderr, "no decoder\n"); return 1; }
	AVCodecContext *ctx = avcodec_alloc_context3(codec);
	AVCodecParserContext *pc = av_parser_init(id);
	if (!ctx || !pc) { fprintf(stderr, "alloc\n"); return 1; }
	if (avcodec_open2(ctx, codec, NULL) < 0) { fprintf(stderr, "open\n"); return 1; }
	FILE *f = fopen(argv[2], "rb");
	if (!f) return 1;
	fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
	uint8_t *buf = malloc(n + AV_INPUT_BUFFER_PADDING_SIZE);
	memset(buf + n, 0, AV_INPUT_BUFFER_PADDING_SIZE);
	if (fread(buf, 1, n, f) != (size_t)n) return 1;
	AVPacket *pkt = av_packet_alloc();
	AVFrame *fr = av_frame_alloc();
	long pos = 0;
	int frames = 0;
	while (pos < n || 1) {
		int flush = pos >= n;
		uint8_t *d = NULL; int dn = 0;
		if (!flush) {
			int used = av_parser_parse2(pc, ctx, &d, &dn, buf + pos, (int)(n - pos), AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
			if (used < 0) return 1;
			pos += used;
		} else {
			av_parser_parse2(pc, ctx, &d, &dn, NULL, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
		}
		if (dn > 0) {
			pkt->data = d; pkt->size = dn;
			if (avcodec_send_packet(ctx, pkt) < 0) { fprintf(stderr, "send failed\n"); return 1; }
			while (avcodec_receive_frame(ctx, fr) == 0) { frame_out(fr, video); frames++; }
		}
		if (flush) break;
	}
	avcodec_send_packet(ctx, NULL);
	while (avcodec_receive_frame(ctx, fr) == 0) { frame_out(fr, video); frames++; }
	fprintf(stderr, "%d frames, pix_fmt %d, hwaccel %s\n", frames, ctx->pix_fmt, ctx->hwaccel ? "yes" : "no");
	return 0;
}
