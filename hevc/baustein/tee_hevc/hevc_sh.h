/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_sh.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - PPU side: slice segment header (7.3.6.1 - 7.3.6.3, 7.4.7), with the picture order count of the
 * picture (8.3.1), the long-term entries of the RPS made full POCs (7-52), the explicit weights resolved for 8-bit
 * (7.4.7.3), and the entry points converted to byte offsets into the RBSP of the slice data. */
#ifndef HEVC_SH_H
#define HEVC_SH_H

#include "hevc.h"
#include "hevc_bits.h"

typedef struct {
	/* in: the decoder state 8.3.1 needs */
	int prev_tid0_poc;                       /* PicOrderCntVal of prevTid0Pic */
	int no_rasl_output;                      /* NoRaslOutputFlag, when the slice belongs to an IRAP picture */
	/* out */
	int poc;                                 /* PicOrderCntVal of the picture */
	int num_pic_total_curr;                  /* NumPicTotalCurr (7-55) */
	int num_lt_sps;                          /* num_long_term_sps (the first entries of sh->lt_*) */
	int slice_qp_delta;
	int dependent_parsed;                    /* a dependent slice segment header was read (refused by version 1) */
} hevc_sh_ctx;

/* first_slice_segment_in_pic_flag, no_output_of_prior_pics_flag and slice_pic_parameter_set_id: the decoder needs the
   PPS id (and whether a new picture starts) before it can parse the rest. Clears sh. */
int hevc_sh_parse_start(hevc_br *b, const hevc_nal_hdr *nh, hevc_slice_hdr *sh, hevc_err *err);

/* the rest of the slice segment header with the PPS it refers to and that PPS's SPS (both supported by version 1).
   rbsp: the slice NAL unit's RBSP (its emulation prevention byte positions convert the entry points). Fills every
   field of sh (defaults when absent) and ctx->poc / num_pic_total_curr. HEVC_E_UNSUPPORTED for a dependent slice
   segment (after reading its header), HEVC_E_BITSTREAM for syntax and range errors. */
int hevc_sh_parse_rest(hevc_br *b, const hevc_nal_hdr *nh, const hevc_sps *sps, const hevc_pps *pps,
                       const hevc_rbsp *rbsp, hevc_sh_ctx *ctx, hevc_slice_hdr *sh, hevc_err *err);

/* 8.3.1: PicOrderCntVal from slice_pic_order_cnt_lsb and prevTid0Pic */
int hevc_poc_derive(int log2_max_poc_lsb, int poc_lsb, int prev_tid0_poc, int msb_reset);

#endif
