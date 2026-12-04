/* TEE HEVC - CABAC engine tables and context initialisation (9.3.2.2, 9.3.4.3). See hevc_cabac.h (also for the SPU
 * flavour, HEVC_SPU, which the SPU entropy program includes this file with). */
#include "hevc_cabac.h"

#include "hevc.h"

/* ---- 9.3.4.3.2: Table 9-46 (rangeTabLps) and Table 9-47 (transIdxLps / transIdxMps) ------------------------------- */
const uint8_t hevc_cabac_range_tab_lps[64][4] = {
	{ 128, 176, 208, 240 }, { 128, 167, 197, 227 }, { 128, 158, 187, 216 }, { 123, 150, 178, 205 },
	{ 116, 142, 169, 195 }, { 111, 135, 160, 185 }, { 105, 128, 152, 175 }, { 100, 122, 144, 166 },
	{  95, 116, 137, 158 }, {  90, 110, 130, 150 }, {  85, 104, 123, 142 }, {  81,  99, 117, 135 },
	{  77,  94, 111, 128 }, {  73,  89, 105, 122 }, {  69,  85, 100, 116 }, {  66,  80,  95, 110 },
	{  62,  76,  90, 104 }, {  59,  72,  86,  99 }, {  56,  69,  81,  94 }, {  53,  65,  77,  89 },
	{  51,  62,  73,  85 }, {  48,  59,  69,  80 }, {  46,  56,  66,  76 }, {  43,  53,  63,  72 },
	{  41,  50,  59,  69 }, {  39,  48,  56,  65 }, {  37,  45,  54,  62 }, {  35,  43,  51,  59 },
	{  33,  41,  48,  56 }, {  32,  39,  46,  53 }, {  30,  37,  43,  50 }, {  29,  35,  41,  48 },
	{  27,  33,  39,  45 }, {  26,  31,  37,  43 }, {  24,  30,  35,  41 }, {  23,  28,  33,  39 },
	{  22,  27,  32,  37 }, {  21,  26,  30,  35 }, {  20,  24,  29,  33 }, {  19,  23,  27,  31 },
	{  18,  22,  26,  30 }, {  17,  21,  25,  28 }, {  16,  20,  23,  27 }, {  15,  19,  22,  25 },
	{  14,  18,  21,  24 }, {  14,  17,  20,  23 }, {  13,  16,  19,  22 }, {  12,  15,  18,  21 },
	{  12,  14,  17,  20 }, {  11,  14,  16,  19 }, {  11,  13,  15,  18 }, {  10,  12,  15,  17 },
	{  10,  12,  14,  16 }, {   9,  11,  13,  15 }, {   9,  11,  12,  14 }, {   8,  10,  12,  14 },
	{   8,   9,  11,  13 }, {   7,   9,  11,  12 }, {   7,   9,  10,  12 }, {   7,   8,  10,  11 },
	{   6,   8,   9,  11 }, {   6,   7,   9,  10 }, {   6,   7,   8,   9 }, {   2,   2,   2,   2 }
};

const uint8_t hevc_cabac_trans_idx_lps[64] = {
	 0,  0,  1,  2,  2,  4,  4,  5,  6,  7,  8,  9,  9, 11, 11, 12,
	13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
	24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
	33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63
};

const uint8_t hevc_cabac_trans_idx_mps[64] = {
	 1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16,
	17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32,
	33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47, 48,
	49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 62, 63
};

/* the state after an LPS (valMps = 1 - valMps when pStateIdx == 0, pStateIdx = transIdxLps) and after an MPS
   (pStateIdx = transIdxMps) of the state s = pStateIdx << 1 | valMps */
static inline int next_lps(int s)
{
	const int p = s >> 1, mps = s & 1;

	return hevc_cabac_trans_idx_lps[p] << 1 | (p == 0 ? 1 - mps : mps);
}

static inline int next_mps(int s)
{
	return hevc_cabac_trans_idx_mps[s >> 1] << 1 | (s & 1);
}

#ifndef HEVC_SPU
uint32_t hevc_cabac_lps[128][4];
uint8_t hevc_cabac_next[128][2];
static int tables_ready;

void hevc_cabac_tables(void)
{
	if (tables_ready)
		return;
	for (int s = 0; s < 128; s++) {
		const int p = s >> 1;

		for (int q = 0; q < 4; q++)
			hevc_cabac_lps[s][q] = (uint32_t)hevc_cabac_range_tab_lps[p][q] << 23;
		hevc_cabac_next[s][0] = (uint8_t)next_lps(s);
		hevc_cabac_next[s][1] = (uint8_t)next_mps(s);
	}
	tables_ready = 1;
}

int hevc_cabac_start(hevc_cabac *c, const uint8_t *buf, uint32_t len)
{
	hevc_cabac_tables();
	c->buf = buf;
	c->len = len;
	c->pos = 0;
	c->rs = 510u << 23;                          /* ivlCurrRange = 510 */
	c->v = 0;
	c->k = -9;                                   /* ivlOffset = read_bits(9): the first 9 bits are no fresh bits */
	while (c->k < 8)
		hevc_cabac_refill(c);
	return (c->v >> 23) >= 510 ? -1 : 0;
}
#else
vec_uint4 hevc_cabac_lpsq[128] __attribute__((aligned(128)));
vec_uint4 hevc_cabac_nextq[256] __attribute__((aligned(128)));
uint16_t hevc_cabac_rcp[256] __attribute__((aligned(128)));

void hevc_cabac_tables(void)
{
	/* (the SPU program builds them once at its start: its local store is not cleared on the console) */
	for (int s = 0; s < 128; s++) {
		const int p = s >> 1;
		const uint32_t st = (uint32_t)s << 5;

		hevc_cabac_lpsq[s] = (vec_uint4){ (uint32_t)hevc_cabac_range_tab_lps[p][0] << 23 | st,
		                                  (uint32_t)hevc_cabac_range_tab_lps[p][1] << 23 | st,
		                                  (uint32_t)hevc_cabac_range_tab_lps[p][2] << 23 | st,
		                                  (uint32_t)hevc_cabac_range_tab_lps[p][3] << 23 | st };
	}
	for (int s = 0; s < 128; s++) {
		hevc_cabac_nextq[2 * s] = hevc_cabac_lpsq[next_lps(s)];
		hevc_cabac_nextq[2 * s + 1] = hevc_cabac_lpsq[next_mps(s)];
	}
	for (int r = 256; r < 512; r++)
		hevc_cabac_rcp[r - 256] = (uint16_t)((((uint32_t)1 << 24) - 1) / (uint32_t)r);
}

int hevc_cabac_start_at(hevc_cabac *c, uint32_t pos, uint32_t end)
{
	/* (in words: the quadword refill takes k >= -9 as its shift's count 7 - k) */
	uint32_t v = 0, k = (uint32_t)-9;            /* ivlOffset = read_bits(9) */

	c->pos = pos;
	c->lim = 0;                                  /* the first refill takes the slow way: it sets lim */
	c->end = end;
	c->rs = spe_splat32(510u << 23);             /* ivlCurrRange = 510 */
	if (pos & 1) {
		/* an odd start: its first byte alone, then 16 bits at even positions */
		v = pos < end ? (uint32_t)HEVC_SRC_BYTE(pos) << 24 : 0;
		k = (uint32_t)-1;
		c->pos = pos + 1;
	}
	while ((int32_t)k < 8) {
		const uint32_t w = c->pos + 2 <= c->lim ? HEVC_CABAC_FAST16(c->pos) : HEVC_CABAC_SLOW16(c);

		c->pos += 2;
		v |= w << (7 - (int32_t)k);
		k += 16;
	}
	c->v = spe_splat32(v);
	c->k = spe_splat32(k);
	return (v >> 23) >= 510 ? -1 : 0;
}
#endif

/* ---- 9.3.2.2: initType and the initValues of Tables 9-5 ff. ------------------------------------------------------- */
int hevc_cabac_init_type(int slice_type, int cabac_init_flag)
{
	if (slice_type == HEVC_SLICE_I)
		return 0;
	if (slice_type == HEVC_SLICE_P)
		return cabac_init_flag ? 2 : 1;
	return cabac_init_flag ? 1 : 2;
}

/* initValue per context and initType, in the order of the HEVC_CTX_* offsets. Elements that are not decoded in I
   slices (initType 0) have no initValue there; 154 stands in (never used). */
#define NA 154
static const uint8_t init_values[3][HEVC_CTX_N] = {
	{ /* initType 0 (I) */
	  153,                                       /* sao_merge_left_flag / sao_merge_up_flag: ctxIdx 0 */
	  200,                                       /* sao_type_idx_luma / _chroma: ctxIdx 0 */
	  139, 141, 157,                             /* split_cu_flag: ctxIdx 0..2 */
	  154,                                       /* cu_transquant_bypass_flag: ctxIdx 0 */
	  NA, NA, NA,                                /* cu_skip_flag: none */
	  NA,                                        /* pred_mode_flag: none */
	  184, NA, NA, NA,                           /* part_mode: ctxIdx 0 */
	  184,                                       /* prev_intra_luma_pred_flag: ctxIdx 0 */
	  63,                                        /* intra_chroma_pred_mode: ctxIdx 0 */
	  NA,                                        /* rqt_root_cbf: none */
	  NA,                                        /* merge_flag: none */
	  NA,                                        /* merge_idx: none */
	  NA, NA, NA, NA, NA,                        /* inter_pred_idc: none */
	  NA, NA,                                    /* ref_idx_l0 / ref_idx_l1: none */
	  NA,                                        /* mvp_l0_flag / mvp_l1_flag: none */
	  153, 138, 138,                             /* split_transform_flag: ctxIdx 0..2 */
	  111, 141,                                  /* cbf_luma: ctxIdx 0..1 */
	  94, 138, 182, 154,                         /* cbf_cb / cbf_cr: ctxIdx 0..3 */
	  NA,                                        /* abs_mvd_greater0_flag: none */
	  NA,                                        /* abs_mvd_greater1_flag: none */
	  154, 154,                                  /* cu_qp_delta_abs: ctxIdx 0..1 */
	  139, 139,                                  /* transform_skip_flag luma ctxIdx 0, chroma ctxIdx 0 */
	  110, 110, 124, 125, 140, 153, 125, 127, 140, /* last_sig_coeff_x_prefix: ctxIdx 0..17 */
	  109, 111, 143, 127, 111,  79, 108, 123,  63,
	  110, 110, 124, 125, 140, 153, 125, 127, 140, /* last_sig_coeff_y_prefix: ctxIdx 0..17 */
	  109, 111, 143, 127, 111,  79, 108, 123,  63,
	  91, 171, 134, 141,                         /* coded_sub_block_flag: ctxIdx 0..3 */
	  111, 111, 125, 110, 110,  94, 124, 108, 124, 107, 125, 141, 179, 153, /* sig_coeff_flag: ctxIdx 0..41 */
	  125, 107, 125, 141, 179, 153, 125, 107, 125, 141, 179, 153, 125, 140,
	  139, 182, 182, 152, 136, 152, 136, 153, 136, 139, 111, 136, 139, 111,
	  140,  92, 137, 138, 140, 152, 138, 139, 153,  74, 149,  92, /* coeff_abs_level_greater1_flag: ctxIdx 0..23 */
	  139, 107, 122, 152, 140, 179, 166, 182, 140, 227, 122, 197,
	  138, 153, 136, 167, 152, 152                /* coeff_abs_level_greater2_flag: ctxIdx 0..5 */
	},
	{ /* initType 1 */
	  153,                                       /* sao_merge: ctxIdx 1 */
	  185,                                       /* sao_type_idx: ctxIdx 1 */
	  107, 139, 126,                             /* split_cu_flag: ctxIdx 3..5 */
	  154,                                       /* cu_transquant_bypass_flag: ctxIdx 1 */
	  197, 185, 201,                             /* cu_skip_flag: ctxIdx 0..2 */
	  149,                                       /* pred_mode_flag: ctxIdx 0 */
	  154, 139, 154, 154,                        /* part_mode: ctxIdx 1..4 */
	  154,                                       /* prev_intra_luma_pred_flag: ctxIdx 1 */
	  152,                                       /* intra_chroma_pred_mode: ctxIdx 1 */
	  79,                                        /* rqt_root_cbf: ctxIdx 0 */
	  110,                                       /* merge_flag: ctxIdx 0 */
	  122,                                       /* merge_idx: ctxIdx 0 */
	  95, 79, 63, 31, 31,                        /* inter_pred_idc: ctxIdx 0..4 */
	  153, 153,                                  /* ref_idx: ctxIdx 0..1 */
	  168,                                       /* mvp_flag: ctxIdx 0 */
	  124, 138, 94,                              /* split_transform_flag: ctxIdx 3..5 */
	  153, 111,                                  /* cbf_luma: ctxIdx 2..3 */
	  149, 107, 167, 154,                        /* cbf_cb / cbf_cr: ctxIdx 4..7 */
	  140,                                       /* abs_mvd_greater0_flag: ctxIdx 0 */
	  198,                                       /* abs_mvd_greater1_flag: ctxIdx 0 */
	  154, 154,                                  /* cu_qp_delta_abs: ctxIdx 2..3 */
	  139, 139,                                  /* transform_skip_flag: luma ctxIdx 1, chroma ctxIdx 1 */
	  125, 110,  94, 110,  95,  79, 125, 111, 110, /* last_sig_coeff_x_prefix: ctxIdx 18..35 */
	   78, 110, 111, 111,  95,  94, 108, 123, 108,
	  125, 110,  94, 110,  95,  79, 125, 111, 110, /* last_sig_coeff_y_prefix: ctxIdx 18..35 */
	   78, 110, 111, 111,  95,  94, 108, 123, 108,
	  121, 140, 61, 154,                         /* coded_sub_block_flag: ctxIdx 4..7 */
	  155, 154, 139, 153, 139, 123, 123,  63, 153, 166, 183, 140, 136, 153, /* sig_coeff_flag: ctxIdx 42..83 */
	  154, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 170,
	  153, 123, 123, 107, 121, 107, 121, 167, 151, 183, 140, 151, 183, 140,
	  154, 196, 196, 167, 154, 152, 167, 182, 182, 134, 149, 136, /* coeff_abs_level_greater1_flag: 24..47 */
	  153, 121, 136, 137, 169, 194, 166, 167, 154, 167, 137, 182,
	  107, 167, 91, 122, 107, 167                /* coeff_abs_level_greater2_flag: ctxIdx 6..11 */
	},
	{ /* initType 2 */
	  153,                                       /* sao_merge: ctxIdx 2 */
	  160,                                       /* sao_type_idx: ctxIdx 2 */
	  107, 139, 126,                             /* split_cu_flag: ctxIdx 6..8 */
	  154,                                       /* cu_transquant_bypass_flag: ctxIdx 2 */
	  197, 185, 201,                             /* cu_skip_flag: ctxIdx 3..5 */
	  134,                                       /* pred_mode_flag: ctxIdx 1 */
	  154, 139, 154, 154,                        /* part_mode: ctxIdx 5..8 */
	  183,                                       /* prev_intra_luma_pred_flag: ctxIdx 2 */
	  152,                                       /* intra_chroma_pred_mode: ctxIdx 2 */
	  79,                                        /* rqt_root_cbf: ctxIdx 1 */
	  154,                                       /* merge_flag: ctxIdx 1 */
	  137,                                       /* merge_idx: ctxIdx 1 */
	  95, 79, 63, 31, 31,                        /* inter_pred_idc: ctxIdx 5..9 */
	  153, 153,                                  /* ref_idx: ctxIdx 2..3 */
	  168,                                       /* mvp_flag: ctxIdx 1 */
	  224, 167, 122,                             /* split_transform_flag: ctxIdx 6..8 */
	  153, 111,                                  /* cbf_luma: ctxIdx 4..5 */
	  149, 92, 167, 154,                         /* cbf_cb / cbf_cr: ctxIdx 8..11 */
	  169,                                       /* abs_mvd_greater0_flag: ctxIdx 1 */
	  198,                                       /* abs_mvd_greater1_flag: ctxIdx 1 */
	  154, 154,                                  /* cu_qp_delta_abs: ctxIdx 4..5 */
	  139, 139,                                  /* transform_skip_flag: luma ctxIdx 2, chroma ctxIdx 2 */
	  125, 110, 124, 110,  95,  94, 125, 111, 111, /* last_sig_coeff_x_prefix: ctxIdx 36..53 */
	   79, 125, 126, 111, 111,  79, 108, 123,  93,
	  125, 110, 124, 110,  95,  94, 125, 111, 111, /* last_sig_coeff_y_prefix: ctxIdx 36..53 */
	   79, 125, 126, 111, 111,  79, 108, 123,  93,
	  121, 140, 61, 154,                         /* coded_sub_block_flag: ctxIdx 8..11 */
	  170, 154, 139, 153, 139, 123, 123,  63, 124, 166, 183, 140, 136, 153, /* sig_coeff_flag: 84..125 */
	  154, 166, 183, 140, 136, 153, 154, 166, 183, 140, 136, 153, 154, 170,
	  153, 138, 138, 122, 121, 122, 121, 167, 151, 183, 140, 151, 183, 140,
	  154, 196, 167, 167, 154, 152, 167, 182, 182, 134, 149, 136, /* coeff_abs_level_greater1_flag: 48..71 */
	  153, 121, 136, 122, 169, 208, 166, 167, 154, 152, 167, 182,
	  107, 167, 91, 107, 107, 167                /* coeff_abs_level_greater2_flag: ctxIdx 12..17 */
	}
};
#undef NA

int hevc_cabac_init_value(int init_type, int ctx_idx)
{
	if (init_type < 0 || init_type > 2 || ctx_idx < 0 || ctx_idx >= HEVC_CTX_N)
		return -1;
	return init_values[init_type][ctx_idx];
}

void hevc_cabac_init_contexts(hevc_ctx_t *ctx, int init_type, int slice_qp)
{
	/* 9.3.2.2: m = slopeIdx * 5 - 45, n = (offsetIdx << 3) - 16,
	   preCtxState = Clip3(1, 126, ((m * Clip3(0, 51, SliceQpY)) >> 4) + n),
	   valMps = preCtxState <= 63 ? 0 : 1, pStateIdx = valMps ? preCtxState - 64 : 63 - preCtxState */
	const int qp = slice_qp < 0 ? 0 : slice_qp > 51 ? 51 : slice_qp;
	const uint8_t *iv = init_values[init_type < 0 ? 0 : init_type > 2 ? 2 : init_type];

	for (int i = 0; i < HEVC_CTX_N; i++) {
		const int m = (iv[i] >> 4) * 5 - 45, n = ((iv[i] & 15) << 3) - 16;
		/* (m * qp) >> 4 rounds towards minus infinity (the spec's arithmetic shift): m * qp >= -45 * 51 = -2295,
		   so the shift is done on m * qp + 144 * 16 >= 0 */
		int pre = ((m * qp + 144 * 16) >> 4) - 144 + n;

		pre = pre < 1 ? 1 : pre > 126 ? 126 : pre;
		ctx[i] = HEVC_CTX_MAKE(pre <= 63 ? (63 - pre) << 1 : (pre - 64) << 1 | 1);
	}
	for (int i = HEVC_CTX_N; i < HEVC_CTX_ALLOC; i++)
		ctx[i] = HEVC_CTX_MAKE(0);
}
