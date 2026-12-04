/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_ps.c; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: SPS, PPS, scaling lists, short-term reference picture sets, VUI / HRD */
#include "hevc_ps.h"

#include <string.h>

/* traced reads (b is the bit reader in every function below) */
#define U(n, nm)          hevc_br_tu(b, n, nm, 0, 0, 0, 0)
#define U1(n, nm, i)      hevc_br_tu(b, n, nm, 1, i, 0, 0)
#define U2(n, nm, i, j)   hevc_br_tu(b, n, nm, 2, i, j, 0)
#define UE(nm)            hevc_br_tue(b, nm, 0, 0, 0, 0)
#define UE1(nm, i)        hevc_br_tue(b, nm, 1, i, 0, 0)
#define UE2(nm, i, j)     hevc_br_tue(b, nm, 2, i, j, 0)
#define SE(nm)            hevc_br_tse(b, nm, 0, 0, 0, 0)
#define SE2(nm, i, j)     hevc_br_tse(b, nm, 2, i, j, 0)
#define SE3(nm, i, j, k)  hevc_br_tse(b, nm, 3, i, j, k)

/* a syntax element out of its range (or an ue(v) code too long, or the end of the RBSP reached) */
#define RANGE(v, lo, hi, nm)                                                                                       \
	do {                                                                                                       \
		if (hevc_br_failed(b))                                                                             \
			return hevc_fail(err, HEVC_E_BITSTREAM, "%s: end of data or bad Exp-Golomb code", nm);        \
		if ((int64_t)(v) < (int64_t)(lo) || (int64_t)(v) > (int64_t)(hi))                                  \
			return hevc_fail(err, HEVC_E_BITSTREAM, "%s = %lld out of range %lld .. %lld", nm,            \
			                 (long long)(v), (long long)(lo), (long long)(hi));                             \
	} while (0)

#define MIN(a, b) ((a) < (b) ? (a) : (b))

/* ---- scaling lists (7.3.4, 7.4.5) --------------------------------------------------------------------------------- */
/* Table 7-6: default values of ScalingList[ 1..3 ][ matrixId ][ i ], i = 0..63 (up-right diagonal order) */
static const uint8_t sl_default_intra[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18, 17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21,
	24, 22, 22, 24, 24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31, 29, 36, 41, 44, 41, 36, 47, 54,
	54, 47, 65, 70, 65, 88, 88, 115
};
static const uint8_t sl_default_inter[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20,
	24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28, 28, 33, 33, 33, 33, 33, 41, 41,
	41, 41, 54, 54, 54, 71, 71, 91
};

/* 6.5.3 up-right diagonal scan of a blk x blk block: pos[i] = (x, y) */
static void diag_scan(int blk, uint8_t pos[][2])
{
	int i = 0, x = 0, y = 0;

	while (i < blk * blk) {
		while (y >= 0) {
			if (x < blk && y < blk) {
				pos[i][0] = (uint8_t)x;
				pos[i][1] = (uint8_t)y;
				i++;
			}
			y--;
			x++;
		}
		y = x;
		x = 0;
	}
}

/* ScalingList[ sizeId ][ matrixId ][ i ] (i < 16 for sizeId 0, else < 64) and the DC values of sizeId 2, 3 ->
   ScalingFactor (7-38 .. 7-43), row-major m[y * size + x] */
static void scaling_factors(const uint8_t list[4][6][64], const int dc[4][6], hevc_scaling *sc)
{
	uint8_t d4[16][2], d8[64][2];

	diag_scan(4, d4);
	diag_scan(8, d8);
	for (int m = 0; m < 6; m++) {
		for (int i = 0; i < 16; i++)
			sc->f4[m][d4[i][1] * 4 + d4[i][0]] = list[0][m][i];
		for (int i = 0; i < 64; i++) {
			const int x = d8[i][0], y = d8[i][1];

			sc->f8[m][y * 8 + x] = list[1][m][i];
			for (int j = 0; j < 2; j++)
				for (int k = 0; k < 2; k++)
					sc->f16[m][(y * 2 + j) * 16 + x * 2 + k] = list[2][m][i];
			/* sizeId 3: matrixId 0 and 3 from the 32x32 lists; 1, 2, 4, 5 as 7.4.5 derives them for
			   ChromaArrayType 3 (from the 16x16 lists of the same matrixId, never used in 4:2:0) */
			for (int j = 0; j < 4; j++)
				for (int k = 0; k < 4; k++)
					sc->f32[m][(y * 4 + j) * 32 + x * 4 + k] = (m == 0 || m == 3) ? list[3][m][i] : list[2][m][i];
		}
		sc->f16[m][0] = (uint8_t)dc[2][m];
		sc->f32[m][0] = (uint8_t)((m == 0 || m == 3) ? dc[3][m] : dc[2][m]);
	}
}

static void default_lists(uint8_t list[4][6][64], int dc[4][6])
{
	for (int s = 0; s < 4; s++)
		for (int m = 0; m < 6; m++) {
			if (s == 0)
				memset(list[s][m], 16, 64);              /* Table 7-5 */
			else
				memcpy(list[s][m], m < 3 ? sl_default_intra : sl_default_inter, 64);
			dc[s][m] = 16;
		}
}

void hevc_scaling_default(hevc_scaling *sc)
{
	uint8_t list[4][6][64];
	int dc[4][6];

	default_lists(list, dc);
	scaling_factors((const uint8_t (*)[6][64])list, (const int (*)[6])dc, sc);
}

void hevc_scaling_flat(hevc_scaling *sc)
{
	memset(sc, 16, sizeof(*sc));
}

static int scaling_list_data(hevc_br *b, hevc_scaling *sc, hevc_err *err)
{
	uint8_t list[4][6][64];
	int dc[4][6];

	default_lists(list, dc);
	for (int size_id = 0; size_id < 4; size_id++)
		for (int m = 0; m < 6; m += (size_id == 3) ? 3 : 1) {
			const int coef_num = MIN(64, 1 << (4 + (size_id << 1)));
			const unsigned pred_mode = U2(1, "scaling_list_pred_mode_flag", size_id, m);

			if (!pred_mode) {
				/* 7.4.5: copy of the reference list, or the default list when the delta is 0 */
				const uint32_t delta = UE2("scaling_list_pred_matrix_id_delta", size_id, m);

				RANGE(delta, 0, size_id == 3 ? m / 3 : m, "scaling_list_pred_matrix_id_delta");
				if (delta == 0) {
					if (size_id == 0)
						memset(list[0][m], 16, 64);
					else
						memcpy(list[size_id][m], m < 3 ? sl_default_intra : sl_default_inter, 64);
					dc[size_id][m] = 16;
				} else {
					const int ref = m - (int)delta * (size_id == 3 ? 3 : 1);

					memcpy(list[size_id][m], list[size_id][ref], 64);
					dc[size_id][m] = dc[size_id][ref];
				}
			} else {
				int next = 8;

				if (size_id > 1) {
					const int32_t dcm8 = SE2("scaling_list_dc_coef_minus8", size_id - 2, m);

					RANGE(dcm8, -7, 247, "scaling_list_dc_coef_minus8");
					next = dcm8 + 8;
					dc[size_id][m] = next;
				}
				for (int i = 0; i < coef_num; i++) {
					const int32_t delta = SE3("scaling_list_delta_coef", size_id, m, i);

					RANGE(delta, -128, 127, "scaling_list_delta_coef");
					next = (next + delta + 256) % 256;
					if (next == 0)
						return hevc_fail(err, HEVC_E_BITSTREAM, "ScalingList[%d][%d][%d] is 0", size_id, m, i);
					list[size_id][m][i] = (uint8_t)next;
				}
			}
		}
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "scaling_list_data: end of data");
	scaling_factors((const uint8_t (*)[6][64])list, (const int (*)[6])dc, sc);
	return HEVC_OK;
}

/* ---- profile_tier_level (7.3.3) ----------------------------------------------------------------------------------- */
typedef struct {
	int profile_space, profile_idc, level_idc;
	uint8_t compat[32];
} ptl_general;

/* the constraint flags between general_frame_only_constraint_flag and general_level_idc (and the sub-layer copies):
   the RExt branch, the Main 10 branch (one_picture_only), or 43 reserved bits; then inbld or a reserved bit */
static void ptl_constraints(hevc_br *b, int profile_idc, const uint8_t *compat, int sub, int i)
{
#define PC(x) (profile_idc == (x) || compat[x])
#define F(nm) (sub ? U1(1, "sub_layer_" nm, i) : U(1, "general_" nm))
#define Z(n, nm) (sub ? U1(n, "sub_layer_" nm, i) : U(n, "general_" nm))
	if (PC(4) || PC(5) || PC(6) || PC(7) || PC(8) || PC(9) || PC(10) || PC(11)) {
		F("max_12bit_constraint_flag");
		F("max_10bit_constraint_flag");
		F("max_8bit_constraint_flag");
		F("max_422chroma_constraint_flag");
		F("max_420chroma_constraint_flag");
		F("max_monochrome_constraint_flag");
		F("intra_constraint_flag");
		F("one_picture_only_constraint_flag");
		F("lower_bit_rate_constraint_flag");
		if (PC(5) || PC(9) || PC(10) || PC(11)) {
			F("max_14bit_constraint_flag");
			Z(24, "reserved_zero_33bits");   /* u(33), read as 24 + 9 bits */
			Z(9, "reserved_zero_33bits");
		} else {
			Z(24, "reserved_zero_34bits");
			Z(10, "reserved_zero_34bits");
		}
	} else if (PC(2)) {
		Z(7, "reserved_zero_7bits");
		F("one_picture_only_constraint_flag");
		Z(24, "reserved_zero_35bits");
		Z(11, "reserved_zero_35bits");
	} else {
		Z(24, "reserved_zero_43bits");
		Z(19, "reserved_zero_43bits");
	}
	if (PC(1) || PC(2) || PC(3) || PC(4) || PC(5) || PC(9) || PC(11))
		F("inbld_flag");
	else
		Z(1, "reserved_zero_bit");
#undef PC
#undef F
#undef Z
}

static int profile_tier_level(hevc_br *b, int profile_present, int max_sub_layers_minus1, ptl_general *g,
                              hevc_err *err)
{
	uint8_t sub_profile[8] = { 0 }, sub_level[8] = { 0 };

	memset(g, 0, sizeof(*g));
	if (profile_present) {
		g->profile_space = (int)U(2, "general_profile_space");
		U(1, "general_tier_flag");
		g->profile_idc = (int)U(5, "general_profile_idc");
		for (int j = 0; j < 32; j++)
			g->compat[j] = (uint8_t)U1(1, "general_profile_compatibility_flag", j);
		U(1, "general_progressive_source_flag");
		U(1, "general_interlaced_source_flag");
		U(1, "general_non_packed_constraint_flag");
		U(1, "general_frame_only_constraint_flag");
		ptl_constraints(b, g->profile_idc, g->compat, 0, 0);
	}
	g->level_idc = (int)U(8, "general_level_idc");
	for (int i = 0; i < max_sub_layers_minus1; i++) {
		sub_profile[i] = (uint8_t)U1(1, "sub_layer_profile_present_flag", i);
		sub_level[i] = (uint8_t)U1(1, "sub_layer_level_present_flag", i);
	}
	if (max_sub_layers_minus1 > 0)
		for (int i = max_sub_layers_minus1; i < 8; i++)
			U1(2, "reserved_zero_2bits", i);
	for (int i = 0; i < max_sub_layers_minus1; i++) {
		if (sub_profile[i]) {
			uint8_t compat[32];
			int idc;

			U1(2, "sub_layer_profile_space", i);
			U1(1, "sub_layer_tier_flag", i);
			idc = (int)U1(5, "sub_layer_profile_idc", i);
			for (int j = 0; j < 32; j++)
				compat[j] = (uint8_t)U2(1, "sub_layer_profile_compatibility_flag", i, j);
			U1(1, "sub_layer_progressive_source_flag", i);
			U1(1, "sub_layer_interlaced_source_flag", i);
			U1(1, "sub_layer_non_packed_constraint_flag", i);
			U1(1, "sub_layer_frame_only_constraint_flag", i);
			ptl_constraints(b, idc, compat, 1, i);
		}
		if (sub_level[i])
			U1(8, "sub_layer_level_idc", i);
	}
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "profile_tier_level: end of data");
	return HEVC_OK;
}

/* ---- st_ref_pic_set (7.3.7, 7.4.8) ------------------------------------------------------------------------------ */
int hevc_st_rps_parse(hevc_br *b, int idx, int num_sets, const hevc_st_rps *sets, int max_dec_minus1,
                      hevc_st_rps *out, hevc_err *err)
{
	unsigned inter = 0;

	memset(out, 0, sizeof(*out));
	if (idx != 0)
		inter = U(1, "inter_ref_pic_set_prediction_flag");
	if (inter) {
		/* inter RPS prediction from the set RefRpsIdx = stRpsIdx - (delta_idx_minus1 + 1) */
		uint32_t delta_idx_minus1 = 0, abs_minus1;
		uint8_t used[17], use_delta[17];
		const hevc_st_rps *ref;
		int delta_rps, n, i;
		unsigned sign;

		if (idx == num_sets) {
			delta_idx_minus1 = UE("delta_idx_minus1");
			RANGE(delta_idx_minus1, 0, idx - 1, "delta_idx_minus1");
		}
		ref = &sets[idx - ((int)delta_idx_minus1 + 1)];
		sign = U(1, "delta_rps_sign");
		abs_minus1 = UE("abs_delta_rps_minus1");
		RANGE(abs_minus1, 0, 32767, "abs_delta_rps_minus1");
		delta_rps = (1 - 2 * (int)sign) * ((int)abs_minus1 + 1);                     /* 7-60 */
		n = ref->num_negative + ref->num_positive;                                  /* NumDeltaPocs[ RefRpsIdx ] */
		for (int j = 0; j <= n; j++) {
			used[j] = (uint8_t)U1(1, "used_by_curr_pic_flag", j);
			use_delta[j] = used[j] ? 1 : (uint8_t)U1(1, "use_delta_flag", j);  /* inferred 1 when absent */
		}
		if (hevc_br_failed(b))
			return hevc_fail(err, HEVC_E_BITSTREAM, "st_ref_pic_set(%d): end of data", idx);
		/* 7-61: the negative pictures, nearest first */
		i = 0;
		for (int j = ref->num_positive - 1; j >= 0; j--) {
			const int dpoc = ref->delta_poc_s1[j] + delta_rps;

			if (dpoc < 0 && use_delta[ref->num_negative + j]) {
				if (i >= 16)
					goto too_many;
				out->delta_poc_s0[i] = dpoc;
				out->used_s0[i++] = used[ref->num_negative + j];
			}
		}
		if (delta_rps < 0 && use_delta[n]) {
			if (i >= 16)
				goto too_many;
			out->delta_poc_s0[i] = delta_rps;
			out->used_s0[i++] = used[n];
		}
		for (int j = 0; j < ref->num_negative; j++) {
			const int dpoc = ref->delta_poc_s0[j] + delta_rps;

			if (dpoc < 0 && use_delta[j]) {
				if (i >= 16)
					goto too_many;
				out->delta_poc_s0[i] = dpoc;
				out->used_s0[i++] = used[j];
			}
		}
		out->num_negative = (uint8_t)i;
		/* 7-62: the positive pictures */
		i = 0;
		for (int j = ref->num_negative - 1; j >= 0; j--) {
			const int dpoc = ref->delta_poc_s0[j] + delta_rps;

			if (dpoc > 0 && use_delta[j]) {
				if (i >= 16)
					goto too_many;
				out->delta_poc_s1[i] = dpoc;
				out->used_s1[i++] = used[j];
			}
		}
		if (delta_rps > 0 && use_delta[n]) {
			if (i >= 16)
				goto too_many;
			out->delta_poc_s1[i] = delta_rps;
			out->used_s1[i++] = used[n];
		}
		for (int j = 0; j < ref->num_positive; j++) {
			const int dpoc = ref->delta_poc_s1[j] + delta_rps;

			if (dpoc > 0 && use_delta[ref->num_negative + j]) {
				if (i >= 16)
					goto too_many;
				out->delta_poc_s1[i] = dpoc;
				out->used_s1[i++] = used[ref->num_negative + j];
			}
		}
		out->num_positive = (uint8_t)i;
		if (out->num_negative + out->num_positive > 16)
			goto too_many;
	} else {
		const uint32_t nneg = UE("num_negative_pics");
		uint32_t npos;
		int poc = 0;

		RANGE(nneg, 0, max_dec_minus1, "num_negative_pics");
		npos = UE("num_positive_pics");
		RANGE(npos, 0, max_dec_minus1 - (int)nneg, "num_positive_pics");
		out->num_negative = (uint8_t)nneg;
		out->num_positive = (uint8_t)npos;
		for (unsigned i = 0; i < nneg; i++) {
			const uint32_t d = UE1("delta_poc_s0_minus1", (int)i);

			RANGE(d, 0, 32767, "delta_poc_s0_minus1");
			poc -= (int)d + 1;                                                   /* 7-63, 7-65 */
			out->delta_poc_s0[i] = poc;
			out->used_s0[i] = (uint8_t)U1(1, "used_by_curr_pic_s0_flag", (int)i);
		}
		poc = 0;
		for (unsigned i = 0; i < npos; i++) {
			const uint32_t d = UE1("delta_poc_s1_minus1", (int)i);

			RANGE(d, 0, 32767, "delta_poc_s1_minus1");
			poc += (int)d + 1;                                                   /* 7-64, 7-66 */
			out->delta_poc_s1[i] = poc;
			out->used_s1[i] = (uint8_t)U1(1, "used_by_curr_pic_s1_flag", (int)i);
		}
	}
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "st_ref_pic_set(%d): end of data", idx);
	return HEVC_OK;
too_many:
	return hevc_fail(err, HEVC_E_BITSTREAM, "st_ref_pic_set(%d): more than 16 pictures after inter RPS prediction",
	                 idx);
}

/* ---- VUI and HRD (E.2.1 - E.2.3) ----------------------------------------------------------------------------------- */
static int sub_layer_hrd(hevc_br *b, int cpb_cnt, int sub_pic, hevc_err *err)
{
	for (int i = 0; i < cpb_cnt; i++) {
		const uint32_t br = UE1("bit_rate_value_minus1", i), cs = UE1("cpb_size_value_minus1", i);

		RANGE(br, 0, 0xFFFFFFFEu, "bit_rate_value_minus1");
		RANGE(cs, 0, 0xFFFFFFFEu, "cpb_size_value_minus1");
		if (sub_pic) {
			const uint32_t csd = UE1("cpb_size_du_value_minus1", i), brd = UE1("bit_rate_du_value_minus1", i);

			RANGE(csd, 0, 0xFFFFFFFEu, "cpb_size_du_value_minus1");
			RANGE(brd, 0, 0xFFFFFFFEu, "bit_rate_du_value_minus1");
		}
		U1(1, "cbr_flag", i);
	}
	return HEVC_OK;
}

static int hrd_parameters(hevc_br *b, int common_inf, int max_sub_layers_minus1, hevc_err *err)
{
	unsigned nal = 0, vcl = 0, sub_pic = 0;

	if (common_inf) {
		nal = U(1, "nal_hrd_parameters_present_flag");
		vcl = U(1, "vcl_hrd_parameters_present_flag");
		if (nal || vcl) {
			sub_pic = U(1, "sub_pic_hrd_params_present_flag");
			if (sub_pic) {
				U(8, "tick_divisor_minus2");
				U(5, "du_cpb_removal_delay_increment_length_minus1");
				U(1, "sub_pic_cpb_params_in_pic_timing_sei_flag");
				U(5, "dpb_output_delay_du_length_minus1");
			}
			U(4, "bit_rate_scale");
			U(4, "cpb_size_scale");
			if (sub_pic)
				U(4, "cpb_size_du_scale");
			U(5, "initial_cpb_removal_delay_length_minus1");
			U(5, "au_cpb_removal_delay_length_minus1");
			U(5, "dpb_output_delay_length_minus1");
		}
	}
	for (int i = 0; i <= max_sub_layers_minus1; i++) {
		const unsigned fixed_general = U1(1, "fixed_pic_rate_general_flag", i);
		unsigned fixed_cvs = 1, low_delay = 0;            /* fixed_pic_rate_within_cvs_flag inferred 1 (E.3.2) */
		uint32_t cpb_cnt_minus1 = 0;

		if (!fixed_general)
			fixed_cvs = U1(1, "fixed_pic_rate_within_cvs_flag", i);
		if (fixed_cvs) {
			const uint32_t d = UE1("elemental_duration_in_tc_minus1", i);

			RANGE(d, 0, 2047, "elemental_duration_in_tc_minus1");
		} else
			low_delay = U1(1, "low_delay_hrd_flag", i);
		if (!low_delay) {
			cpb_cnt_minus1 = UE1("cpb_cnt_minus1", i);
			RANGE(cpb_cnt_minus1, 0, 31, "cpb_cnt_minus1");
		}
		if (nal && sub_layer_hrd(b, (int)cpb_cnt_minus1 + 1, (int)sub_pic, err))
			return err->code;
		if (vcl && sub_layer_hrd(b, (int)cpb_cnt_minus1 + 1, (int)sub_pic, err))
			return err->code;
	}
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "hrd_parameters: end of data");
	return HEVC_OK;
}

static int vui_parameters(hevc_br *b, int max_sub_layers_minus1, hevc_err *err)
{
	if (U(1, "aspect_ratio_info_present_flag")) {
		if (U(8, "aspect_ratio_idc") == 255) {                  /* EXTENDED_SAR */
			U(16, "sar_width");
			U(16, "sar_height");
		}
	}
	if (U(1, "overscan_info_present_flag"))
		U(1, "overscan_appropriate_flag");
	if (U(1, "video_signal_type_present_flag")) {
		U(3, "video_format");
		U(1, "video_full_range_flag");
		if (U(1, "colour_description_present_flag")) {
			U(8, "colour_primaries");
			U(8, "transfer_characteristics");
			U(8, "matrix_coeffs");
		}
	}
	if (U(1, "chroma_loc_info_present_flag")) {
		const uint32_t t = UE("chroma_sample_loc_type_top_field"), bo = UE("chroma_sample_loc_type_bottom_field");

		RANGE(t, 0, 5, "chroma_sample_loc_type_top_field");
		RANGE(bo, 0, 5, "chroma_sample_loc_type_bottom_field");
	}
	U(1, "neutral_chroma_indication_flag");
	U(1, "field_seq_flag");
	U(1, "frame_field_info_present_flag");
	if (U(1, "default_display_window_flag")) {
		UE("def_disp_win_left_offset");
		UE("def_disp_win_right_offset");
		UE("def_disp_win_top_offset");
		UE("def_disp_win_bottom_offset");
	}
	if (U(1, "vui_timing_info_present_flag")) {
		U(32, "vui_num_units_in_tick");
		U(32, "vui_time_scale");
		if (U(1, "vui_poc_proportional_to_timing_flag")) {
			const uint32_t t = UE("vui_num_ticks_poc_diff_one_minus1");

			RANGE(t, 0, 0xFFFFFFFEu, "vui_num_ticks_poc_diff_one_minus1");
		}
		if (U(1, "vui_hrd_parameters_present_flag") && hrd_parameters(b, 1, max_sub_layers_minus1, err))
			return err->code;
	}
	if (U(1, "bitstream_restriction_flag")) {
		uint32_t v;

		U(1, "tiles_fixed_structure_flag");
		U(1, "motion_vectors_over_pic_boundaries_flag");
		U(1, "restricted_ref_pic_lists_flag");
		v = UE("min_spatial_segmentation_idc");
		RANGE(v, 0, 4095, "min_spatial_segmentation_idc");
		v = UE("max_bytes_per_pic_denom");
		RANGE(v, 0, 16, "max_bytes_per_pic_denom");
		v = UE("max_bits_per_min_cu_denom");
		RANGE(v, 0, 16, "max_bits_per_min_cu_denom");
		v = UE("log2_max_mv_length_horizontal");
		RANGE(v, 0, 16, "log2_max_mv_length_horizontal");
		v = UE("log2_max_mv_length_vertical");
		RANGE(v, 0, 15, "log2_max_mv_length_vertical");
	}
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "vui_parameters: end of data");
	return HEVC_OK;
}

/* ---- SPS (7.3.2.2.1, 7.4.3.2.1) --------------------------------------------------------------------------------- */
int hevc_sps_parse(hevc_br *b, hevc_sps *s, hevc_err *unsup, hevc_err *err)
{
	ptl_general g;
	uint32_t v, max_sub_minus1, sub_info, sep_plane = 0, log2_min_cb_m3, log2_diff_cb, log2_min_tb_m2, log2_diff_tb;
	int sub_w, sub_h, min_cb, ret;
	int prev_dec = -1, prev_reorder = -1;

	memset(s, 0, sizeof(*s));
	s->vps_id = (int)U(4, "sps_video_parameter_set_id");
	max_sub_minus1 = U(3, "sps_max_sub_layers_minus1");
	RANGE(max_sub_minus1, 0, 6, "sps_max_sub_layers_minus1");
	s->max_sub_layers = (int)max_sub_minus1 + 1;
	v = U(1, "sps_temporal_id_nesting_flag");
	if (max_sub_minus1 == 0 && v != 1)
		return hevc_fail(err, HEVC_E_BITSTREAM, "sps_temporal_id_nesting_flag 0 with one sub-layer");
	if ((ret = profile_tier_level(b, 1, (int)max_sub_minus1, &g, err)))
		return ret;
	s->profile_idc = g.profile_idc;
	s->compat_main = g.compat[1];
	s->level_idc = g.level_idc;
	v = UE("sps_seq_parameter_set_id");
	RANGE(v, 0, HEVC_MAX_SPS - 1, "sps_seq_parameter_set_id");
	s->id = (int)v;
	v = UE("chroma_format_idc");
	RANGE(v, 0, 3, "chroma_format_idc");
	s->chroma_format_idc = (int)v;
	if (v == 3)
		sep_plane = U(1, "separate_colour_plane_flag");
	s->pic_w = (int)UE("pic_width_in_luma_samples");
	RANGE(s->pic_w, 1, 16888, "pic_width_in_luma_samples");          /* 8 x sqrt(MaxLumaPs) of level 6.2 */
	s->pic_h = (int)UE("pic_height_in_luma_samples");
	RANGE(s->pic_h, 1, 16888, "pic_height_in_luma_samples");
	/* SubWidthC / SubHeightC (Table 6-1); 1 x 1 for monochrome and separate colour planes */
	sub_w = (s->chroma_format_idc == 1 || s->chroma_format_idc == 2) && !sep_plane ? 2 : 1;
	sub_h = s->chroma_format_idc == 1 && !sep_plane ? 2 : 1;
	if (U(1, "conformance_window_flag")) {
		const uint32_t l = UE("conf_win_left_offset"), r = UE("conf_win_right_offset");
		const uint32_t t = UE("conf_win_top_offset"), bo = UE("conf_win_bottom_offset");

		RANGE(l, 0, s->pic_w, "conf_win_left_offset");
		RANGE(r, 0, s->pic_w, "conf_win_right_offset");
		RANGE(t, 0, s->pic_h, "conf_win_top_offset");
		RANGE(bo, 0, s->pic_h, "conf_win_bottom_offset");
		/* 7.4.3.2.1: SubWidthC * (left + right) < pic_width_in_luma_samples, the same vertically */
		if (sub_w * (int)(l + r) >= s->pic_w || sub_h * (int)(t + bo) >= s->pic_h)
			return hevc_fail(err, HEVC_E_BITSTREAM, "conformance window %u/%u/%u/%u leaves no picture", l, r, t, bo);
		s->conf_left = sub_w * (int)l;
		s->conf_right = sub_w * (int)r;
		s->conf_top = sub_h * (int)t;
		s->conf_bottom = sub_h * (int)bo;
	}
	v = UE("bit_depth_luma_minus8");
	RANGE(v, 0, 8, "bit_depth_luma_minus8");
	s->bit_depth = (int)v + 8;
	v = UE("bit_depth_chroma_minus8");
	RANGE(v, 0, 8, "bit_depth_chroma_minus8");
	s->bit_depth_c = (int)v + 8;
	v = UE("log2_max_pic_order_cnt_lsb_minus4");
	RANGE(v, 0, 12, "log2_max_pic_order_cnt_lsb_minus4");
	s->log2_max_poc_lsb = (int)v + 4;
	sub_info = U(1, "sps_sub_layer_ordering_info_present_flag");
	for (uint32_t i = sub_info ? 0 : max_sub_minus1; i <= max_sub_minus1; i++) {
		const uint32_t dec = UE1("sps_max_dec_pic_buffering_minus1", (int)i);
		uint32_t reorder, lat;

		RANGE(dec, 0, HEVC_MAX_DPB - 1, "sps_max_dec_pic_buffering_minus1");
		reorder = UE1("sps_max_num_reorder_pics", (int)i);
		RANGE(reorder, 0, dec, "sps_max_num_reorder_pics");
		lat = UE1("sps_max_latency_increase_plus1", (int)i);
		RANGE(lat, 0, 0xFFFFFFFEu, "sps_max_latency_increase_plus1");
		/* the values of a sub-layer are at least those of the sub-layer below it */
		if ((int)dec < prev_dec || (int)reorder < prev_reorder)
			return hevc_fail(err, HEVC_E_BITSTREAM, "sub-layer %u: DPB size / reordering below the lower sub-layer", i);
		prev_dec = (int)dec;
		prev_reorder = (int)reorder;
		/* the decoder decodes every sub-layer: HighestTid = sps_max_sub_layers_minus1 keeps the last values */
		s->max_dec_pic_buffering = (int)dec + 1;
		s->max_num_reorder = (int)reorder;
		s->max_latency_increase_plus1 = (int)lat;
	}
	log2_min_cb_m3 = UE("log2_min_luma_coding_block_size_minus3");
	RANGE(log2_min_cb_m3, 0, 3, "log2_min_luma_coding_block_size_minus3");
	log2_diff_cb = UE("log2_diff_max_min_luma_coding_block_size");
	RANGE(log2_diff_cb, 0, 6 - (3 + log2_min_cb_m3), "log2_diff_max_min_luma_coding_block_size");
	s->log2_min_cb = (int)log2_min_cb_m3 + 3;
	s->log2_ctb = s->log2_min_cb + (int)log2_diff_cb;
	min_cb = 1 << s->log2_min_cb;
	if (s->pic_w % min_cb || s->pic_h % min_cb)
		return hevc_fail(err, HEVC_E_BITSTREAM, "picture %dx%d is not a multiple of MinCbSizeY %d", s->pic_w, s->pic_h,
		                 min_cb);
	log2_min_tb_m2 = UE("log2_min_luma_transform_block_size_minus2");
	RANGE(log2_min_tb_m2, 0, s->log2_min_cb - 3, "log2_min_luma_transform_block_size_minus2");  /* MinTb < MinCb */
	s->log2_min_tb = (int)log2_min_tb_m2 + 2;
	log2_diff_tb = UE("log2_diff_max_min_luma_transform_block_size");
	RANGE(log2_diff_tb, 0, MIN(s->log2_ctb, 5) - s->log2_min_tb, "log2_diff_max_min_luma_transform_block_size");
	s->log2_max_tb = s->log2_min_tb + (int)log2_diff_tb;
	v = UE("max_transform_hierarchy_depth_inter");
	RANGE(v, 0, s->log2_ctb - s->log2_min_tb, "max_transform_hierarchy_depth_inter");
	s->max_th_depth_inter = (int)v;
	v = UE("max_transform_hierarchy_depth_intra");
	RANGE(v, 0, s->log2_ctb - s->log2_min_tb, "max_transform_hierarchy_depth_intra");
	s->max_th_depth_intra = (int)v;
	s->scaling_list_enabled = (int)U(1, "scaling_list_enabled_flag");
	if (s->scaling_list_enabled) {
		if (U(1, "sps_scaling_list_data_present_flag")) {
			if ((ret = scaling_list_data(b, &s->scaling, err)))
				return ret;
		} else
			hevc_scaling_default(&s->scaling);                   /* 7.3.4: the default lists */
	} else
		hevc_scaling_flat(&s->scaling);                              /* m[x][y] = 16 (8.6.4.2) */
	s->amp = (int)U(1, "amp_enabled_flag");
	s->sao = (int)U(1, "sample_adaptive_offset_enabled_flag");
	s->pcm = (int)U(1, "pcm_enabled_flag");
	if (s->pcm) {
		uint32_t min_m3, diff;

		s->pcm_bit_depth = (int)U(4, "pcm_sample_bit_depth_luma_minus1") + 1;
		s->pcm_bit_depth_c = (int)U(4, "pcm_sample_bit_depth_chroma_minus1") + 1;
		if (s->pcm_bit_depth > s->bit_depth || s->pcm_bit_depth_c > s->bit_depth_c)
			return hevc_fail(err, HEVC_E_BITSTREAM, "PCM bit depth %d/%d above the bit depth", s->pcm_bit_depth,
			                 s->pcm_bit_depth_c);
		min_m3 = UE("log2_min_pcm_luma_coding_block_size_minus3");
		RANGE(min_m3 + 3, MIN(s->log2_min_cb, 5), MIN(s->log2_ctb, 5), "log2_min_pcm_luma_coding_block_size_minus3 + 3");
		s->log2_min_pcm = (int)min_m3 + 3;
		diff = UE("log2_diff_max_min_pcm_luma_coding_block_size");
		RANGE(diff, 0, MIN(s->log2_ctb, 5) - s->log2_min_pcm, "log2_diff_max_min_pcm_luma_coding_block_size");
		s->log2_max_pcm = s->log2_min_pcm + (int)diff;
		s->pcm_loop_filter_disabled = (int)U(1, "pcm_loop_filter_disabled_flag");
	}
	v = UE("num_short_term_ref_pic_sets");
	RANGE(v, 0, 64, "num_short_term_ref_pic_sets");
	s->num_st_rps = (int)v;
	for (int i = 0; i < s->num_st_rps; i++)
		if ((ret = hevc_st_rps_parse(b, i, s->num_st_rps, s->st_rps, s->max_dec_pic_buffering - 1, &s->st_rps[i],
		                             err)))
			return ret;
	s->long_term_refs_present = (int)U(1, "long_term_ref_pics_present_flag");
	if (s->long_term_refs_present) {
		v = UE("num_long_term_ref_pics_sps");
		RANGE(v, 0, HEVC_MAX_LT_SPS, "num_long_term_ref_pics_sps");
		s->num_lt_sps = (int)v;
		for (int i = 0; i < s->num_lt_sps; i++) {
			s->lt_poc_lsb_sps[i] = (int)U1(s->log2_max_poc_lsb, "lt_ref_pic_poc_lsb_sps", i);
			s->lt_used_sps[i] = (uint8_t)U1(1, "used_by_curr_pic_lt_sps_flag", i);
		}
	}
	s->temporal_mvp = (int)U(1, "sps_temporal_mvp_enabled_flag");
	s->strong_intra_smoothing = (int)U(1, "strong_intra_smoothing_enabled_flag");
	if (U(1, "vui_parameters_present_flag") && (ret = vui_parameters(b, (int)max_sub_minus1, err)))
		return ret;
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "SPS: end of data");
	if (U(1, "sps_extension_present_flag")) {
		const unsigned range = U(1, "sps_range_extension_flag"), multilayer = U(1, "sps_multilayer_extension_flag");
		const unsigned ext3d = U(1, "sps_3d_extension_flag"), scc = U(1, "sps_scc_extension_flag");
		const unsigned ext4 = U(4, "sps_extension_4bits");

		if (range || multilayer || ext3d || scc) {
			/* the syntax of these extensions is not read: the SPS is refused as a whole */
			hevc_fail(unsup, HEVC_E_UNSUPPORTED, "SPS %d: %s extension (version 1 decodes HEVC Main only)", s->id,
			          range ? "range" : multilayer ? "multilayer" : ext3d ? "3D" : "SCC");
			return HEVC_OK;
		}
		if (ext4)
			while (hevc_br_more_rbsp_data(b))       /* sps_extension_data_flag: ignored (7.4.3.2.1) */
				U(1, "sps_extension_data_flag");
	}
	if ((ret = hevc_br_trailing_bits(b, err, "SPS")))
		return ret;

	/* derived (7-10 .. 7-21) */
	s->ctb_size = 1 << s->log2_ctb;
	s->pic_w_ctb = (s->pic_w + s->ctb_size - 1) >> s->log2_ctb;
	s->pic_h_ctb = (s->pic_h + s->ctb_size - 1) >> s->log2_ctb;
	s->pic_size_ctb = s->pic_w_ctb * s->pic_h_ctb;
	s->min_cb_size = min_cb;
	s->pic_w_min_cb = s->pic_w >> s->log2_min_cb;
	s->pic_h_min_cb = s->pic_h >> s->log2_min_cb;

	/* what version 1 decodes: HEVC Main / Main Still Picture tools, 8-bit 4:2:0, up to 4096 x 2304 */
	if (g.profile_space != 0)
		hevc_fail(unsup, HEVC_E_UNSUPPORTED, "SPS %d: general_profile_space %d", s->id, g.profile_space);
	else if (s->chroma_format_idc != 1)
		hevc_fail(unsup, HEVC_E_UNSUPPORTED, "SPS %d: chroma_format_idc %d (version 1 decodes 4:2:0 only)", s->id,
		          s->chroma_format_idc);
	else if (s->bit_depth != 8 || s->bit_depth_c != 8)
		hevc_fail(unsup, HEVC_E_UNSUPPORTED, "SPS %d: bit depth %d/%d (version 1 decodes 8-bit only)", s->id,
		          s->bit_depth, s->bit_depth_c);
	else if (s->pic_w > HEVC_MAX_W || s->pic_h > HEVC_MAX_H)
		hevc_fail(unsup, HEVC_E_UNSUPPORTED, "SPS %d: picture %dx%d larger than %dx%d", s->id, s->pic_w, s->pic_h,
		          HEVC_MAX_W, HEVC_MAX_H);
	else if (s->log2_ctb < 4)
		hevc_fail(unsup, HEVC_E_UNSUPPORTED, "SPS %d: CTB size %d (version 1: 16 .. 64)", s->id, s->ctb_size);
	else
		s->valid = 1;
	return HEVC_OK;
}

/* ---- PPS (7.3.2.3.1, 7.4.3.3.1) --------------------------------------------------------------------------------- */
int hevc_pps_parse(hevc_br *b, hevc_pps *p, hevc_err *unsup, hevc_err *err)
{
	uint32_t v;
	int32_t sv;
	int ret;

	memset(p, 0, sizeof(*p));
	v = UE("pps_pic_parameter_set_id");
	RANGE(v, 0, HEVC_MAX_PPS - 1, "pps_pic_parameter_set_id");
	p->id = (int)v;
	v = UE("pps_seq_parameter_set_id");
	RANGE(v, 0, HEVC_MAX_SPS - 1, "pps_seq_parameter_set_id");
	p->sps_id = (int)v;
	p->dependent_slice_segments = (int)U(1, "dependent_slice_segments_enabled_flag");
	p->output_flag_present = (int)U(1, "output_flag_present_flag");
	p->num_extra_slice_header_bits = (int)U(3, "num_extra_slice_header_bits");
	p->sign_data_hiding = (int)U(1, "sign_data_hiding_enabled_flag");
	p->cabac_init_present = (int)U(1, "cabac_init_present_flag");
	v = UE("num_ref_idx_l0_default_active_minus1");
	RANGE(v, 0, 14, "num_ref_idx_l0_default_active_minus1");
	p->num_ref_idx_default[0] = (int)v + 1;
	v = UE("num_ref_idx_l1_default_active_minus1");
	RANGE(v, 0, 14, "num_ref_idx_l1_default_active_minus1");
	p->num_ref_idx_default[1] = (int)v + 1;
	sv = SE("init_qp_minus26");
	RANGE(sv, -(26 + 6 * 8), 25, "init_qp_minus26");      /* the lower bound with the SPS bit depth: hevc_pps_check */
	p->init_qp = 26 + sv;
	p->constrained_intra_pred = (int)U(1, "constrained_intra_pred_flag");
	p->transform_skip = (int)U(1, "transform_skip_enabled_flag");
	p->cu_qp_delta = (int)U(1, "cu_qp_delta_enabled_flag");
	if (p->cu_qp_delta) {
		v = UE("diff_cu_qp_delta_depth");
		RANGE(v, 0, 3, "diff_cu_qp_delta_depth");
		p->diff_cu_qp_delta_depth = (int)v;
	}
	sv = SE("pps_cb_qp_offset");
	RANGE(sv, -12, 12, "pps_cb_qp_offset");
	p->cb_qp_offset = sv;
	sv = SE("pps_cr_qp_offset");
	RANGE(sv, -12, 12, "pps_cr_qp_offset");
	p->cr_qp_offset = sv;
	p->slice_chroma_qp_offsets_present = (int)U(1, "pps_slice_chroma_qp_offsets_present_flag");
	p->weighted_pred = (int)U(1, "weighted_pred_flag");
	p->weighted_bipred = (int)U(1, "weighted_bipred_flag");
	p->transquant_bypass = (int)U(1, "transquant_bypass_enabled_flag");
	p->tiles = (int)U(1, "tiles_enabled_flag");
	p->entropy_sync = (int)U(1, "entropy_coding_sync_enabled_flag");
	p->num_tile_cols = p->num_tile_rows = 1;
	p->uniform_spacing = 1;
	p->lf_across_tiles = 1;                                  /* inferred 1 when not present */
	if (p->tiles) {
		uint32_t cols, rows;

		cols = UE("num_tile_columns_minus1");
		RANGE(cols, 0, 1055, "num_tile_columns_minus1");     /* < PicWidthInCtbsY (checked with the SPS) */
		rows = UE("num_tile_rows_minus1");
		RANGE(rows, 0, 1055, "num_tile_rows_minus1");
		if (cols == 0 && rows == 0)
			return hevc_fail(err, HEVC_E_BITSTREAM, "tiles_enabled_flag 1 with one tile");
		p->num_tile_cols = (int)cols + 1;
		p->num_tile_rows = (int)rows + 1;
		p->uniform_spacing = (int)U(1, "uniform_spacing_flag");
		if (!p->uniform_spacing) {
			for (uint32_t i = 0; i < cols; i++) {
				v = UE1("column_width_minus1", (int)i);
				RANGE(v, 0, 1055, "column_width_minus1");
				if (i < HEVC_MAX_TILE_COLS)
					p->col_width[i] = (int)v + 1;
			}
			for (uint32_t i = 0; i < rows; i++) {
				v = UE1("row_height_minus1", (int)i);
				RANGE(v, 0, 1055, "row_height_minus1");
				if (i < HEVC_MAX_TILE_ROWS)
					p->row_height[i] = (int)v + 1;
			}
		}
		p->lf_across_tiles = (int)U(1, "loop_filter_across_tiles_enabled_flag");
		hevc_fail(unsup, HEVC_E_UNSUPPORTED, "PPS %d: tiles (%dx%d; version 1 decodes streams without tiles)", p->id,
		          p->num_tile_cols, p->num_tile_rows);
	}
	p->lf_across_slices = (int)U(1, "pps_loop_filter_across_slices_enabled_flag");
	p->deblocking_control_present = (int)U(1, "deblocking_filter_control_present_flag");
	if (p->deblocking_control_present) {
		p->deblocking_override_enabled = (int)U(1, "deblocking_filter_override_enabled_flag");
		p->deblocking_disabled = (int)U(1, "pps_deblocking_filter_disabled_flag");
		if (!p->deblocking_disabled) {
			sv = SE("pps_beta_offset_div2");
			RANGE(sv, -6, 6, "pps_beta_offset_div2");
			p->beta_offset_div2 = sv;
			sv = SE("pps_tc_offset_div2");
			RANGE(sv, -6, 6, "pps_tc_offset_div2");
			p->tc_offset_div2 = sv;
		}
	}
	p->scaling_list_present = (int)U(1, "pps_scaling_list_data_present_flag");
	if (p->scaling_list_present && (ret = scaling_list_data(b, &p->scaling, err)))
		return ret;
	p->lists_modification_present = (int)U(1, "lists_modification_present_flag");
	v = UE("log2_parallel_merge_level_minus2");
	RANGE(v, 0, 4, "log2_parallel_merge_level_minus2");       /* <= CtbLog2SizeY - 2: checked with the SPS */
	p->log2_parallel_merge_level = (int)v + 2;
	p->slice_header_extension_present = (int)U(1, "slice_segment_header_extension_present_flag");
	if (hevc_br_failed(b))
		return hevc_fail(err, HEVC_E_BITSTREAM, "PPS: end of data");
	if (U(1, "pps_extension_present_flag")) {
		const unsigned range = U(1, "pps_range_extension_flag"), multilayer = U(1, "pps_multilayer_extension_flag");
		const unsigned ext3d = U(1, "pps_3d_extension_flag"), scc = U(1, "pps_scc_extension_flag");
		const unsigned ext4 = U(4, "pps_extension_4bits");

		if (range || multilayer || ext3d || scc) {
			hevc_fail(unsup, HEVC_E_UNSUPPORTED, "PPS %d: %s extension (version 1 decodes HEVC Main only)", p->id,
			          range ? "range" : multilayer ? "multilayer" : ext3d ? "3D" : "SCC");
			return HEVC_OK;
		}
		if (ext4)
			while (hevc_br_more_rbsp_data(b))       /* pps_extension_data_flag: ignored (7.4.3.3.1) */
				U(1, "pps_extension_data_flag");
	}
	if ((ret = hevc_br_trailing_bits(b, err, "PPS")))
		return ret;
	if (unsup->code == 0)
		p->valid = 1;
	return HEVC_OK;
}

int hevc_pps_check(hevc_pps *p, const hevc_sps *s, hevc_err *err)
{
	const int qp_bd_offset = 6 * (s->bit_depth - 8);

	if (p->init_qp - 26 < -(26 + qp_bd_offset))
		return hevc_fail(err, HEVC_E_BITSTREAM, "PPS %d: init_qp_minus26 %d below -(26 + QpBdOffsetY)", p->id,
		                 p->init_qp - 26);
	if (p->diff_cu_qp_delta_depth > s->log2_ctb - s->log2_min_cb)
		return hevc_fail(err, HEVC_E_BITSTREAM, "PPS %d: diff_cu_qp_delta_depth %d above log2_diff_max_min_luma_"
		                 "coding_block_size %d", p->id, p->diff_cu_qp_delta_depth, s->log2_ctb - s->log2_min_cb);
	if (p->log2_parallel_merge_level > s->log2_ctb)
		return hevc_fail(err, HEVC_E_BITSTREAM, "PPS %d: Log2ParMrgLevel %d above CtbLog2SizeY %d", p->id,
		                 p->log2_parallel_merge_level, s->log2_ctb);
	if (p->tiles) {
		/* 6.5.1 (6-3, 6-4): column widths and row heights in CTBs */
		if (p->num_tile_cols > s->pic_w_ctb || p->num_tile_rows > s->pic_h_ctb)
			return hevc_fail(err, HEVC_E_BITSTREAM, "PPS %d: %dx%d tiles in %dx%d CTBs", p->id, p->num_tile_cols,
			                 p->num_tile_rows, s->pic_w_ctb, s->pic_h_ctb);
		if (p->num_tile_cols <= HEVC_MAX_TILE_COLS && p->num_tile_rows <= HEVC_MAX_TILE_ROWS) {
			int sum = 0;

			for (int i = 0; i < p->num_tile_cols; i++) {
				if (p->uniform_spacing)
					p->col_width[i] = ((i + 1) * s->pic_w_ctb) / p->num_tile_cols - (i * s->pic_w_ctb) / p->num_tile_cols;
				else if (i == p->num_tile_cols - 1)
					p->col_width[i] = s->pic_w_ctb - sum;
				sum += p->col_width[i];
			}
			if (p->col_width[p->num_tile_cols - 1] <= 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "PPS %d: tile columns wider than the picture", p->id);
			sum = 0;
			for (int i = 0; i < p->num_tile_rows; i++) {
				if (p->uniform_spacing)
					p->row_height[i] = ((i + 1) * s->pic_h_ctb) / p->num_tile_rows - (i * s->pic_h_ctb) / p->num_tile_rows;
				else if (i == p->num_tile_rows - 1)
					p->row_height[i] = s->pic_h_ctb - sum;
				sum += p->row_height[i];
			}
			if (p->row_height[p->num_tile_rows - 1] <= 0)
				return hevc_fail(err, HEVC_E_BITSTREAM, "PPS %d: tile rows higher than the picture", p->id);
		}
	}
	return HEVC_OK;
}
