/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - shared types of the decoder (Mac reference model; the SPU programs port parts of it).
 *
 * Scope of version 1: HEVC Main profile (8 bit, 4:2:0), every Main tool except tiles and dependent slice segments
 * (both are parsed and refused with an error, never decoded to garbage). Main10 / 4:2:2 / 4:4:4 / RExt are refused.
 *
 * The decoder is split as on the PS3:
 *   PPU side       NAL units, VPS/SPS/PPS, slice headers, POC, RPS, reference lists, DPB, output order
 *   entropy side   CABAC + CTU syntax of one slice segment -> records (hevc_rec.h) + motion field + BS
 *   pixel side     records -> prediction + residual -> picture; then deblocking and SAO
 * The two sides exchange nothing but the records, the slice table (hevc_slice_ent) and the pictures; the Mac
 * model keeps exactly that boundary so that every SPU program can be checked byte for byte against it.
 *
 * Spec references are to ITU-T H.265 (v4+) clause numbers. */
#ifndef HEVC_H
#define HEVC_H

#include <stddef.h>
#include <stdint.h>

/* ---- limits -------------------------------------------------------------------------------------------------- */
#define HEVC_MAX_W          4096        /* luma samples (4K and DCI 4K) */
#define HEVC_MAX_H          2304
#define HEVC_MAX_SPS        16
#define HEVC_MAX_PPS        64
#define HEVC_MAX_ST_RPS     64          /* num_short_term_ref_pic_sets <= 64, plus the one in a slice header */
#define HEVC_MAX_LT_SPS     32
#define HEVC_MAX_REFS       16          /* entries of a reference picture list */
#define HEVC_MAX_DPB        16          /* picture slots (sps_max_dec_pic_buffering <= 16) */
#define HEVC_MAX_SLICES     256         /* slice segments of one picture */
#define HEVC_MAX_ENTRY      512         /* entry points of one slice segment (WPP: one per CTU row) */
#define HEVC_MAX_TILE_COLS  20
#define HEVC_MAX_TILE_ROWS  22

/* ---- NAL unit types (7.4.2.2) --------------------------------------------------------------------------------- */
enum {
	HEVC_NAL_TRAIL_N = 0, HEVC_NAL_TRAIL_R = 1, HEVC_NAL_TSA_N = 2, HEVC_NAL_TSA_R = 3, HEVC_NAL_STSA_N = 4,
	HEVC_NAL_STSA_R = 5, HEVC_NAL_RADL_N = 6, HEVC_NAL_RADL_R = 7, HEVC_NAL_RASL_N = 8, HEVC_NAL_RASL_R = 9,
	HEVC_NAL_BLA_W_LP = 16, HEVC_NAL_BLA_W_RADL = 17, HEVC_NAL_BLA_N_LP = 18, HEVC_NAL_IDR_W_RADL = 19,
	HEVC_NAL_IDR_N_LP = 20, HEVC_NAL_CRA = 21,
	HEVC_NAL_VPS = 32, HEVC_NAL_SPS = 33, HEVC_NAL_PPS = 34, HEVC_NAL_AUD = 35, HEVC_NAL_EOS = 36,
	HEVC_NAL_EOB = 37, HEVC_NAL_FD = 38, HEVC_NAL_SEI_PREFIX = 39, HEVC_NAL_SEI_SUFFIX = 40
};
#define HEVC_NAL_IS_IRAP(t) ((t) >= 16 && (t) <= 23)
#define HEVC_NAL_IS_IDR(t)  ((t) == HEVC_NAL_IDR_W_RADL || (t) == HEVC_NAL_IDR_N_LP)
#define HEVC_NAL_IS_RASL(t) ((t) == HEVC_NAL_RASL_N || (t) == HEVC_NAL_RASL_R)
/* sub-layer non-reference picture (7.4.2.2): TRAIL_N, TSA_N, STSA_N, RADL_N, RASL_N, RSV_VCL_N10/12/14 */
#define HEVC_NAL_IS_SLNR(t) ((t) <= 14 && !((t) & 1))

enum { HEVC_SLICE_B = 0, HEVC_SLICE_P = 1, HEVC_SLICE_I = 2 };

/* ---- errors ---------------------------------------------------------------------------------------------------- */
/* Every module returns 0 for success and a negative HEVC_E* on failure; the text of the first failure goes into an
   hevc_err buffer when one is passed. HEVC_E_UNSUPPORTED marks a legal stream that version 1 refuses. */
enum { HEVC_OK = 0, HEVC_E_BITSTREAM = -1, HEVC_E_UNSUPPORTED = -2, HEVC_E_MEMORY = -3, HEVC_E_STATE = -4 };
typedef struct {
	int code;
	char msg[200];
} hevc_err;
/* sets the first error only (later ones keep the first text); returns code */
int hevc_fail(hevc_err *e, int code, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* ---- parameter sets (7.3.2) ------------------------------------------------------------------------------------ */
/* scaling factors m[x][y] (7.4.5) for sizeId 0..3 (4x4..32x32), matrixId 0..5 (intra Y Cb Cr, inter Y Cb Cr);
   stored as the full factor arrays the dequantisation uses (row-major, y * size + x). For sizeId 3 only matrixId 0
   and 3 exist in the bitstream; 1, 2, 4, 5 are filled as the spec says for 4:2:0 (they are never used for chroma
   because chroma TBs are at most 16x16 in 4:2:0). */
typedef struct {
	uint8_t f4[6][16];
	uint8_t f8[6][64];
	uint8_t f16[6][256];
	uint8_t f32[6][1024];
} hevc_scaling;

/* short-term reference picture set (7.3.7 / 7.4.8), after inter-RPS prediction is resolved */
typedef struct {
	uint8_t num_negative, num_positive;
	int32_t delta_poc_s0[16], delta_poc_s1[16];   /* negative values for s0, positive for s1, nearest first */
	uint8_t used_s0[16], used_s1[16];
} hevc_st_rps;

typedef struct {
	int valid;
	int id, vps_id;
	int max_sub_layers;                      /* sps_max_sub_layers_minus1 + 1 */
	int profile_idc;                         /* general_profile_idc (1 Main, 2 Main10, ...) */
	int compat_main;                         /* general_profile_compatibility_flag[1] */
	int level_idc;
	int chroma_format_idc;                   /* version 1: 1 only */
	int pic_w, pic_h;                        /* pic_width/height_in_luma_samples (multiples of MinCbSizeY) */
	int conf_left, conf_right, conf_top, conf_bottom;   /* conformance window in LUMA samples (offset * SubWidthC) */
	int bit_depth, bit_depth_c;              /* version 1: 8 only */
	int log2_max_poc_lsb;
	int max_dec_pic_buffering;               /* of the highest sub-layer: sps_max_dec_pic_buffering_minus1 + 1 */
	int max_num_reorder;
	int max_latency_increase_plus1;
	int log2_min_cb, log2_ctb;               /* MinCbLog2SizeY, CtbLog2SizeY */
	int log2_min_tb, log2_max_tb;            /* MinTbLog2SizeY, MaxTbLog2SizeY */
	int max_th_depth_inter, max_th_depth_intra;
	int scaling_list_enabled;
	hevc_scaling scaling;                    /* sps_scaling_list_data, or the default lists (7.3.4) when not sent */
	int amp, sao;
	int pcm, pcm_bit_depth, pcm_bit_depth_c, log2_min_pcm, log2_max_pcm, pcm_loop_filter_disabled;
	int num_st_rps;
	hevc_st_rps st_rps[HEVC_MAX_ST_RPS];
	int long_term_refs_present;
	int num_lt_sps;
	int lt_poc_lsb_sps[HEVC_MAX_LT_SPS];
	uint8_t lt_used_sps[HEVC_MAX_LT_SPS];
	int temporal_mvp, strong_intra_smoothing;
	/* derived */
	int ctb_size, pic_w_ctb, pic_h_ctb, pic_size_ctb;      /* CtbSizeY, PicWidthInCtbsY, ... */
	int min_cb_size, pic_w_min_cb, pic_h_min_cb;
} hevc_sps;

typedef struct {
	int valid;
	int id, sps_id;
	int dependent_slice_segments;            /* version 1: refused in a slice header when used */
	int output_flag_present, num_extra_slice_header_bits;
	int sign_data_hiding, cabac_init_present;
	int num_ref_idx_default[2];              /* num_ref_idx_l0/l1_default_active_minus1 + 1 */
	int init_qp;                             /* 26 + init_qp_minus26 */
	int constrained_intra_pred, transform_skip;
	int cu_qp_delta, diff_cu_qp_delta_depth;
	int cb_qp_offset, cr_qp_offset, slice_chroma_qp_offsets_present;
	int weighted_pred, weighted_bipred, transquant_bypass;
	int tiles, entropy_sync;                 /* version 1: tiles refused (tiles == 1 -> HEVC_E_UNSUPPORTED) */
	int num_tile_cols, num_tile_rows, uniform_spacing;
	int col_width[HEVC_MAX_TILE_COLS], row_height[HEVC_MAX_TILE_ROWS];   /* in CTBs (derived when uniform) */
	int lf_across_tiles, lf_across_slices;
	int deblocking_control_present, deblocking_override_enabled, deblocking_disabled;
	int beta_offset_div2, tc_offset_div2;
	int scaling_list_present;                /* pps_scaling_list_data_present_flag */
	hevc_scaling scaling;                    /* valid when scaling_list_present */
	int lists_modification_present, log2_parallel_merge_level;
	int slice_header_extension_present;
} hevc_pps;

/* ---- slice segment header (7.3.6.1), after the PPU side resolved it ------------------------------------------------ */
typedef struct {
	int nal_type, temporal_id;
	int first_slice_in_pic, no_output_of_prior_pics;
	int pps_id;
	int dependent;                           /* version 1: refused */
	int segment_addr;                        /* slice_segment_address (CTB address in raster scan; no tiles) */
	int type;                                /* HEVC_SLICE_B / P / I */
	int pic_output_flag;
	int poc_lsb;
	int short_term_ref_pic_set_sps_flag, short_term_ref_pic_set_idx;
	hevc_st_rps st_rps;                      /* the RPS this picture uses (from the SPS or the header) */
	int st_rps_bits;                         /* bits of st_ref_pic_set() in the header (for slice header checks) */
	int num_lt;                              /* num_long_term_sps + num_long_term_pics */
	int lt_poc[HEVC_MAX_REFS];               /* PocLsbLt, made full when delta_poc_msb_present */
	uint8_t lt_used[HEVC_MAX_REFS], lt_msb_present[HEVC_MAX_REFS];
	int temporal_mvp;                        /* slice_temporal_mvp_enabled_flag */
	int sao_luma, sao_chroma;
	int num_ref_idx[2];                      /* active entries of list 0 / 1 (0 for unused lists) */
	int list_mod[2], list_entry[2][HEVC_MAX_REFS];
	int mvd_l1_zero, cabac_init_flag;
	int collocated_from_l0, collocated_ref_idx;
	/* pred_weight_table (7.3.6.3); flags folded into weights: an absent weight has the default value */
	int luma_log2_wd, chroma_log2_wd;        /* luma_log2_weight_denom, ChromaLog2WeightDenom */
	int16_t luma_w[2][HEVC_MAX_REFS], luma_o[2][HEVC_MAX_REFS];
	int16_t chroma_w[2][HEVC_MAX_REFS][2], chroma_o[2][HEVC_MAX_REFS][2];
	int max_num_merge_cand;                  /* 5 - five_minus_max_num_merge_cand */
	int qp;                                  /* SliceQpY = 26 + init_qp_minus26 + slice_qp_delta */
	int cb_qp_offset, cr_qp_offset;          /* slice_cb/cr_qp_offset (0 when absent) */
	int deblocking_disabled, beta_offset_div2, tc_offset_div2;   /* resolved (slice override or PPS values) */
	int lf_across_slices;                    /* slice_loop_filter_across_slices_enabled_flag (resolved) */
	int num_entry_points;
	uint32_t entry_point[HEVC_MAX_ENTRY];    /* byte offsets of the substreams 1..n into the slice data RBSP
	                                            (emulation prevention bytes already taken out) */
	size_t data_offset;                      /* first byte of slice_segment_data() in the NAL unit's RBSP */
} hevc_slice_hdr;

/* ---- the slice table: what both sides need of one slice segment (one entry per slice segment of a picture) --------- */
typedef struct {
	uint8_t type;                            /* HEVC_SLICE_* */
	uint8_t sao_luma, sao_chroma;
	uint8_t deblocking_disabled;
	int8_t beta_offset_div2, tc_offset_div2;
	uint8_t lf_across_slices;
	uint8_t temporal_mvp, collocated_from_l0, collocated_ref_idx, max_num_merge_cand, mvd_l1_zero;
	int8_t qp;                               /* SliceQpY */
	int8_t cb_qp_offset, cr_qp_offset;       /* pps_cb_qp_offset + slice_cb_qp_offset (cQpPicOffset + slice part) */
	uint8_t num_ref[2];
	int8_t ref_slot[2][HEVC_MAX_REFS];       /* DPB slot of RefPicList[X][i] (-1: "no reference picture") */
	int32_t ref_poc[2][HEVC_MAX_REFS];       /* PicOrderCnt of that picture */
	uint8_t ref_lt[2][HEVC_MAX_REFS];        /* marked "used for long-term reference" when this slice was decoded */
	uint8_t wp;                              /* explicit weighted prediction for this slice (P: weighted_pred, B: weighted_bipred) */
	uint8_t luma_log2_wd, chroma_log2_wd;
	int16_t luma_w[2][HEVC_MAX_REFS], luma_o[2][HEVC_MAX_REFS];
	int16_t chroma_w[2][HEVC_MAX_REFS][2], chroma_o[2][HEVC_MAX_REFS][2];
	uint32_t slice_addr_rs;                  /* SliceAddrRs: CTB address of the first CTB of the slice */
	uint32_t segment_addr;                   /* first CTB of this slice segment */
	uint32_t num_ctb;                        /* CTBs of this slice segment (set by the entropy side) */
} hevc_slice_ent;

/* ---- pictures ------------------------------------------------------------------------------------------------- */
/* motion of one 4x4 luma block of the current picture (entropy side) */
typedef struct {
	int16_t mv[2][2];                        /* [list][x, y] in quarter samples */
	int8_t ref_idx[2];                       /* -1 when the list is unused */
	int8_t ref_slot[2];                      /* DPB slot of that reference picture (-1 unused) */
	uint8_t pred;                            /* bit 0 predFlagL0, bit 1 predFlagL1; 0 for intra / not yet decoded */
	uint8_t pad[3];
} hevc_mvf;

/* motion of one 16x16 block of a decoded picture, kept for TMVP of later pictures (8.5.3.2.8): the motion of the
   4x4 block at the 16x16 block's top-left corner ((x >> 4) << 4, (y >> 4) << 4), with what TMVP needs of the
   references: DiffPicOrderCnt(this picture, ref) and whether ref was long-term when this picture was decoded */
typedef struct {
	int16_t mv[2][2];
	int16_t poc_diff[2];                     /* POC(this picture) - POC(RefPicListX[refIdx]) of the slice */
	uint8_t flags;                           /* HEVC_COL_* */
	uint8_t pad[3];
} hevc_colmv;
#define HEVC_COL_L0  1                       /* predFlagL0 */
#define HEVC_COL_L1  2                       /* predFlagL1 */
#define HEVC_COL_LT0 4                       /* the L0 reference was long-term */
#define HEVC_COL_LT1 8
/* flags == 0: intra or outside the picture -> TMVP candidate unavailable */

typedef struct {
	uint8_t *plane[3];                       /* Y, Cb, Cr (8-bit samples), no padding required */
	int stride[3];
	int w, h;                                /* coded luma size (pic_w, pic_h of the SPS) */
	int poc;
	int slot;                                /* DPB slot index (0 .. HEVC_MAX_DPB - 1) */
	hevc_colmv *col;                         /* [(h + 15) / 16][(w + 15) / 16] motion for TMVP */
	int col_w;                               /* blocks per row of col */
} hevc_pic;

/* ---- what the entropy side keeps of the current picture (Mac model: whole-picture arrays) ----------------------------
   Every array is in 4x4 luma units, row-major, w4 = pic_w / 4, h4 = pic_h / 4. The parser (hevc_ctu.c) fills the
   fields below as it decodes; the motion derivation (hevc_mv.c) and the BS derivation (hevc_bs.c) read them. The
   parser may keep more maps of its own (ctDepth, skip flags, intra modes, QpY) in its private state. */
typedef struct {
	int w4, h4;
	hevc_mvf *mvf;                           /* [h4 * w4] */
	uint8_t *f4;                             /* [h4 * w4] HEVC_F4_* */
	uint8_t *qp4;                            /* [h4 * w4] QpY of the coding unit covering the block */
	int16_t *ctb_slice;                      /* [pic_size_ctb] index into the slice table of the slice segment that
	                                            holds the CTB (-1: not yet decoded) */
	const hevc_slice_ent *slices;
} hevc_picmaps;
#define HEVC_F4_DECODED 0x01                 /* the coding unit covering the block has been parsed */
#define HEVC_F4_INTRA   0x02                 /* CuPredMode == MODE_INTRA */
#define HEVC_F4_CBF     0x04                 /* the luma transform block covering it has nonzero coefficients */
#define HEVC_F4_NOFILT  0x08                 /* cu_transquant_bypass, or pcm with pcm_loop_filter_disabled */
#define HEVC_F4_TU_L    0x10                 /* the left edge of this block is a transform block edge */
#define HEVC_F4_TU_T    0x20                 /* the top edge is a transform block edge */
#define HEVC_F4_PU_L    0x40                 /* the left edge is a prediction block (or coding block) edge */
#define HEVC_F4_PU_T    0x80                 /* the top edge is a prediction block (or coding block) edge */

/* ---- what the pixel side keeps of a picture for the loop filters (written by hevc_recon.c from the records) --------
   Every array is per picture. bs_v[y4 * w8 + x8]: BS of the vertical edge at x = 8 * x8 for the 4 rows y4 * 4 ..
   y4 * 4 + 3 (w8 = pic_w / 8); bs_h[y8 * w4 + x4]: BS of the horizontal edge at y = 8 * y8 for the 4 columns x4 * 4 ..
   (w4 = pic_w / 4). BS 0 also stands for "not filtered" (picture, slice, tile edges, deblocking off). */
typedef struct {
	int w4, h4, w8, h8;
	uint8_t *bs_v;                           /* [h4 * w8] */
	uint8_t *bs_h;                           /* [h8 * w4] */
	uint8_t *qp4;                            /* [h4 * w4] QpY */
	uint8_t *nofilt4;                        /* [h4 * w4] 1: deblocking and SAO leave these samples unchanged */
	int16_t *ctb_slice;                      /* [pic_size_ctb] slice table index of each CTB */
	struct hevc_sao_ctb *sao;                /* [pic_size_ctb] */
} hevc_filter_info;

/* SAO parameters of one CTB (7.3.8.3 / 7.4.9.3), merges already resolved */
typedef struct hevc_sao_ctb {
	uint8_t type[3];                         /* SaoTypeIdx per component: 0 off, 1 band, 2 edge */
	uint8_t band_pos[3];                     /* sao_band_position (band offset) */
	uint8_t eo_class[3];                     /* SaoEoClass (edge offset) */
	int8_t offset[3][4];                     /* SaoOffsetVal[cIdx][1..4] (sign and bit depth shift applied) */
} hevc_sao_ctb;

#endif
