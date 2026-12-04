/* TEE HEVC building block - made by hevc/baustein/make_baustein.sh from hevc/common/hevc_inter.h; do not edit here: change the
   project's file and run the script again. */
/* TEE HEVC - inter prediction samples (8.5.3.3): fractional sample interpolation (8-tap luma, 4-tap chroma, with
 * reference samples outside the picture taken from the nearest edge sample) and weighted sample prediction (default
 * and explicit). Owner: leaf "inter". Called by the pixel side (hevc_recon.c). */
#ifndef HEVC_INTER_H
#define HEVC_INTER_H

#include "hevc.h"

/* The prediction samples of one prediction block, written into dst: luma at (x_pb, y_pb) size n_pb_w x n_pb_h,
   chroma at (x_pb / 2, y_pb / 2) size n_pb_w / 2 x n_pb_h / 2 (4:2:0). dir: 1 L0, 2 L1, 3 bi-predictive.
   mv[X]: motion vector of list X in quarter luma samples (unused list ignored); ref[X]: its reference picture
   (NULL when unused); ref_idx[X]: its reference index (selects the explicit weights). se: the slice (se->wp chooses
   explicit weighted prediction with se's weights, else default weighted prediction). */
void hevc_inter_pu(hevc_pic *dst, int x_pb, int y_pb, int n_pb_w, int n_pb_h, int dir, const int16_t mv[2][2],
                   const hevc_pic *const ref[2], const int ref_idx[2], const hevc_slice_ent *se);

#endif
