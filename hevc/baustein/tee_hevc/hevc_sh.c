/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_sh.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: slice segment header (7.3.6, 7.4.7) */
#include "hevc_sh.h"

#include <string.h>

#include "hevc_ps.h"

#define U(n, nm)          hevc_br_tu(b, n, nm, 0, 0, 0, 0)
#define U1(n, nm, i)      hevc_br_tu(b, n, nm, 1, i, 0, 0)
#define UE(nm)            hevc_br_tue(b, nm, 0, 0, 0, 0)
#define UE1(nm, i)        hevc_br_tue(b, nm, 1, i, 0, 0)
#define SE(nm)            hevc_br_tse(b, nm, 0, 0, 0, 0)
#define SE1(nm, i)        hevc_br_tse(b, nm, 1, i, 0, 0)
#define SE2(nm, i, j)     hevc_br_tse(b, nm, 2, i, j, 0)

#define RANGE(v, lo, hi, nm)                                                                                       \
	do {                                                                                                       \
		if (hevc_br_failed(b))                                                                             \
			return hevc_fail(err, HEVC_E_BITSTREAM, "slice header: %s: end of data or bad Exp-Golomb code",\
			                 nm);                                                                      \
		if ((int64_t)(v) < (int64_t)(lo) || (int64_t)(v) > (int64_t)(hi))                                  \
			return hevc_fail(err, HEVC_E_BITSTREAM, "slice header: %s = %lld out of range %lld .. %lld", \
			                 nm, (long long)(v), (long long)(lo), (long long)(hi));                     \
	} while (0)

/* Ceil( Log2( x ) ) for x >= 1 */
static int ceil_log2(uint32_t x)
{
	int n = 0;

	while (((uint64_t)1 << n) < x)
		n++;
	return n;
}

static int pos_mod(int a, int m)
{
	const int r = a % m;

	return r < 0 ? r + m : r;
}

int hevc_poc_derive(int log2_max_poc_lsb, int poc_lsb, int prev_tid0_poc, int msb_reset)
{
	const int max = 1 << log2_max_poc_lsb;
	int msb;

	if (msb_reset)                                  /* IRAP picture with NoRaslOutputFlag = 1: PicOrderCntMsb = 0 */
		msb = 0;
	else {
		const int prev_lsb = pos_mod(prev_tid0_poc, max);  /* slice_pic_order_cnt_lsb of prevTid0Pic */
		const int prev_msb = prev_tid0_poc - prev_lsb;     /* PicOrderCntMsb of prevTid0Pic */

		if (poc_lsb < prev_lsb && prev_lsb - poc_lsb >= max / 2)        /* 8-1 */
			msb = prev_msb + max;
		else if (poc_lsb > prev_lsb && poc_lsb - prev_lsb > max / 2)
			msb = prev_msb - max;
		else
			msb = prev_msb;
	}
	return msb + poc_lsb;                                              /* 8-2 */
}

int hevc_sh_parse_start(hevc_br *b, const hevc_nal_hdr *nh, hevc_slice_hdr *sh, hevc_err *err)
{
	uint32_t v;

	memset(sh, 0, sizeof(*sh));
	sh->nal_type = nh->type;
	sh->temporal_id = nh->temporal_id;
	sh->first_slice_in_pic = (int)U(1, "first_slice_segment_in_pic_flag");
	if (nh->type >= HEVC_NAL_BLA_W_LP && nh->type <= 23)              /* BLA_W_LP .. RSV_IRAP_VCL23 */
		sh->no_output_of_prior_pics = (int)U(1, "no_output_of_prior_pics_flag");
	v = UE("slice_pic_parameter_set_id");
	RANGE(v, 0, HEVC_MAX_PPS - 1, "slice_pic_parameter_set_id");
	sh->pps_id = (int)v;
	return HEVC_OK;
}

/* pred_weight_table() (7.3.6.3) with the final weights and offsets of 7.4.7.3 for 8-bit samples
   (high_precision_offsets_enabled_flag 0: WpOffsetBdShift 0, wpOffsetHalfRangeC 128) */
static int pred_weight_table(hevc_br *b, const hevc_sps *sps, hevc_slice_hdr *sh, hevc_err *err)
{
	const int chroma = sps->chroma_format_idc != 0;            /* ChromaArrayType != 0 (no separate planes) */
	const int half_c = 1 << 7;                                 /* wpOffsetHalfRangeC */
	uint32_t v;

	v = UE("luma_log2_weight_denom");
	RANGE(v, 0, 7, "luma_log2_weight_denom");
	sh->luma_log2_wd = (int)v;
	sh->chroma_log2_wd = sh->luma_log2_wd;
	if (chroma) {
		const int32_t d = SE("delta_chroma_log2_weight_denom");

		RANGE(sh->luma_log2_wd + d, 0, 7, "ChromaLog2WeightDenom");
		sh->chroma_log2_wd = sh->luma_log2_wd + d;
	}
	for (int l = 0; l < (sh->type == HEVC_SLICE_B ? 2 : 1); l++) {
		const int n = sh->num_ref_idx[l];
		uint8_t lflag[HEVC_MAX_REFS] = { 0 }, cflag[HEVC_MAX_REFS] = { 0 };

		/* the flags are present for every entry: in a single-layer stream without the current picture as reference
		   the POC of RefPicListX[ i ] always differs from the current picture's */
		for (int i = 0; i < n; i++)
			lflag[i] = (uint8_t)U1(1, l ? "luma_weight_l1_flag" : "luma_weight_l0_flag", i);
		if (chroma)
			for (int i = 0; i < n; i++)
				cflag[i] = (uint8_t)U1(1, l ? "chroma_weight_l1_flag" : "chroma_weight_l0_flag", i);
		for (int i = 0; i < n; i++) {
			sh->luma_w[l][i] = (int16_t)(1 << sh->luma_log2_wd);
			sh->luma_o[l][i] = 0;
			if (lflag[i]) {
				const int32_t dw = SE1(l ? "delta_luma_weight_l1" : "delta_luma_weight_l0", i);
				int32_t o;

				RANGE(dw, -128, 127, "delta_luma_weight_lX");
				o = SE1(l ? "luma_offset_l1" : "luma_offset_l0", i);
				RANGE(o, -128, 127, "luma_offset_lX");          /* -wpOffsetHalfRangeY .. wpOffsetHalfRangeY - 1 */
				sh->luma_w[l][i] = (int16_t)((1 << sh->luma_log2_wd) + dw);   /* LumaWeightLX */
				sh->luma_o[l][i] = (int16_t)o;                  /* << (BitDepthY - 8) = 0 */
			}
			for (int j = 0; j < 2; j++) {
				sh->chroma_w[l][i][j] = (int16_t)(1 << sh->chroma_log2_wd);
				sh->chroma_o[l][i][j] = 0;
			}
			if (cflag[i])
				for (int j = 0; j < 2; j++) {
					const int32_t dw = SE2(l ? "delta_chroma_weight_l1" : "delta_chroma_weight_l0", i, j);
					int32_t doff, w, o;

					RANGE(dw, -128, 127, "delta_chroma_weight_lX");
					doff = SE2(l ? "delta_chroma_offset_l1" : "delta_chroma_offset_l0", i, j);
					RANGE(doff, -4 * half_c, 4 * half_c - 1, "delta_chroma_offset_lX");
					w = (1 << sh->chroma_log2_wd) + dw;                              /* ChromaWeightLX */
					o = (half_c - ((half_c * w) >> sh->chroma_log2_wd)) + doff;      /* ChromaOffsetLX */
					if (o < -half_c)
						o = -half_c;
					if (o > half_c - 1)
						o = half_c - 1;
					sh->chroma_w[l][i][j] = (int16_t)w;
					sh->chroma_o[l][i][j] = (int16_t)o;
				}
		}
	}
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "pred_weight_table: end of data");
	return HEVC_OK;
}

int hevc_sh_parse_rest(hevc_br *b, const hevc_nal_hdr *nh, const hevc_sps *sps, const hevc_pps *pps,
                       const hevc_rbsp *rbsp, hevc_sh_ctx *c, hevc_slice_hdr *sh, hevc_err *err)
{
	const int idr = HEVC_NAL_IS_IDR(nh->type), irap = HEVC_NAL_IS_IRAP(nh->type);
	const int max_dec_minus1 = sps->max_dec_pic_buffering - 1;
	uint32_t v;
	int32_t sv;
	int ret;

	c->poc = 0;
	c->num_pic_total_curr = 0;
	c->num_lt_sps = 0;
	c->slice_qp_delta = 0;
	c->dependent_parsed = 0;
	sh->pic_output_flag = 1;
	sh->collocated_from_l0 = 1;
	sh->max_num_merge_cand = 5;
	if (!sh->first_slice_in_pic) {
		if (pps->dependent_slice_segments)
			sh->dependent = (int)U(1, "dependent_slice_segment_flag");
		v = U(ceil_log2((uint32_t)sps->pic_size_ctb), "slice_segment_address");
		RANGE(v, 1, sps->pic_size_ctb - 1, "slice_segment_address");
		sh->segment_addr = (int)v;
	}
	if (!sh->dependent) {
		for (int i = 0; i < pps->num_extra_slice_header_bits; i++)
			U1(1, "slice_reserved_flag", i);
		v = UE("slice_type");
		RANGE(v, 0, 2, "slice_type");
		sh->type = (int)v;
		if ((irap || max_dec_minus1 == 0) && sh->type != HEVC_SLICE_I)
			return hevc_fail(err, HEVC_E_BITSTREAM, "slice_type %d in an %s picture", sh->type,
			                 irap ? "IRAP" : "intra-only (sps_max_dec_pic_buffering_minus1 0)");
		if (pps->output_flag_present)
			sh->pic_output_flag = (int)U(1, "pic_output_flag");
		if (!idr) {
			const int max_lsb = 1 << sps->log2_max_poc_lsb;

			sh->poc_lsb = (int)U(sps->log2_max_poc_lsb, "slice_pic_order_cnt_lsb");
			sh->short_term_ref_pic_set_sps_flag = (int)U(1, "short_term_ref_pic_set_sps_flag");
			if (!sh->short_term_ref_pic_set_sps_flag) {
				const size_t at = b->pos;

				if ((ret = hevc_st_rps_parse(b, sps->num_st_rps, sps->num_st_rps, sps->st_rps, max_dec_minus1,
				                             &sh->st_rps, err)))
					return ret;
				sh->st_rps_bits = (int)(b->pos - at);
				sh->short_term_ref_pic_set_idx = sps->num_st_rps;
			} else {
				if (sps->num_st_rps == 0)
					return hevc_fail(err, HEVC_E_BITSTREAM, "short_term_ref_pic_set_sps_flag 1 without SPS sets");
				if (sps->num_st_rps > 1) {
					v = U(ceil_log2((uint32_t)sps->num_st_rps), "short_term_ref_pic_set_idx");
					RANGE(v, 0, sps->num_st_rps - 1, "short_term_ref_pic_set_idx");
					sh->short_term_ref_pic_set_idx = (int)v;
				}
				sh->st_rps = sps->st_rps[sh->short_term_ref_pic_set_idx];
			}
			/* 8.3.1 */
			c->poc = hevc_poc_derive(sps->log2_max_poc_lsb, sh->poc_lsb, c->prev_tid0_poc, irap && c->no_rasl_output);
			for (int i = 0; i < sh->st_rps.num_negative; i++)
				c->num_pic_total_curr += sh->st_rps.used_s0[i];
			for (int i = 0; i < sh->st_rps.num_positive; i++)
				c->num_pic_total_curr += sh->st_rps.used_s1[i];
			if (sps->long_term_refs_present) {
				const int nst = sh->st_rps.num_negative + sh->st_rps.num_positive;
				uint32_t nlt_sps = 0, nlt_pics;
				int64_t msb_cycle = 0;                       /* DeltaPocMsbCycleLt (7-52) */

				if (sps->num_lt_sps > 0) {
					nlt_sps = UE("num_long_term_sps");
					RANGE(nlt_sps, 0, sps->num_lt_sps, "num_long_term_sps");
				}
				nlt_pics = UE("num_long_term_pics");
				RANGE(nlt_pics, 0, max_dec_minus1 - nst - (int)nlt_sps, "num_long_term_pics");
				c->num_lt_sps = (int)nlt_sps;
				sh->num_lt = (int)(nlt_sps + nlt_pics);
				for (int i = 0; i < sh->num_lt; i++) {
					int lsb, used;
					unsigned msb_present;

					if (i < (int)nlt_sps) {
						uint32_t idx = 0;

						if (sps->num_lt_sps > 1) {
							idx = U1(ceil_log2((uint32_t)sps->num_lt_sps), "lt_idx_sps", i);
							RANGE(idx, 0, sps->num_lt_sps - 1, "lt_idx_sps");
						}
						lsb = sps->lt_poc_lsb_sps[idx];                 /* PocLsbLt */
						used = sps->lt_used_sps[idx];                   /* UsedByCurrPicLt */
					} else {
						lsb = (int)U1(sps->log2_max_poc_lsb, "poc_lsb_lt", i);
						used = (int)U1(1, "used_by_curr_pic_lt_flag", i);
					}
					msb_present = U1(1, "delta_poc_msb_present_flag", i);
					if (msb_present) {
						const uint32_t d = UE1("delta_poc_msb_cycle_lt", i);

						RANGE(d, 0, (int64_t)1 << (32 - sps->log2_max_poc_lsb), "delta_poc_msb_cycle_lt");
						msb_cycle = (i == 0 || i == (int)nlt_sps) ? (int64_t)d : msb_cycle + d;
					} else if (i == 0 || i == (int)nlt_sps)
						msb_cycle = 0;                      /* delta_poc_msb_cycle_lt inferred 0 */
					sh->lt_poc[i] = lsb;
					if (msb_present) {
						/* 8-5: pocLt += PicOrderCntVal - DeltaPocMsbCycleLt * MaxPicOrderCntLsb -
						   ( PicOrderCntVal & ( MaxPicOrderCntLsb - 1 ) ) */
						const int64_t full = (int64_t)lsb + c->poc - msb_cycle * max_lsb - pos_mod(c->poc, max_lsb);

						if (full < INT32_MIN || full > INT32_MAX)
							return hevc_fail(err, HEVC_E_BITSTREAM, "long-term POC out of range");
						sh->lt_poc[i] = (int)full;
					}
					sh->lt_used[i] = (uint8_t)used;
					sh->lt_msb_present[i] = (uint8_t)msb_present;
					c->num_pic_total_curr += used;
				}
			}
			if (sps->temporal_mvp)
				sh->temporal_mvp = (int)U(1, "slice_temporal_mvp_enabled_flag");
		} else
			c->poc = 0;                                  /* IDR: slice_pic_order_cnt_lsb inferred 0, MSB 0 */
		if (sps->sao) {
			sh->sao_luma = (int)U(1, "slice_sao_luma_flag");
			if (sps->chroma_format_idc != 0)              /* ChromaArrayType != 0 */
				sh->sao_chroma = (int)U(1, "slice_sao_chroma_flag");
		}
		if (sh->type != HEVC_SLICE_I) {
			sh->num_ref_idx[0] = pps->num_ref_idx_default[0];
			sh->num_ref_idx[1] = sh->type == HEVC_SLICE_B ? pps->num_ref_idx_default[1] : 0;
			if (U(1, "num_ref_idx_active_override_flag")) {
				v = UE("num_ref_idx_l0_active_minus1");
				RANGE(v, 0, 14, "num_ref_idx_l0_active_minus1");
				sh->num_ref_idx[0] = (int)v + 1;
				if (sh->type == HEVC_SLICE_B) {
					v = UE("num_ref_idx_l1_active_minus1");
					RANGE(v, 0, 14, "num_ref_idx_l1_active_minus1");
					sh->num_ref_idx[1] = (int)v + 1;
				}
			}
			if (c->num_pic_total_curr == 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "%s slice without reference pictures (NumPicTotalCurr 0)",
				                 sh->type == HEVC_SLICE_B ? "B" : "P");
			if (pps->lists_modification_present && c->num_pic_total_curr > 1) {
				/* ref_pic_lists_modification() (7.3.6.2) */
				const int bits = ceil_log2((uint32_t)c->num_pic_total_curr);

				for (int l = 0; l < (sh->type == HEVC_SLICE_B ? 2 : 1); l++) {
					sh->list_mod[l] = (int)U(1, l ? "ref_pic_list_modification_flag_l1" :
					                                "ref_pic_list_modification_flag_l0");
					if (sh->list_mod[l])
						for (int i = 0; i < sh->num_ref_idx[l]; i++) {
							v = U1(bits, l ? "list_entry_l1" : "list_entry_l0", i);
							RANGE(v, 0, c->num_pic_total_curr - 1, "list_entry_lX");
							sh->list_entry[l][i] = (int)v;
						}
				}
			}
			if (sh->type == HEVC_SLICE_B)
				sh->mvd_l1_zero = (int)U(1, "mvd_l1_zero_flag");
			if (pps->cabac_init_present)
				sh->cabac_init_flag = (int)U(1, "cabac_init_flag");
			if (sh->temporal_mvp) {
				if (sh->type == HEVC_SLICE_B)
					sh->collocated_from_l0 = (int)U(1, "collocated_from_l0_flag");
				if (sh->num_ref_idx[sh->collocated_from_l0 ? 0 : 1] > 1) {
					v = UE("collocated_ref_idx");
					RANGE(v, 0, sh->num_ref_idx[sh->collocated_from_l0 ? 0 : 1] - 1, "collocated_ref_idx");
					sh->collocated_ref_idx = (int)v;
				}
			}
			if ((pps->weighted_pred && sh->type == HEVC_SLICE_P) || (pps->weighted_bipred && sh->type == HEVC_SLICE_B)) {
				if ((ret = pred_weight_table(b, sps, sh, err)))
					return ret;
			} else
				for (int l = 0; l < 2; l++)
					for (int i = 0; i < HEVC_MAX_REFS; i++) {
						sh->luma_w[l][i] = 1;
						sh->chroma_w[l][i][0] = sh->chroma_w[l][i][1] = 1;
					}
			v = UE("five_minus_max_num_merge_cand");
			RANGE(v, 0, 4, "five_minus_max_num_merge_cand");
			sh->max_num_merge_cand = 5 - (int)v;
		}
		sv = SE("slice_qp_delta");
		RANGE(pps->init_qp + sv, -6 * (sps->bit_depth - 8), 51, "SliceQpY");
		c->slice_qp_delta = sv;
		sh->qp = pps->init_qp + sv;                          /* 7-54 */
		if (pps->slice_chroma_qp_offsets_present) {
			sv = SE("slice_cb_qp_offset");
			RANGE(sv, -12, 12, "slice_cb_qp_offset");
			RANGE(pps->cb_qp_offset + sv, -12, 12, "pps_cb_qp_offset + slice_cb_qp_offset");
			sh->cb_qp_offset = sv;
			sv = SE("slice_cr_qp_offset");
			RANGE(sv, -12, 12, "slice_cr_qp_offset");
			RANGE(pps->cr_qp_offset + sv, -12, 12, "pps_cr_qp_offset + slice_cr_qp_offset");
			sh->cr_qp_offset = sv;
		}
		/* deblocking: the PPS values unless the slice overrides them */
		sh->deblocking_disabled = pps->deblocking_disabled;
		sh->beta_offset_div2 = pps->beta_offset_div2;
		sh->tc_offset_div2 = pps->tc_offset_div2;
		if (pps->deblocking_override_enabled && U(1, "deblocking_filter_override_flag")) {
			sh->deblocking_disabled = (int)U(1, "slice_deblocking_filter_disabled_flag");
			if (!sh->deblocking_disabled) {
				sv = SE("slice_beta_offset_div2");
				RANGE(sv, -6, 6, "slice_beta_offset_div2");
				sh->beta_offset_div2 = sv;
				sv = SE("slice_tc_offset_div2");
				RANGE(sv, -6, 6, "slice_tc_offset_div2");
				sh->tc_offset_div2 = sv;
			}
		}
		sh->lf_across_slices = pps->lf_across_slices;
		if (pps->lf_across_slices && (sh->sao_luma || sh->sao_chroma || !sh->deblocking_disabled))
			sh->lf_across_slices = (int)U(1, "slice_loop_filter_across_slices_enabled_flag");
	}
	{
		/* entry points (7.4.7.1): offsets of the substreams in bytes of the slice segment data, emulation
		   prevention bytes counted */
		uint32_t offs[HEVC_MAX_ENTRY];
		int n = 0;

		if (pps->tiles || pps->entropy_sync) {
			const int lim = pps->tiles && !pps->entropy_sync ? pps->num_tile_cols * pps->num_tile_rows - 1 :
			                !pps->tiles ? sps->pic_h_ctb - 1 : pps->num_tile_cols * sps->pic_h_ctb - 1;

			v = UE("num_entry_point_offsets");
			RANGE(v, 0, lim < HEVC_MAX_ENTRY ? lim : HEVC_MAX_ENTRY, "num_entry_point_offsets");
			n = (int)v;
			if (n > 0) {
				uint32_t len;

				v = UE("offset_len_minus1");
				RANGE(v, 0, 31, "offset_len_minus1");
				len = v + 1;
				for (int i = 0; i < n; i++)
					offs[i] = U1((int)len, "entry_point_offset_minus1", i);
			}
		}
		if (pps->slice_header_extension_present) {
			v = UE("slice_segment_header_extension_length");
			RANGE(v, 0, 256, "slice_segment_header_extension_length");
			for (uint32_t i = 0; i < v; i++)
				U1(8, "slice_segment_header_extension_data_byte", (int)i);
		}
		/* byte_alignment() (7.3.2.12) */
		if (U(1, "alignment_bit_equal_to_one") != 1)
			return hevc_fail(err, HEVC_E_BITSTREAM, "slice header: alignment_bit_equal_to_one is 0");
		while (!hevc_br_aligned(b))
			if (U(1, "alignment_bit_equal_to_zero") != 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "slice header: alignment_bit_equal_to_zero is 1");
		if (hevc_br_failed(b) || (b->pos >> 3) >= b->size)
			return hevc_fail(err, HEVC_E_BITSTREAM, "slice header longer than the NAL unit (no slice data)");
		sh->data_offset = b->pos >> 3;
		/* firstByte[ k ] = sum of ( entry_point_offset_minus1[ n - 1 ] + 1 ), n = 1..k (7-56), counted from the
		   first slice data byte in the NAL unit; mapped to the RBSP without emulation prevention bytes */
		{
			const size_t data_nal = hevc_rbsp_to_nal(rbsp, sh->data_offset);
			uint64_t first = 0;

			for (int i = 0; i < n; i++) {
				size_t r;

				first += (uint64_t)offs[i] + 1;
				if (data_nal + first >= rbsp->nal_size)
					return hevc_fail(err, HEVC_E_BITSTREAM, "entry point %d (byte %llu) beyond the slice data", i + 1,
					                 (unsigned long long)first);
				r = hevc_nal_to_rbsp(rbsp, data_nal + (size_t)first);
				sh->entry_point[i] = (uint32_t)(r - sh->data_offset);
			}
			sh->num_entry_points = n;
		}
	}
	if (sh->dependent) {
		c->dependent_parsed = 1;
		return hevc_fail(err, HEVC_E_UNSUPPORTED, "dependent slice segments (version 1 decodes independent slice "
		                 "segments only)");
	}
	return HEVC_OK;
}
