/* rec_video.c: the Screen Recorder's video encoder (see rec_video.h). */
#define _GNU_SOURCE
#include "rec_video.h"
#include "rec_h264.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_drmcommon.h>

#define QP 20
#define SLOTS 2                         /* pictures on the GPU at a time: one being encoded, one being sent */

struct slot {
	VASurfaceID yuv;                    /* the picture in YUV, the encoder's input */
	VABufferID coded;
	int busy;
	int rgb;                            /* the buffer it came from */
	int idr;
	uint64_t t_us;
};

struct rv {
	int fd;
	VADisplay va;
	int w, h, wm, hm;
	int level, gop;
	VAConfigID enc_cfg, vpp_cfg;
	VAContextID enc, vpp;
	VASurfaceID rgb[RV_MAX_BUF];
	int nbuf;
	VASurfaceID recon[2];
	struct slot slot[SLOTS];
	int next;                           /* the slot the next picture goes into */
	int pending;                        /* the slot sent last and not finished (-1: none) */
	unsigned long count;                /* pictures sent */
	unsigned since_idr, frame_num;
	int idr_id;
	uint8_t *out;
	size_t out_cap;
	char driver[96];
};

#define OK(call) ((call) == VA_STATUS_SUCCESS)

static int fail(char *why, size_t n, const char *what, VAStatus s)
{
	snprintf(why, n, "%s (%s)", what, vaErrorStr(s));
	return -1;
}

const char *rv_driver(const struct rv *v) { return v->driver; }

void rv_close(struct rv *v)
{
	if (!v) return;
	if (v->va) {
		for (int i = 0; i < SLOTS; i++) {
			if (v->slot[i].coded != VA_INVALID_ID) vaDestroyBuffer(v->va, v->slot[i].coded);
			if (v->slot[i].yuv != VA_INVALID_SURFACE) vaDestroySurfaces(v->va, &v->slot[i].yuv, 1);
		}
		if (v->enc != VA_INVALID_ID) vaDestroyContext(v->va, v->enc);
		if (v->vpp != VA_INVALID_ID) vaDestroyContext(v->va, v->vpp);
		if (v->enc_cfg != VA_INVALID_ID) vaDestroyConfig(v->va, v->enc_cfg);
		if (v->vpp_cfg != VA_INVALID_ID) vaDestroyConfig(v->va, v->vpp_cfg);
		for (int i = 0; i < 2; i++) if (v->recon[i] != VA_INVALID_SURFACE) vaDestroySurfaces(v->va, &v->recon[i], 1);
		for (int i = 0; i < v->nbuf; i++) if (v->rgb[i] != VA_INVALID_SURFACE) vaDestroySurfaces(v->va, &v->rgb[i], 1);
		vaTerminate(v->va);
	}
	if (v->fd >= 0) close(v->fd);
	free(v->out);
	free(v);
}

static void quiet(void *ctx, const char *msg) { (void)ctx; (void)msg; }   /* (libva's chatter stays out of the log) */

struct rv *rv_open(int w, int h, double fps, int nbuf, struct rv_buffer *bufs, char *why, size_t n)
{
	struct rv *v = calloc(1, sizeof *v);
	if (!v) { snprintf(why, n, "out of memory"); return NULL; }
	v->enc_cfg = v->vpp_cfg = v->enc = v->vpp = VA_INVALID_ID;
	v->recon[0] = v->recon[1] = VA_INVALID_SURFACE;
	for (int i = 0; i < SLOTS; i++) { v->slot[i].yuv = VA_INVALID_SURFACE; v->slot[i].coded = VA_INVALID_ID; }
	for (int i = 0; i < RV_MAX_BUF; i++) v->rgb[i] = VA_INVALID_SURFACE;
	v->pending = -1;
	v->w = w; v->h = h;
	v->wm = (w + 15) / 16; v->hm = (h + 15) / 16;
	v->level = h264_level(w, h, fps);
	v->gop = (int)(fps * 2 + 0.5);
	if (v->gop > 250) v->gop = 250;
	if (v->gop < 1) v->gop = 1;
	VAStatus s;
	v->fd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
	if (v->fd < 0) { snprintf(why, n, "no graphics chip to encode with"); rv_close(v); return NULL; }
	v->va = vaGetDisplayDRM(v->fd);
	if (!v->va) { snprintf(why, n, "no video driver for the graphics chip"); rv_close(v); return NULL; }
	vaSetInfoCallback(v->va, quiet, NULL);
	int ma, mi;
	if (!OK(s = vaInitialize(v->va, &ma, &mi))) { fail(why, n, "the video driver did not start", s); vaSetErrorCallback(v->va, quiet, NULL); rv_close(v); return NULL; }
	snprintf(v->driver, sizeof v->driver, "%s", vaQueryVendorString(v->va));

	VAConfigAttrib at[3] = { { VAConfigAttribRTFormat, VA_RT_FORMAT_YUV420 }, { VAConfigAttribRateControl, VA_RC_CQP },
	                         { VAConfigAttribEncPackedHeaders, VA_ENC_PACKED_HEADER_SEQUENCE | VA_ENC_PACKED_HEADER_PICTURE | VA_ENC_PACKED_HEADER_SLICE } };
	if (!OK(s = vaCreateConfig(v->va, VAProfileH264High, VAEntrypointEncSlice, at, 3, &v->enc_cfg))) { fail(why, n, "the graphics chip cannot encode H.264", s); rv_close(v); return NULL; }
	if (!OK(s = vaCreateConfig(v->va, VAProfileNone, VAEntrypointVideoProc, NULL, 0, &v->vpp_cfg))) { fail(why, n, "the graphics chip cannot convert pictures", s); rv_close(v); return NULL; }

	VASurfaceAttrib sa[2] = {
		{ .type = VASurfaceAttribPixelFormat, .flags = VA_SURFACE_ATTRIB_SETTABLE, .value = { .type = VAGenericValueTypeInteger, .value.i = VA_FOURCC_BGRX } },
		{ .type = VASurfaceAttribUsageHint, .flags = VA_SURFACE_ATTRIB_SETTABLE,
		  .value = { .type = VAGenericValueTypeInteger, .value.i = VA_SURFACE_ATTRIB_USAGE_HINT_VPP_READ | VA_SURFACE_ATTRIB_USAGE_HINT_EXPORT } },
	};
	if (nbuf < 1 || nbuf > RV_MAX_BUF) nbuf = RV_MAX_BUF;
	for (int i = 0; i < nbuf; i++) bufs[i].fd = -1;
	if (!OK(s = vaCreateSurfaces(v->va, VA_RT_FORMAT_RGB32, (unsigned)w, (unsigned)h, v->rgb, (unsigned)nbuf, sa, 2))) { fail(why, n, "no room on the graphics chip for the pictures", s); rv_close(v); return NULL; }
	v->nbuf = nbuf;
	for (int i = 0; i < nbuf; i++) {
		VADRMPRIMESurfaceDescriptor d;
		if (!OK(s = vaExportSurfaceHandle(v->va, v->rgb[i], VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
		                                  VA_EXPORT_SURFACE_READ_WRITE | VA_EXPORT_SURFACE_COMPOSED_LAYERS, &d))) {
			for (int j = 0; j < i; j++) close(bufs[j].fd);
			fail(why, n, "the pictures cannot be shared with the compositor", s); rv_close(v); return NULL;
		}
		for (uint32_t k = 1; k < d.num_objects; k++) close(d.objects[k].fd);
		if (d.num_objects != 1 || d.num_layers != 1 || d.layers[0].num_planes != 1) {
			close(d.objects[0].fd);
			for (int j = 0; j < i; j++) close(bufs[j].fd);
			snprintf(why, n, "the graphics chip's pictures have a layout the compositor cannot draw into"); rv_close(v); return NULL;
		}
		bufs[i].fd = d.objects[0].fd;
		bufs[i].stride = d.layers[0].pitch[0];
		bufs[i].offset = d.layers[0].offset[0];
		bufs[i].modifier = d.objects[0].drm_format_modifier;
	}
	VASurfaceID yuv[SLOTS];
	int cw = v->wm * 16, ch = v->hm * 16;          /* the coded size: whole macroblocks (the rest is cropped by the SPS) */
	if (!OK(s = vaCreateSurfaces(v->va, VA_RT_FORMAT_YUV420, (unsigned)cw, (unsigned)ch, yuv, SLOTS, NULL, 0)) ||
	    !OK(s = vaCreateSurfaces(v->va, VA_RT_FORMAT_YUV420, (unsigned)cw, (unsigned)ch, v->recon, 2, NULL, 0))) {
		for (int i = 0; i < nbuf; i++) close(bufs[i].fd);
		fail(why, n, "no room on the graphics chip for the encoder", s); rv_close(v); return NULL;
	}
	for (int i = 0; i < SLOTS; i++) v->slot[i].yuv = yuv[i];
	if (!OK(s = vaCreateContext(v->va, v->vpp_cfg, cw, ch, VA_PROGRESSIVE, yuv, SLOTS, &v->vpp)) ||
	    !OK(s = vaCreateContext(v->va, v->enc_cfg, cw, ch, VA_PROGRESSIVE, v->recon, 2, &v->enc))) {
		for (int i = 0; i < nbuf; i++) close(bufs[i].fd);
		fail(why, n, "the encoder did not start", s); rv_close(v); return NULL;
	}
	unsigned coded_size = (unsigned)(cw * ch * 3 / 2 + 65536);
	for (int i = 0; i < SLOTS; i++)
		if (!OK(s = vaCreateBuffer(v->va, v->enc, VAEncCodedBufferType, coded_size, 1, NULL, &v->slot[i].coded))) {
			for (int j = 0; j < nbuf; j++) close(bufs[j].fd);
			fail(why, n, "no room for the coded pictures", s); rv_close(v); return NULL;
		}
	return v;
}

/* ---- one picture ------------------------------------------------------------------------------------------------------- */

static int add(struct rv *v, VABufferID *list, int *nb, VABufferType type, unsigned size, void *data)
{
	if (!OK(vaCreateBuffer(v->va, v->enc, type, size, 1, data, &list[*nb]))) return -1;
	(*nb)++;
	return 0;
}

static int add_packed(struct rv *v, VABufferID *list, int *nb, unsigned type, const uint8_t *data, size_t bits)
{
	if (!bits) return -1;
	VAEncPackedHeaderParameterBuffer p = { .type = type, .bit_length = (unsigned)bits, .has_emulation_bytes = 1 };
	if (add(v, list, nb, VAEncPackedHeaderParameterBufferType, sizeof p, &p)) return -1;
	return add(v, list, nb, VAEncPackedHeaderDataBufferType, (unsigned)((bits + 7) / 8), (void *)data);
}

static int convert(struct rv *v, int index, VASurfaceID to)
{
	VAProcPipelineParameterBuffer pp = { 0 };
	VARectangle out = { 0, 0, (uint16_t)v->w, (uint16_t)v->h };
	pp.surface = v->rgb[index];
	pp.output_region = &out;
	pp.output_background_color = 0xff000000;             /* the rows below the picture (cropped away): black */
	pp.surface_color_standard = VAProcColorStandardSRGB;
	pp.output_color_standard = VAProcColorStandardBT709;
	pp.input_color_properties.color_range = VA_SOURCE_RANGE_FULL;
	pp.output_color_properties.color_range = VA_SOURCE_RANGE_REDUCED;
	VABufferID b;
	if (!OK(vaCreateBuffer(v->va, v->vpp, VAProcPipelineParameterBufferType, sizeof pp, 1, &pp, &b))) return -1;
	int ok = OK(vaBeginPicture(v->va, v->vpp, to)) && OK(vaRenderPicture(v->va, v->vpp, &b, 1)) && OK(vaEndPicture(v->va, v->vpp));
	vaDestroyBuffer(v->va, b);
	return ok ? 0 : -1;
}

static void invalid_pic(VAPictureH264 *p) { memset(p, 0, sizeof *p); p->picture_id = VA_INVALID_SURFACE; p->flags = VA_PICTURE_H264_INVALID; }

static int encode(struct rv *v, struct slot *sl)
{
	int idr = v->count == 0 || v->since_idr >= (unsigned)v->gop;
	if (idr) { v->frame_num = 0; v->since_idr = 0; v->idr_id = (v->idr_id + 1) & 0xffff; }
	sl->idr = idr;
	VASurfaceID cur = v->recon[v->frame_num & 1], ref = v->recon[(v->frame_num + 1) & 1];
	VABufferID list[12];
	int nb = 0, bad = 0;
	uint8_t sps[128], pps[64], sh[64];

	if (idr) {
		VAEncSequenceParameterBufferH264 q = { 0 };
		/* The stream says its true level (rec_h264.c: 6.0 for 2880x1800 at 120 Hz); the encoder is told at most 5.2.
		   (Told level 6, the Intel encoder (iHD 26.3) uses level 6's far longer motion vectors and its P pictures came
		   out ten times larger and wrong. Within 5.2's limits a stream is still a valid level 6 stream.) */
		q.level_idc = (uint8_t)(v->level > 52 ? 52 : v->level);
		q.intra_period = q.intra_idr_period = (unsigned)v->gop;
		q.ip_period = 1;
		q.max_num_ref_frames = 1;
		q.picture_width_in_mbs = (uint16_t)v->wm;
		q.picture_height_in_mbs = (uint16_t)v->hm;
		q.seq_fields.bits.chroma_format_idc = 1;
		q.seq_fields.bits.frame_mbs_only_flag = 1;
		q.seq_fields.bits.direct_8x8_inference_flag = 1;
		q.seq_fields.bits.log2_max_frame_num_minus4 = H264_FRAME_NUM_BITS - 4;
		q.seq_fields.bits.pic_order_cnt_type = 2;
		int cr = (v->wm * 16 - v->w) / 2, cb = (v->hm * 16 - v->h) / 2;
		q.frame_cropping_flag = cr || cb;
		q.frame_crop_right_offset = (unsigned)cr;
		q.frame_crop_bottom_offset = (unsigned)cb;
		q.vui_parameters_present_flag = 1;
		q.vui_fields.bits.aspect_ratio_info_present_flag = 1;
		q.vui_fields.bits.bitstream_restriction_flag = 1;
		q.vui_fields.bits.log2_max_mv_length_horizontal = 16;
		q.vui_fields.bits.log2_max_mv_length_vertical = 16;
		q.aspect_ratio_idc = 1;
		q.sar_width = q.sar_height = 1;
		struct h264_seq hs = { v->w, v->h, v->level };
		bad |= add(v, list, &nb, VAEncSequenceParameterBufferType, sizeof q, &q);
		bad |= add_packed(v, list, &nb, VAEncPackedHeaderSequence, sps, h264_write_sps(&hs, sps, sizeof sps));
		bad |= add_packed(v, list, &nb, VAEncPackedHeaderPicture, pps, h264_write_pps(pps, sizeof pps));
	}
	VAEncPictureParameterBufferH264 p = { 0 };
	p.CurrPic.picture_id = cur;
	p.CurrPic.frame_idx = v->frame_num;
	p.CurrPic.TopFieldOrderCnt = p.CurrPic.BottomFieldOrderCnt = (int32_t)(2 * v->frame_num);
	for (int i = 0; i < 16; i++) invalid_pic(&p.ReferenceFrames[i]);
	VAPictureH264 r;
	invalid_pic(&r);
	if (!idr) {
		r.picture_id = ref;
		r.frame_idx = v->frame_num - 1;
		r.flags = VA_PICTURE_H264_SHORT_TERM_REFERENCE;
		r.TopFieldOrderCnt = r.BottomFieldOrderCnt = (int32_t)(2 * (v->frame_num - 1));
		p.ReferenceFrames[0] = r;
	}
	p.coded_buf = sl->coded;
	p.frame_num = (uint16_t)v->frame_num;
	p.pic_init_qp = 26;
	p.pic_fields.bits.idr_pic_flag = (unsigned)idr;
	p.pic_fields.bits.reference_pic_flag = 1;
	p.pic_fields.bits.entropy_coding_mode_flag = 1;
	p.pic_fields.bits.transform_8x8_mode_flag = 1;
	p.pic_fields.bits.deblocking_filter_control_present_flag = 1;
	bad |= add(v, list, &nb, VAEncPictureParameterBufferType, sizeof p, &p);

	VAEncSliceParameterBufferH264 s = { 0 };
	s.num_macroblocks = (unsigned)(v->wm * v->hm);
	s.macroblock_info = VA_INVALID_ID;
	s.slice_type = idr ? 2 : 0;
	s.idr_pic_id = (uint16_t)v->idr_id;
	for (int i = 0; i < 32; i++) { invalid_pic(&s.RefPicList0[i]); invalid_pic(&s.RefPicList1[i]); }
	if (!idr) s.RefPicList0[0] = r;
	s.slice_qp_delta = QP - 26;
	bad |= add(v, list, &nb, VAEncSliceParameterBufferType, sizeof s, &s);
	struct h264_slice hs = { idr, v->idr_id, v->frame_num, QP };
	bad |= add_packed(v, list, &nb, VAEncPackedHeaderSlice, sh, h264_write_slice_header(&hs, sh, sizeof sh));

	int ok = !bad && OK(vaBeginPicture(v->va, v->enc, sl->yuv)) && OK(vaRenderPicture(v->va, v->enc, list, nb)) && OK(vaEndPicture(v->va, v->enc));
	for (int i = 0; i < nb; i++) vaDestroyBuffer(v->va, list[i]);
	if (!ok) return -1;
	v->frame_num++;
	v->since_idr++;
	v->count++;
	return 0;
}

/* The slot's coded picture, once the GPU is done, to put. */
static int collect(struct rv *v, struct slot *sl, rv_put put, void *ud)
{
	sl->busy = 0;
	VACodedBufferSegment *seg;
	if (!OK(vaMapBuffer(v->va, sl->coded, (void **)&seg))) return -1;   /* (waits for the encoder) */
	size_t len = 0;
	for (VACodedBufferSegment *g = seg; g; g = g->next) len += g->size;
	if (len > v->out_cap) {
		uint8_t *o = realloc(v->out, len);
		if (!o) { vaUnmapBuffer(v->va, sl->coded); return -1; }
		v->out = o; v->out_cap = len;
	}
	size_t at = 0;
	for (VACodedBufferSegment *g = seg; g; g = g->next) { memcpy(v->out + at, g->buf, g->size); at += g->size; }
	vaUnmapBuffer(v->va, sl->coded);
	put(ud, v->out, len, sl->idr, sl->t_us);
	return 0;
}

int rv_frame(struct rv *v, int index, uint64_t t_us, rv_put put, void *ud)
{
	if (index < 0 || index >= v->nbuf) return -2;
	struct slot *sl = &v->slot[v->next];
	int freed = -1;
	if (sl->busy) {                                     /* (only if rv_frame comes faster than the slots: not with 2) */
		if (collect(v, sl, put, ud)) return -2;
		freed = sl->rgb;
		if (v->pending == v->next) v->pending = -1;
	}
	if (convert(v, index, sl->yuv) || encode(v, sl)) return -2;
	sl->busy = 1;
	sl->rgb = index;
	sl->t_us = t_us;
	int before = v->pending;
	v->pending = v->next;
	v->next = (v->next + 1) % SLOTS;
	if (before >= 0 && v->slot[before].busy) {          /* the picture before: finished by now, or soon */
		if (collect(v, &v->slot[before], put, ud)) return -2;
		if (freed >= 0) return -2;                      /* (cannot happen with SLOTS 2) */
		freed = v->slot[before].rgb;
	}
	return freed;
}

int rv_finish(struct rv *v, rv_put put, void *ud)
{
	if (v->pending < 0 || !v->slot[v->pending].busy) return -1;
	struct slot *sl = &v->slot[v->pending];
	v->pending = -1;
	if (collect(v, sl, put, ud)) return -2;
	return sl->rgb;
}
