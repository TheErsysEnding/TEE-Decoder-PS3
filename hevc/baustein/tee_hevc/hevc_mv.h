/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_mv.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - motion vector derivation (8.5.3.2): merge candidates, AMVP, temporal candidates, and the 16x16 motion
 * a decoded picture keeps for TMVP. Owner: leaf "motion". Called by the parser (hevc_ctu.c). */
#ifndef HEVC_MV_H
#define HEVC_MV_H

#include "hevc.h"
#include "hevc_avail.h"

typedef struct {
	const hevc_sps *sps;
	const hevc_pps *pps;                     /* log2_parallel_merge_level */
	const hevc_avail *avail;
	const uint32_t *ctb_slice_addr;          /* SliceAddrRs per decoded CTB (hevc_avail_zs) */
	const hevc_picmaps *maps;                /* mvf and f4 (HEVC_F4_INTRA, HEVC_F4_DECODED) of the current picture */
	const hevc_slice_ent *se;                /* the current slice: num_ref, ref_poc, ref_lt, ref_slot, max_num_merge_cand,
	                                            temporal_mvp, collocated_from_l0, collocated_ref_idx, type */
	int cur_poc;
	const hevc_pic *col_pic;                 /* collocated picture, NULL when se->temporal_mvp == 0 */
	int col_poc;                             /* its POC */
} hevc_mvctx;

/* 8.5.3.2.2 - 8.5.3.2.5 (+ 8.5.3.2.8 temporal): the motion of a merge-mode prediction unit. Includes the parallel
   merge level (Log2ParMrgLevel, singleMCLFlag for 8x8 CUs), the combined bi-predictive and zero candidates, and the
   8x4 / 4x8 rule (a bi-predictive candidate becomes L0 only). Fills out->mv, ref_idx, ref_slot, pred. Returns 0. */
int hevc_mv_merge(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w, int n_pb_h,
                  int part_idx, int merge_idx, hevc_mvf *out);

/* 8.5.3.2.6 - 8.5.3.2.8: the motion vector predictor mvpLX of list `list` for reference index ref_idx and
   mvp_lX_flag. The caller adds mvdLX (8.5.3.2.1, modulo 2^16). Returns 0. */
int hevc_mv_amvp(const hevc_mvctx *c, int x_cb, int y_cb, int n_cb_s, int x_pb, int y_pb, int n_pb_w, int n_pb_h,
                 int part_idx, int list, int ref_idx, int mvp_flag, int16_t mvp[2]);

/* After the last slice segment of a picture: its 16x16 motion for TMVP of later pictures (see hevc_colmv).
   col has col_w x col_h entries, col_w = (pic_w + 15) / 16, col_h = (pic_h + 15) / 16. Reads maps->mvf, f4 and,
   through maps->ctb_slice / maps->slices, the reference POCs and long-term flags of each block's slice. */
void hevc_mv_colmv_build(const hevc_picmaps *maps, int log2_ctb, int pic_w_ctb, int cur_poc, hevc_colmv *col,
                         int col_w, int col_h);

#endif
