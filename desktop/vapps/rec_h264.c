/* rec_h264.c: the H.264 headers of the Screen Recorder (see rec_h264.h). Written from the H.264 standard (ITU-T H.264,
   sections 7.3.2.1 sequence parameter set, 7.3.2.2 picture parameter set, 7.3.3 slice header, E.1.1 VUI, A.3 levels). */
#include "rec_h264.h"
#include <string.h>

/* ---- bits ---------------------------------------------------------------------------------------------------------- */

static void put_bit(struct h264_bits *b, unsigned v)
{
	size_t byte = b->bits >> 3;
	if (byte >= b->cap) { b->err = 1; return; }
	if (!(b->bits & 7)) b->buf[byte] = 0;
	if (v) b->buf[byte] |= (uint8_t)(0x80u >> (b->bits & 7));
	b->bits++;
}

static void put_u(struct h264_bits *b, int n, uint32_t v)
{
	for (int i = n - 1; i >= 0; i--) put_bit(b, (v >> i) & 1u);
}

static void put_ue(struct h264_bits *b, uint32_t v)            /* Exp-Golomb (9.1): leading zeros, then v + 1 */
{
	uint64_t x = (uint64_t)v + 1;
	int len = 0;
	while ((x >> len) > 1) len++;
	put_u(b, len, 0);
	for (int i = len; i >= 0; i--) put_bit(b, (unsigned)(x >> i) & 1u);
}

static void put_se(struct h264_bits *b, int32_t v)             /* 1, -1, 2, -2 ... become 1, 2, 3, 4 ... (9.1.1) */
{
	put_ue(b, v > 0 ? (uint32_t)v * 2 - 1 : (uint32_t)(-(int64_t)v) * 2);
}

static void trailing_bits(struct h264_bits *b)                 /* rbsp_trailing_bits: a 1, then zeros to the byte */
{
	put_bit(b, 1);
	while (b->bits & 7) put_bit(b, 0);
}

/* The NAL unit: start code, header byte, then the payload with an emulation prevention byte (03) wherever two zero bytes
   would be followed by 00..03 (7.4.1). The payload's last byte may be part-written (a slice header): it is copied as it is,
   and the bit count says how much of it counts. */
static size_t finish(const struct h264_bits *rb, int ref_idc, int type, uint8_t *out, size_t cap)
{
	if (rb->err || cap < 5) return 0;
	size_t o = 0;
	out[o++] = 0; out[o++] = 0; out[o++] = 0; out[o++] = 1;
	out[o++] = (uint8_t)(ref_idc << 5 | type);
	size_t n = (rb->bits + 7) >> 3;
	int zeros = 0;
	for (size_t i = 0; i < n; i++) {
		uint8_t c = rb->buf[i];
		if (zeros >= 2 && c <= 3) {
			if (o >= cap) return 0;
			out[o++] = 3;
			zeros = 0;
		}
		if (o >= cap) return 0;
		out[o++] = c;
		zeros = c ? 0 : zeros + 1;
	}
	size_t spare = n * 8 - rb->bits;                           /* unwritten bits at the end of the last byte */
	return o * 8 - spare;
}

size_t h264_unescape(const uint8_t *in, size_t n, uint8_t *out)
{
	size_t o = 0;
	int zeros = 0;
	for (size_t i = 0; i < n; i++) {
		if (zeros >= 2 && in[i] == 3) { zeros = 0; continue; }
		out[o++] = in[i];
		zeros = in[i] ? 0 : zeros + 1;
	}
	return o;
}

/* ---- levels (table A-1) ---------------------------------------------------------------------------------------------- */

static const struct { int idc; long mbps, fs; } levels[] = {
	{ 31, 108000, 3600 }, { 32, 216000, 5120 }, { 40, 245760, 8192 }, { 42, 522240, 8704 }, { 50, 589824, 22080 },
	{ 51, 983040, 36864 }, { 52, 2073600, 36864 }, { 60, 4177920, 139264 }, { 61, 8355840, 139264 }, { 62, 16711680, 139264 },
};

int h264_level(int width, int height, double fps)
{
	long wm = (width + 15) / 16, hm = (height + 15) / 16, fs = wm * hm;
	double mbps = (double)fs * fps;
	for (size_t i = 0; i < sizeof levels / sizeof levels[0]; i++) {
		long side = 1;
		while ((side + 1) * (side + 1) <= 8 * levels[i].fs) side++;   /* each side at most sqrt(8 * MaxFS) macroblocks */
		if (fs <= levels[i].fs && wm <= side && hm <= side && mbps <= (double)levels[i].mbps) return levels[i].idc;
	}
	return 62;
}

/* ---- the headers ----------------------------------------------------------------------------------------------------- */

size_t h264_write_sps(const struct h264_seq *q, uint8_t *buf, size_t cap)
{
	uint8_t rbsp[128];
	struct h264_bits b = { rbsp, sizeof rbsp, 0, 0 };
	int wm = (q->width + 15) / 16, hm = (q->height + 15) / 16;
	put_u(&b, 8, 100);                         /* profile_idc: High */
	put_u(&b, 8, 0);                           /* constraint_set0..5 flags, reserved_zero_2bits */
	put_u(&b, 8, (uint32_t)q->level_idc);
	put_ue(&b, 0);                             /* seq_parameter_set_id */
	put_ue(&b, 1);                             /* chroma_format_idc: 4:2:0 */
	put_ue(&b, 0);                             /* bit_depth_luma_minus8 */
	put_ue(&b, 0);                             /* bit_depth_chroma_minus8 */
	put_bit(&b, 0);                            /* qpprime_y_zero_transform_bypass_flag */
	put_bit(&b, 0);                            /* seq_scaling_matrix_present_flag */
	put_ue(&b, H264_FRAME_NUM_BITS - 4);       /* log2_max_frame_num_minus4 */
	put_ue(&b, 2);                             /* pic_order_cnt_type 2: the order is the decoding order (no B pictures) */
	put_ue(&b, 1);                             /* max_num_ref_frames */
	put_bit(&b, 0);                            /* gaps_in_frame_num_value_allowed_flag */
	put_ue(&b, (uint32_t)wm - 1);              /* pic_width_in_mbs_minus1 */
	put_ue(&b, (uint32_t)hm - 1);              /* pic_height_in_map_units_minus1 */
	put_bit(&b, 1);                            /* frame_mbs_only_flag */
	put_bit(&b, 1);                            /* direct_8x8_inference_flag */
	int crop_r = (wm * 16 - q->width) / 2, crop_b = (hm * 16 - q->height) / 2;   /* in 2-pixel units (4:2:0 frames) */
	put_bit(&b, crop_r || crop_b);             /* frame_cropping_flag */
	if (crop_r || crop_b) { put_ue(&b, 0); put_ue(&b, (uint32_t)crop_r); put_ue(&b, 0); put_ue(&b, (uint32_t)crop_b); }
	put_bit(&b, 1);                            /* vui_parameters_present_flag (E.1.1) */
	put_bit(&b, 1);                            /*   aspect_ratio_info_present_flag */
	put_u(&b, 8, 1);                           /*   aspect_ratio_idc 1: square pixels */
	put_bit(&b, 0);                            /*   overscan_info_present_flag */
	put_bit(&b, 1);                            /*   video_signal_type_present_flag */
	put_u(&b, 3, 5);                           /*     video_format: unspecified */
	put_bit(&b, 0);                            /*     video_full_range_flag: limited (16..235) */
	put_bit(&b, 1);                            /*     colour_description_present_flag */
	put_u(&b, 8, 1);                           /*     colour_primaries: BT.709 */
	put_u(&b, 8, 1);                           /*     transfer_characteristics: BT.709 */
	put_u(&b, 8, 1);                           /*     matrix_coefficients: BT.709 */
	put_bit(&b, 0);                            /*   chroma_loc_info_present_flag */
	put_bit(&b, 0);                            /*   timing_info_present_flag (the times are in the MP4 file: they vary) */
	put_bit(&b, 0);                            /*   nal_hrd_parameters_present_flag */
	put_bit(&b, 0);                            /*   vcl_hrd_parameters_present_flag */
	put_bit(&b, 0);                            /*   pic_struct_present_flag */
	put_bit(&b, 1);                            /*   bitstream_restriction_flag */
	put_bit(&b, 1);                            /*     motion_vectors_over_pic_boundaries_flag */
	put_ue(&b, 2);                             /*     max_bytes_per_pic_denom (the default) */
	put_ue(&b, 1);                             /*     max_bits_per_mb_denom (the default) */
	put_ue(&b, 16);                            /*     log2_max_mv_length_horizontal */
	put_ue(&b, 16);                            /*     log2_max_mv_length_vertical */
	put_ue(&b, 0);                             /*     max_num_reorder_frames: none */
	put_ue(&b, 1);                             /*     max_dec_frame_buffering */
	trailing_bits(&b);
	return finish(&b, 3, 7, buf, cap);
}

size_t h264_write_pps(uint8_t *buf, size_t cap)
{
	uint8_t rbsp[32];
	struct h264_bits b = { rbsp, sizeof rbsp, 0, 0 };
	put_ue(&b, 0);                             /* pic_parameter_set_id */
	put_ue(&b, 0);                             /* seq_parameter_set_id */
	put_bit(&b, 1);                            /* entropy_coding_mode_flag: CABAC */
	put_bit(&b, 0);                            /* bottom_field_pic_order_in_frame_present_flag */
	put_ue(&b, 0);                             /* num_slice_groups_minus1 */
	put_ue(&b, 0);                             /* num_ref_idx_l0_default_active_minus1 */
	put_ue(&b, 0);                             /* num_ref_idx_l1_default_active_minus1 */
	put_bit(&b, 0);                            /* weighted_pred_flag */
	put_u(&b, 2, 0);                           /* weighted_bipred_idc */
	put_se(&b, 0);                             /* pic_init_qp_minus26 (each slice says its own) */
	put_se(&b, 0);                             /* pic_init_qs_minus26 */
	put_se(&b, 0);                             /* chroma_qp_index_offset */
	put_bit(&b, 1);                            /* deblocking_filter_control_present_flag */
	put_bit(&b, 0);                            /* constrained_intra_pred_flag */
	put_bit(&b, 0);                            /* redundant_pic_cnt_present_flag */
	put_bit(&b, 1);                            /* transform_8x8_mode_flag (High) */
	put_bit(&b, 0);                            /* pic_scaling_matrix_present_flag */
	put_se(&b, 0);                             /* second_chroma_qp_index_offset */
	trailing_bits(&b);
	return finish(&b, 3, 8, buf, cap);
}

size_t h264_write_slice_header(const struct h264_slice *sl, uint8_t *buf, size_t cap)
{
	uint8_t rbsp[32];
	struct h264_bits b = { rbsp, sizeof rbsp, 0, 0 };
	put_ue(&b, 0);                             /* first_mb_in_slice: one slice per picture */
	put_ue(&b, sl->idr ? 7 : 5);               /* slice_type: I or P, and every slice of the picture is that */
	put_ue(&b, 0);                             /* pic_parameter_set_id */
	put_u(&b, H264_FRAME_NUM_BITS, sl->frame_num & ((1u << H264_FRAME_NUM_BITS) - 1));
	if (sl->idr) put_ue(&b, (uint32_t)sl->idr_id);   /* idr_pic_id */
	if (!sl->idr) {
		put_bit(&b, 0);                        /* num_ref_idx_active_override_flag */
		put_bit(&b, 0);                        /* ref_pic_list_modification_flag_l0 */
	}
	if (sl->idr) {                             /* dec_ref_pic_marking (nal_ref_idc is not 0) */
		put_bit(&b, 0);                        /*   no_output_of_prior_pics_flag */
		put_bit(&b, 0);                        /*   long_term_reference_flag */
	} else put_bit(&b, 0);                     /*   adaptive_ref_pic_marking_mode_flag: the sliding window */
	if (!sl->idr) put_ue(&b, 0);               /* cabac_init_idc */
	put_se(&b, sl->qp - 26);                   /* slice_qp_delta */
	put_ue(&b, 0);                             /* disable_deblocking_filter_idc: the filter is on */
	put_se(&b, 0);                             /* slice_alpha_c0_offset_div2 */
	put_se(&b, 0);                             /* slice_beta_offset_div2 */
	return finish(&b, 3, sl->idr ? 5 : 1, buf, cap);
}
